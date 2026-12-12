/*
 * The aquarium's GATT client. Sequence per connection:
 *   scan (passive, 100 ms every 1000 ms) -> connect -> pair/encrypt ->
 *   identity check (bonded tank, or the pairing window) -> discover service,
 *   characteristics and Ack's CCCD -> subscribe -> read Status -> LINK_UP.
 * Any failure terminates the link; the service decides when to scan again.
 */
#include "aquarium_ble.h"

#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "host/ble_store.h"
#include "host/util/util.h"

static const char *TAG = "aqua.ble";

#define CONN_TIMEOUT_MS 5000
#define CCCD_UUID 0x2902

typedef enum { ST_IDLE, ST_SCANNING, ST_CONNECTING, ST_SECURING, ST_DISCOVERING, ST_LINKED } st_t;

static QueueHandle_t s_q;
static volatile st_t s_st = ST_IDLE;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static int s_connect_dbm;
static ble_addr_t s_auth;
static bool s_has_auth;
static volatile uint32_t s_pair_until;
static uint16_t s_svc_start, s_svc_end;
static uint16_t s_h_cmd, s_h_ack, s_h_status, s_h_cccd;
static ble_uuid128_t s_uuid_svc, s_uuid_cmd, s_uuid_ack, s_uuid_status;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void post(aqb_event_type_t type, int reason)
{
    aqb_event_t ev = { .type = type, .reason = reason };
    (void)xQueueSend(s_q, &ev, 0);
}

static void uuid(ble_uuid128_t *u, uint8_t which)
{
    u->u.type = BLE_UUID_TYPE_128;
    aq_uuid128(which, u->value);
}

void aqb_init(QueueHandle_t events)
{
    s_q = events;
    uuid(&s_uuid_svc, AQ_UUID_SERVICE);
    uuid(&s_uuid_cmd, AQ_UUID_COMMAND);
    uuid(&s_uuid_ack, AQ_UUID_ACK);
    uuid(&s_uuid_status, AQ_UUID_STATUS);
}

void aqb_set_authorized(const ble_addr_t *peer)
{
    s_has_auth = peer != NULL;
    if (peer) s_auth = *peer;
}

void aqb_set_pairing_until(uint32_t until_ms) { s_pair_until = until_ms; }

bool aqb_authorized(ble_addr_t *out)
{
    if (s_has_auth) *out = s_auth;
    return s_has_auth;
}

static bool pairing_open(void) { return s_pair_until && (int32_t)(s_pair_until - now_ms()) > 0; }

bool aqb_scanning(void) { return s_st == ST_SCANNING; }
bool aqb_busy(void) { return s_st >= ST_CONNECTING; }
bool aqb_linked(void) { return s_st == ST_LINKED; }

static void fail(const char *why, int rc)
{
    ESP_LOGW(TAG, "%s (rc=%d): dropping the link", why, rc);
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}

/* ---- Connected: discovery, subscription, Status ------------------------ */

static int on_status_read(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    bool first = arg != NULL;
    if (error->status != 0 || !attr) {
        if (first) fail("status read", error->status);
        return 0;
    }
    uint8_t buf[AQ_STATUS_LEN + 1];
    uint16_t len = 0;
    if (ble_hs_mbuf_to_flat(attr->om, buf, sizeof(buf), &len) != 0) len = 0;
    aqb_event_t ev = { .type = first ? AQB_EV_LINK_UP : AQB_EV_STATUS };
    if (!aq_decode_status(buf, len, &ev.status)) {
        ESP_LOGW(TAG, "status: not protocol v1 (len %u, version %u)", len, len ? buf[0] : 0);
        post(AQB_EV_INCOMPATIBLE, 0);
        if (first) fail("incompatible", 0);
        return 0;
    }
    if (first) {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(conn, &d) == 0) ev.peer = d.peer_id_addr;
        s_st = ST_LINKED;
        ESP_LOGI(TAG, "linked: boot %08lx, %lu feeds", (unsigned long)ev.status.boot_id,
                 (unsigned long)ev.status.feed_count);
    }
    (void)xQueueSend(s_q, &ev, 0);
    return 0;
}

static int on_cccd_written(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    if (error->status != 0) {
        fail("subscribe", error->status);
        return 0;
    }
    int rc = ble_gattc_read(conn, s_h_status, on_status_read, (void *)1);
    if (rc) fail("read status", rc);
    return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *error, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    if (error->status == 0) {
        if (!s_h_cccd && ble_uuid_cmp(&dsc->uuid.u, BLE_UUID16_DECLARE(CCCD_UUID)) == 0) s_h_cccd = dsc->handle;
        return 0;
    }
    if (error->status != BLE_HS_EDONE || !s_h_cccd) {
        fail("no Ack CCCD", error->status);
        return 0;
    }
    static const uint8_t on[2] = { 0x01, 0x00 };
    int rc = ble_gattc_write_flat(conn, s_h_cccd, on, sizeof(on), on_cccd_written, NULL);
    if (rc) fail("write CCCD", rc);
    return 0;
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr, void *arg)
{
    if (error->status == 0) {
        if (ble_uuid_cmp(&chr->uuid.u, &s_uuid_cmd.u) == 0) s_h_cmd = chr->val_handle;
        else if (ble_uuid_cmp(&chr->uuid.u, &s_uuid_ack.u) == 0) s_h_ack = chr->val_handle;
        else if (ble_uuid_cmp(&chr->uuid.u, &s_uuid_status.u) == 0) s_h_status = chr->val_handle;
        return 0;
    }
    if (error->status != BLE_HS_EDONE || !s_h_cmd || !s_h_ack || !s_h_status) {
        fail("characteristics missing", error->status);
        return 0;
    }
    /* Ack's descriptors run from just after its value to the service's end. */
    int rc = ble_gattc_disc_all_dscs(conn, s_h_ack, s_svc_end, on_dsc, NULL);
    if (rc) fail("discover descriptors", rc);
    return 0;
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_svc *svc, void *arg)
{
    if (error->status == 0) {
        s_svc_start = svc->start_handle;
        s_svc_end = svc->end_handle;
        return 0;
    }
    if (error->status != BLE_HS_EDONE || !s_svc_start) {
        fail("no aquarium service", error->status);
        return 0;
    }
    int rc = ble_gattc_disc_all_chrs(conn, s_svc_start, s_svc_end, on_chr, NULL);
    if (rc) fail("discover characteristics", rc);
    return 0;
}

static void secured(uint16_t conn)
{
    struct ble_gap_conn_desc d;
    if (ble_gap_conn_find(conn, &d) != 0 || !d.sec_state.encrypted) {
        fail("not encrypted", 0);
        return;
    }
    bool known = s_has_auth && ble_addr_cmp(&d.peer_id_addr, &s_auth) == 0;
    if (!known) {
        if (!pairing_open() || !d.sec_state.bonded) {
            ESP_LOGW(TAG, "tank not paired with this Muse");
            post(AQB_EV_UNAUTHORIZED, 0);
            fail("unauthorized", 0);
            return;
        }
        s_auth = d.peer_id_addr;
        s_has_auth = true;
        aqb_event_t ev = { .type = AQB_EV_PAIRED, .peer = d.peer_id_addr };
        (void)xQueueSend(s_q, &ev, 0);
        ESP_LOGI(TAG, "paired a new tank");
    }
    s_st = ST_DISCOVERING;
    s_svc_start = s_svc_end = s_h_cmd = s_h_ack = s_h_status = s_h_cccd = 0;
    int rc = ble_gattc_disc_svc_by_uuid(conn, &s_uuid_svc.u, on_svc, NULL);
    if (rc) fail("discover service", rc);
}

static int on_gap(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "connect failed: %d", event->connect.status);
            s_st = ST_IDLE;
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            post(AQB_EV_LINK_DOWN, event->connect.status);
            return 0;
        }
        s_conn = event->connect.conn_handle;
        s_st = ST_SECURING;
        {
            int rc = ble_gap_security_initiate(s_conn);
            if (rc) fail("security", rc);
        }
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event->enc_change.status != 0) {
            /* The tank forgot us (erased or re-flashed whole): our old keys can't
             * work. In the pairing window, drop them so the next try pairs anew. */
            struct ble_gap_conn_desc d;
            if (pairing_open() && ble_gap_conn_find(event->enc_change.conn_handle, &d) == 0) {
                ESP_LOGW(TAG, "stale keys for the tank: deleting them to pair again");
                ble_store_util_delete_peer(&d.peer_id_addr);
            }
            fail("encryption", event->enc_change.status);
        } else if (s_st == ST_SECURING) {
            secured(event->enc_change.conn_handle);
        }
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* The tank lost its bond (cleared on the tank). Only re-pair in the window. */
        struct ble_gap_conn_desc d;
        if (!pairing_open() || ble_gap_conn_find(event->repeat_pairing.conn_handle, &d) != 0) {
            return BLE_GAP_REPEAT_PAIRING_IGNORE;
        }
        ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io io = { .action = event->passkey.params.action };
        if (!pairing_open()) {
            fail("pairing request outside the window", 0);
            return 0;
        }
        if (io.action == BLE_SM_IOACT_DISP) {
            io.passkey = esp_random() % 1000000;
            ESP_LOGI(TAG, "pairing passkey %06lu", (unsigned long)io.passkey);
        } else if (io.action == BLE_SM_IOACT_NUMCMP) {
            io.numcmp_accept = 1;
        } else {
            return 0;
        }
        ble_sm_inject_io(event->passkey.conn_handle, &io);
        return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (s_st == ST_LINKED && event->notify_rx.attr_handle == s_h_ack) {
            uint8_t buf[AQ_ACK_LEN + 1];
            uint16_t len = 0;
            if (ble_hs_mbuf_to_flat(event->notify_rx.om, buf, sizeof(buf), &len) != 0) len = 0;
            aqb_event_t ev = { .type = AQB_EV_ACK };
            if (aq_decode_ack(buf, len, &ev.ack)) {
                (void)xQueueSend(s_q, &ev, 0);
            } else {
                ESP_LOGW(TAG, "bad ack (len %u)", len);
            }
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected: %d", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_st = ST_IDLE;
        post(AQB_EV_LINK_DOWN, event->disconnect.reason);
        return 0;
    default:
        return 0;
    }
}

/* ---- Scanning ---------------------------------------------------------- */

static bool advertises_tank(const struct ble_gap_disc_desc *disc)
{
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, disc->data, disc->length_data) != 0) return false;
    for (int i = 0; i < f.num_uuids128; i++) {
        if (ble_uuid_cmp(&f.uuids128[i].u, &s_uuid_svc.u) == 0) return true;
    }
    return false;
}

static int on_disc(struct ble_gap_event *event, void *arg)
{
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        if (s_st == ST_SCANNING) s_st = ST_IDLE;
        return 0;
    }
    if (event->type != BLE_GAP_EVENT_DISC || s_st != ST_SCANNING) return 0;
    const struct ble_gap_disc_desc *d = &event->disc;
    if (d->rssi < s_connect_dbm || d->rssi == 127 || !advertises_tank(d)) return 0;
    ble_gap_disc_cancel();
    uint8_t own;
    if (ble_hs_id_infer_auto(0, &own) != 0) {
        s_st = ST_IDLE;
        return 0;
    }
    s_st = ST_CONNECTING;
    int rc = ble_gap_connect(own, &d->addr, CONN_TIMEOUT_MS, NULL, on_gap, NULL);
    if (rc) {
        ESP_LOGW(TAG, "connect rc=%d", rc);
        s_st = ST_IDLE;
        post(AQB_EV_LINK_DOWN, rc);
    } else {
        ESP_LOGI(TAG, "tank at %d dBm: connecting", d->rssi);
    }
    return 0;
}

bool aqb_scan_start(int connect_dbm)
{
    if (s_st != ST_IDLE) return s_st == ST_SCANNING;
    uint8_t own;
    if (ble_hs_id_infer_auto(0, &own) != 0) return false;
    s_connect_dbm = connect_dbm;
    struct ble_gap_disc_params p = {
        .itvl = 1600,     /* 1000 ms in 0.625 ms units */
        .window = 160,    /* 100 ms */
        .passive = 1,
        .filter_duplicates = 0,   /* RSSI updates */
    };
    s_st = ST_SCANNING;
    int rc = ble_gap_disc(own, BLE_HS_FOREVER, &p, on_disc, NULL);
    if (rc) {
        s_st = ST_IDLE;
        ESP_LOGD(TAG, "scan rc=%d", rc);
        return false;
    }
    return true;
}

void aqb_scan_stop(void)
{
    if (s_st == ST_SCANNING) {
        ble_gap_disc_cancel();
        s_st = ST_IDLE;
    }
}

void aqb_disconnect(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    else if (s_st == ST_CONNECTING) ble_gap_conn_cancel();
}

void aqb_reset(void)
{
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_st = ST_IDLE;
}

int aqb_write_cmd(const uint8_t cmd[AQ_CMD_LEN])
{
    if (s_st != ST_LINKED) return BLE_HS_ENOTCONN;
    return ble_gattc_write_flat(s_conn, s_h_cmd, cmd, AQ_CMD_LEN, NULL, NULL);
}

int aqb_read_status(void)
{
    if (s_st != ST_LINKED) return BLE_HS_ENOTCONN;
    return ble_gattc_read(s_conn, s_h_status, on_status_read, NULL);
}

bool aqb_rssi(int *out)
{
    int8_t r;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || ble_gap_conn_rssi(s_conn, &r) != 0) return false;
    *out = r;
    return true;
}
