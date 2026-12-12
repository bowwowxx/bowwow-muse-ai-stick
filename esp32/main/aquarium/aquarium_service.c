/*
 * Bowwow Aquarium feeding skill: coordination task.
 *
 *   STANDBY (no scan, no link) -- talk-key tap --> SEARCHING -> CONNECTING ->
 *   READY (shake to feed; NEAR kept fresh) -- 60 s without a feed --> STANDBY.
 *   SUSPENDED while Muse talks, Phone setup advertises or the stack is down;
 *   DISABLED by >aqua.off.
 *
 * One task with its stack in PSRAM (as main/voice.c's), so the skill keeps the
 * internal heap's largest block: it never touches flash itself. Settings are
 * read once at start (caller's internal stack) and written by an esp_timer
 * callback (the esp_timer task's internal stack). BLE callbacks only post
 * to its bounded queue; the UI only gets muse_state_set_hint() (thread-safe,
 * drawn by the UI owner, cleared after MUSE_HINT_MS).
 */
#include "aquarium_service.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_store.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "aquarium_ble.h"
#include "aquarium_imu.h"
#include "aquarium_motion.h"
#include "aquarium_protocol.h"
#include "ble_server.h"
#include "muse_state.h"

static const char *TAG = "aqua";

#define NVS_NS "bw_aqua"
#define NVS_VERSION 1
#define TICK_IDLE_MS 200
#define TICK_READY_MS 25          /* 40 Hz accelerometer while ready */
#define RSSI_EVERY_MS 1000        /* status only */
#define NEAR_REFRESH_MS 2000
#define SESSION_MS 60000          /* a tap or a feed: linked this long */
#define FIND_MS 15000             /* no tank found this long: give up */
#define ACK_TIMEOUT_MS 1200
#define ACK_RETRIES 2
#define PAIR_WINDOW_MS 60000
#define BACKOFF_MIN_MS 2000
#define BACKOFF_MAX_MS 8000

typedef enum { S_DISABLED, S_SUSPENDED, S_STANDBY, S_SEARCHING, S_CONNECTING, S_READY } svc_state_t;

static const char *const STATE_NAMES[] = { "disabled", "suspended", "standby", "searching", "connecting", "ready" };

typedef struct {
    bool active;
    uint32_t id;
    uint32_t boot_id;
    uint32_t sent_at;
    int retries;
} pending_t;

/* Console requests, picked up by the task (NVS from its own stack). */
static volatile bool s_req_session, s_req_enable, s_req_disable, s_req_pair, s_req_forget, s_req_cal, s_req_status, s_req_imu;
static volatile bool s_debug;

static QueueHandle_t s_q;
static svc_state_t s_state = S_DISABLED;
static bool s_enabled;
static aq_gesture_t s_gesture;
static aq_gesture_cfg_t s_gcfg;
static aq_shake_t s_shake;   /* the default feed gesture; pour with BOWWOW_AQUARIUM_POUR */

#if CONFIG_BOWWOW_AQUARIUM_POUR
#define READY_HINT "魚缸已連線 請扶正再倒"
#else
#define READY_HINT "魚缸已連線 晃兩下餵食"
#endif
static aq_status_t s_status;
static bool s_has_status;
static uint32_t s_req_ctr;
static pending_t s_pending;
static uint32_t s_backoff_ms = BACKOFF_MIN_MS, s_retry_at, s_last_rssi_at, s_last_near_at, s_last_dbg;
static uint32_t s_session_until, s_find_until;   /* 0: no session */
static bool s_imu_on;
static int s_rssi;
static uint32_t s_feeds_sent, s_feeds_ok;
static bool s_incompatible;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static bool due(uint32_t at, uint32_t now) { return (int32_t)(now - at) >= 0; }

static void hint(const char *text)
{
    /* Below Muse's own turns: never over a conversation. */
    if (muse_state_mode(NULL) != MUSE_MODE_IDLE) {
        ESP_LOGI(TAG, "hint skipped (Muse busy): %s", text);
        return;
    }
    muse_state_set_hint(text);
}

/* ---- Settings (own namespace, written only on change) ------------------ */

/* Deferred NVS writes: the task's PSRAM stack can't run flash operations. */
typedef struct {
    bool en_set, peer_set, cal_set, unbond;
    ble_addr_t unbond_addr;
    uint8_t en;
    bool has_peer;
    ble_addr_t peer;
    float cal[3];
} nvs_job_t;

static portMUX_TYPE s_nvs_lock = portMUX_INITIALIZER_UNLOCKED;
static nvs_job_t s_nvs_job;
static esp_timer_handle_t s_nvs_timer;

static void nvs_write_now(void *arg)
{
    nvs_job_t j;
    portENTER_CRITICAL(&s_nvs_lock);
    j = s_nvs_job;
    memset(&s_nvs_job, 0, sizeof(s_nvs_job));
    portEXIT_CRITICAL(&s_nvs_lock);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    uint8_t old;
    if (j.en_set && (nvs_get_u8(h, "en", &old) != ESP_OK || old != j.en)) nvs_set_u8(h, "en", j.en);
    if (j.peer_set) {
        if (j.has_peer) nvs_set_blob(h, "peer", &j.peer, sizeof(j.peer));
        else nvs_erase_key(h, "peer");
    }
    if (j.cal_set) nvs_set_blob(h, "cal", j.cal, sizeof(j.cal));
    if (j.unbond) ble_store_util_delete_peer(&j.unbond_addr);   /* only this tank's keys */
    nvs_set_u8(h, "ver", NVS_VERSION);
    esp_err_t err = nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "settings saved (%s)", esp_err_to_name(err));
}

static void nvs_kick(void)
{
    if (s_nvs_timer) {
        esp_timer_stop(s_nvs_timer);
        esp_timer_start_once(s_nvs_timer, 1000);
    }
}

static void save_enabled(bool en)
{
    portENTER_CRITICAL(&s_nvs_lock);
    s_nvs_job.en_set = true;
    s_nvs_job.en = en;
    portEXIT_CRITICAL(&s_nvs_lock);
    nvs_kick();
}

static void save_peer(const ble_addr_t *peer)
{
    portENTER_CRITICAL(&s_nvs_lock);
    s_nvs_job.peer_set = true;
    s_nvs_job.has_peer = peer != NULL;
    if (peer) s_nvs_job.peer = *peer;
    portEXIT_CRITICAL(&s_nvs_lock);
    nvs_kick();
}

static void save_cal(const float cal[3])
{
    portENTER_CRITICAL(&s_nvs_lock);
    s_nvs_job.cal_set = true;
    memcpy(s_nvs_job.cal, cal, sizeof(s_nvs_job.cal));
    portEXIT_CRITICAL(&s_nvs_lock);
    nvs_kick();
}

static void load_settings(void)
{
    s_enabled = CONFIG_BOWWOW_AQUARIUM_DEFAULT_ON;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t ver = 0, en;
    nvs_get_u8(h, "ver", &ver);
    if (ver == NVS_VERSION) {
        if (nvs_get_u8(h, "en", &en) == ESP_OK) s_enabled = en;
        ble_addr_t peer;
        size_t n = sizeof(peer);
        if (nvs_get_blob(h, "peer", &peer, &n) == ESP_OK && n == sizeof(peer)) aqb_set_authorized(&peer);
        float cal[3];
        n = sizeof(cal);
        if (nvs_get_blob(h, "cal", cal, &n) == ESP_OK && n == sizeof(cal)) {
            memcpy(s_gcfg.upright, cal, sizeof(cal));
            for (int i = 0; i < 3; i++) s_gcfg.exit_axis[i] = -cal[i];
        }
    }
    nvs_close(h);
}

/* ---- Link and gesture -------------------------------------------------- */

static void imu_set(bool on)
{
    if (on == s_imu_on) return;
    if (on) s_imu_on = aq_imu_open();
    else {
        aq_imu_close();
        s_imu_on = false;
    }
}

static void send_simple(aq_op_t op)
{
    if (!aqb_linked() || !s_has_status) return;
    uint8_t b[AQ_CMD_LEN];
    aq_cmd_t c = aq_cmd(op, s_status.boot_id, aq_next_request_id(&s_req_ctr));
    aq_encode_cmd(&c, b);
    int rc = aqb_write_cmd(b);
    if (rc) ESP_LOGW(TAG, "%s rc=%d", op == AQ_OP_NEAR ? "NEAR" : "FAR", rc);
}

static void leave_near(bool send_far)
{
    if (s_state == S_READY && send_far) send_simple(AQ_OP_FAR);
    aq_gesture_set_active(&s_gesture, false);
    aq_shake_set_active(&s_shake, false);
    imu_set(false);
}

static void pending_unconfirmed(const char *why)
{
    if (!s_pending.active) return;
    ESP_LOGW(TAG, "feed %08lx unconfirmed: %s", (unsigned long)s_pending.id, why);
    s_pending.active = false;
    hint("餵食未確認 請再試");
}

static void link_down(void)
{
    pending_unconfirmed("link lost");
    leave_near(false);
    s_has_status = false;
}

static void set_state(svc_state_t st)
{
    if (st == s_state) return;
    ESP_LOGI(TAG, "%s -> %s", STATE_NAMES[s_state], STATE_NAMES[st]);
    s_state = st;
}

static void backoff(uint32_t now, uint32_t ms)
{
    s_retry_at = now + ms;
}

static void send_feed(uint32_t now, bool retry)
{
    uint8_t b[AQ_CMD_LEN];
    aq_cmd_t c = aq_cmd(AQ_OP_FEED, s_pending.boot_id, s_pending.id);
    aq_encode_cmd(&c, b);
    int rc = aqb_write_cmd(b);
    s_pending.sent_at = now;
    ESP_LOGI(TAG, "FEED %08lx %s (rc=%d)", (unsigned long)s_pending.id, retry ? "resent" : "sent", rc);
}

static void handle_ack(const aq_ack_t *a)
{
    if (!s_pending.active || a->request_id != s_pending.id) {
        ESP_LOGI(TAG, "ack for %08lx ignored", (unsigned long)a->request_id);
        return;
    }
    uint32_t latency = now_ms() - s_pending.sent_at;
    s_pending.active = false;
    ESP_LOGI(TAG, "ack %s for %08lx", aq_result_name(a->result), (unsigned long)a->request_id);
    switch (a->result) {
    case AQ_ACCEPTED:
        s_feeds_ok++;
        ESP_LOGI(TAG, "fed %u pellets (ack after %lu ms of the last send)", a->accepted_count, (unsigned long)latency);
        hint("餵食成功 12顆");
        break;
    case AQ_COOLDOWN: hint("魚缸冷卻中 請稍候"); break;
    case AQ_NOT_NEAR: hint("離魚缸太遠"); break;
    case AQ_BUSY: hint("魚缸忙碌中"); break;
    case AQ_WRONG_BOOT: hint("魚缸已重啟 未確認"); break;
    case AQ_UNAUTHORIZED: hint("未授權 請重新配對"); break;
    default: hint("餵食被拒絕"); break;
    }
}

static void handle_event(const aqb_event_t *ev, uint32_t now)
{
    switch (ev->type) {
    case AQB_EV_PAIRED:
        save_peer(&ev->peer);
        aqb_set_pairing_until(0);
        hint("魚缸配對完成");
        break;
    case AQB_EV_LINK_UP:
        s_status = ev->status;
        s_has_status = true;
        s_incompatible = false;
        s_backoff_ms = BACKOFF_MIN_MS;
        break;   /* the loop makes it READY while a session lasts */
    case AQB_EV_STATUS:
        s_status = ev->status;
        s_has_status = true;
        printf("@aqua status boot=%08lx flags=%u feeds=%lu care_min=%lu satiety=%u/%u affinity=%u/%u growth=%u/%u\n",
               (unsigned long)s_status.boot_id, s_status.flags, (unsigned long)s_status.feed_count,
               (unsigned long)s_status.care_minutes, s_status.satiety[0], s_status.satiety[1],
               s_status.affinity[0], s_status.affinity[1], s_status.growth[0], s_status.growth[1]);
        break;
    case AQB_EV_ACK:
        handle_ack(&ev->ack);
        break;
    case AQB_EV_UNAUTHORIZED:
        hint("不是配對的魚缸");
        s_session_until = 0;   /* no use trying again: pair first */
        break;
    case AQB_EV_INCOMPATIBLE:
        s_incompatible = true;
        hint("魚缸版本不相容");
        s_session_until = 0;
        break;
    case AQB_EV_LINK_DOWN:
        link_down();
        if (s_session_until && s_state != S_DISABLED && s_state != S_SUSPENDED) {
            set_state(S_SEARCHING);   /* lost mid-session: find it again */
            s_find_until = now + FIND_MS;
            backoff(now, s_backoff_ms);
            s_backoff_ms = s_backoff_ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : s_backoff_ms * 2;
        }
        break;
    }
}

static bool should_suspend(void)
{
    /* Muse first: a conversation, Phone setup (one connection only), the stack being down. */
    return muse_state_mode(NULL) != MUSE_MODE_IDLE || !ble_server_is_synced() || ble_server_is_advertising();
}

static void stop_link(void)
{
    leave_near(true);
    aqb_scan_stop();
    aqb_disconnect();
}

static void tick_near(uint32_t now)
{
    if (!s_imu_on) return;
    float a[3];
    if (!aq_imu_read(a)) return;
#if CONFIG_BOWWOW_AQUARIUM_POUR
    aq_gesture_event_t ev = aq_gesture_update(&s_gesture, a[0], a[1], a[2], now);
    if (s_debug && now - s_last_dbg >= 250) {
        s_last_dbg = now;
        printf("@aqua imu %.2f %.2f %.2f tilt=%.0f exit=%.2f %s\n", a[0], a[1], a[2], s_gesture.last_tilt_deg,
               s_gesture.last_exit_dot, aq_gesture_state_name(s_gesture.state));
    }
#else
    aq_gesture_event_t ev = aq_shake_update(&s_shake, a[0], a[1], a[2], now);
    if (s_debug && (now - s_last_dbg >= 250 || s_shake.last_mag >= s_shake.cfg.peak_g)) {
        s_last_dbg = now;
        printf("@aqua imu |a|=%.2f peaks=%d%s\n", s_shake.last_mag, s_shake.count, s_shake.locked ? " locked" : "");
    }
#endif
    if (ev == AQG_EV_ARMED) {
        ESP_LOGI(TAG, "armed: pour to feed");
    } else if (ev == AQG_EV_FEED) {
        if (s_pending.active || !aqb_linked() || !s_has_status) {
            ESP_LOGI(TAG, "gesture ignored (pending or not linked)");
            return;
        }
        s_pending = (pending_t){ true, aq_next_request_id(&s_req_ctr), s_status.boot_id, now, 0 };
        s_session_until = now + SESSION_MS;
        s_feeds_sent++;
        send_feed(now, false);
        hint("餵食中...");
    }
}

static void start_session(uint32_t now)
{
    s_session_until = now + SESSION_MS;
    if (aqb_linked()) {
        hint(READY_HINT);
        return;
    }
    s_find_until = now + FIND_MS;
    s_retry_at = now;
    s_backoff_ms = BACKOFF_MIN_MS;
    hint("連線魚缸中...");
}

static void run_console_requests(uint32_t now)
{
    if (s_req_session) {
        s_req_session = false;
        ble_addr_t peer;
        if (!s_enabled) {
            ESP_LOGI(TAG, "tap: skill off");
        } else if (!aqb_authorized(&peer)) {
            hint("請先配對魚缸");
        } else {
            start_session(now);
        }
    }
    if (s_req_enable) {
        s_req_enable = false;
        s_enabled = true;
        save_enabled(true);
        printf("@aqua enabled\n");
    }
    if (s_req_disable) {
        s_req_disable = false;
        s_enabled = false;
        save_enabled(false);
        printf("@aqua disabled\n");
    }
    if (s_req_pair) {
        s_req_pair = false;
        aqb_set_pairing_until(now + PAIR_WINDOW_MS);
        start_session(now);   /* look for the tank now */
        printf("@aqua pairing window open 60 s\n");
        hint("魚缸配對開啟 60秒");
    }
    if (s_req_forget) {
        s_req_forget = false;
        ble_addr_t old;
        if (aqb_authorized(&old)) {
            portENTER_CRITICAL(&s_nvs_lock);
            s_nvs_job.unbond = true;
            s_nvs_job.unbond_addr = old;
            portEXIT_CRITICAL(&s_nvs_lock);
        }
        save_peer(NULL);
        aqb_set_authorized(NULL);
        stop_link();
        printf("@aqua tank forgotten (other bonds untouched)\n");
    }
    if (s_req_cal || s_req_imu) {
        bool was = s_imu_on;
        imu_set(true);
        float sum[3] = { 0 }, a[3];
        int n = 0;
        for (int i = 0; i < 20; i++) {
            if (aq_imu_read(a)) {
                for (int k = 0; k < 3; k++) sum[k] += a[k];
                n++;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (!was) imu_set(false);
        if (!n) {
            printf("@aqua imu error (status %d)\n", aq_imu_internal_status());
        } else {
            for (int k = 0; k < 3; k++) sum[k] /= n;
            printf("@aqua imu avg %.3f %.3f %.3f (internal_status %d)\n", sum[0], sum[1], sum[2],
                   aq_imu_internal_status());
            if (s_req_cal) {
                memcpy(s_gcfg.upright, sum, sizeof(sum));
                for (int i = 0; i < 3; i++) s_gcfg.exit_axis[i] = -sum[i];
                aq_gesture_init(&s_gesture, &s_gcfg);
                if (s_state == S_READY) aq_gesture_set_active(&s_gesture, true);   /* init leaves it idle */
                save_cal(sum);
                printf("@aqua calibrated: upright = this pose, feed opening = its top\n");
            }
        }
        s_req_cal = s_req_imu = false;
    }
    if (s_req_status) {
        s_req_status = false;
        UBaseType_t hw = uxTaskGetStackHighWaterMark(NULL);
        printf("@aqua state=%s enabled=%d gesture=%s rssi=%d session_s=%ld imu=%d pending=%d sent=%lu ok=%lu"
               " incompatible=%d stack_free=%u\n",
               STATE_NAMES[s_state], s_enabled,
#if CONFIG_BOWWOW_AQUARIUM_POUR
               aq_gesture_state_name(s_gesture.state),
#else
               !s_shake.active ? "idle" : s_shake.locked ? "shake_locked" : "shake_ready",
#endif
               s_rssi, s_session_until ? (long)((int32_t)(s_session_until - now) / 1000) : 0L,
               s_imu_on, s_pending.active, (unsigned long)s_feeds_sent, (unsigned long)s_feeds_ok, s_incompatible,
               (unsigned)hw);
        if (aqb_linked()) aqb_read_status();   /* one read on request, never polled */
    }
}

static void task(void *arg)
{
    aq_gesture_init(&s_gesture, &s_gcfg);
    s_req_ctr = esp_random();
    for (;;) {
        aqb_event_t ev;
        uint32_t wait = s_imu_on ? TICK_READY_MS : TICK_IDLE_MS;
        while (xQueueReceive(s_q, &ev, pdMS_TO_TICKS(wait)) == pdTRUE) {
            handle_event(&ev, now_ms());
            wait = 0;
        }
        uint32_t now = now_ms();
        run_console_requests(now);

        if (!s_enabled) {
            if (s_state != S_DISABLED) {
                stop_link();
                set_state(S_DISABLED);
            }
            continue;
        }
        if (should_suspend()) {
            if (s_state != S_SUSPENDED) {
                if (!ble_server_is_synced()) {
                    link_down();
                    aqb_reset();
                } else {
                    leave_near(true);   /* FAR, keep the link; a pending ACK still lands */
                    aqb_scan_stop();
                    if (ble_server_is_advertising()) aqb_disconnect();
                }
                set_state(S_SUSPENDED);
            }
            if (s_pending.active && due(s_pending.sent_at + ACK_TIMEOUT_MS * (ACK_RETRIES + 1), now)) {
                pending_unconfirmed("timeout while suspended");
            }
            continue;
        }
        if (s_state == S_DISABLED || s_state == S_SUSPENDED) set_state(S_STANDBY);   /* READY again below */

        /* No session: nothing on the air (a link still closing ends by itself). */
        if (!s_session_until) {
            if (s_state != S_STANDBY) {
                leave_near(true);
                aqb_scan_stop();
                aqb_disconnect();
                set_state(S_STANDBY);
            }
            continue;
        }
        if (due(s_session_until, now)) {
            ESP_LOGI(TAG, "session over");
            hint(aqb_linked() ? "魚缸已斷線" : "找不到魚缸");
            s_session_until = 0;
            continue;
        }

        /* Not linked: scan until found, or give up. */
        if (!aqb_linked()) {
            if (due(s_find_until, now)) {
                ESP_LOGI(TAG, "no tank found");
                hint("找不到魚缸");
                s_session_until = 0;
            } else if (aqb_busy()) {
                set_state(S_CONNECTING);
            } else {
                if (s_state != S_SEARCHING) set_state(S_SEARCHING);
                if (due(s_retry_at, now) && !aqb_scanning()) aqb_scan_start(CONFIG_BOWWOW_AQUARIUM_CONNECT_DBM);
            }
            continue;
        }

        /* Linked: ready to feed, the tank told we're near (its lease is 6 s). */
        if (s_state != S_READY) {
            set_state(S_READY);
            send_simple(AQ_OP_NEAR);
            s_last_near_at = now;
            aq_gesture_set_active(&s_gesture, true);
            aq_shake_set_active(&s_shake, true);
            imu_set(true);
            hint(READY_HINT);
        }
        if (now - s_last_rssi_at >= RSSI_EVERY_MS) {
            s_last_rssi_at = now;
            aqb_rssi(&s_rssi);
        }
        if (now - s_last_near_at >= NEAR_REFRESH_MS) {
            s_last_near_at = now;
            send_simple(AQ_OP_NEAR);   /* new request ID each time */
        }
        tick_near(now);
        if (s_pending.active && due(s_pending.sent_at + ACK_TIMEOUT_MS, now)) {
            bool same = s_has_status && s_status.boot_id == s_pending.boot_id;
            if (s_pending.retries < ACK_RETRIES && aqb_linked() && s_state == S_READY && same) {
                s_pending.retries++;
                send_feed(now, true);   /* the same packet, the same request ID */
            } else {
                pending_unconfirmed("no ack");
            }
        }
    }
}

void aquarium_service_start(void)
{
    static bool started;
    if (started) return;
    started = true;
    aq_shake_cfg_t sc;
    aq_shake_defaults(&sc);
    aq_shake_init(&s_shake, &sc);
    aq_gesture_defaults(&s_gcfg);
    s_gcfg.upright[0] = CONFIG_BOWWOW_AQUARIUM_UPRIGHT_X / 100.0f;
    s_gcfg.upright[1] = CONFIG_BOWWOW_AQUARIUM_UPRIGHT_Y / 100.0f;
    s_gcfg.upright[2] = CONFIG_BOWWOW_AQUARIUM_UPRIGHT_Z / 100.0f;
    for (int i = 0; i < 3; i++) s_gcfg.exit_axis[i] = -s_gcfg.upright[i];
    s_gcfg.tilt_min_deg = CONFIG_BOWWOW_AQUARIUM_TILT_DEG;
    s_gcfg.exit_dot_min = CONFIG_BOWWOW_AQUARIUM_EXIT_DOT_PCT / 100.0f;
    s_q = xQueueCreate(8, sizeof(aqb_event_t));
    aqb_init(s_q);
    load_settings();   /* here: NVS reads need this caller's internal stack */
    const esp_timer_create_args_t ta = { .callback = nvs_write_now, .name = "aqua_nvs" };
    esp_timer_create(&ta, &s_nvs_timer);
    if (xTaskCreateWithCaps(task, "aquarium", 3584, NULL, 3, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the aquarium task: skill off");
    }
}

void aquarium_talk_tap(void)
{
    s_req_session = true;   /* the task starts the session */
}

bool aquarium_console_command(const char *line)
{
    if (strncmp(line, "aqua", 4) != 0) return false;
    const char *w = line + 4;
    if (!*w || !strcmp(w, ".status")) s_req_status = true;
    else if (!strcmp(w, ".on")) s_req_enable = true;
    else if (!strcmp(w, ".off")) s_req_disable = true;
    else if (!strcmp(w, ".pair")) s_req_pair = true;
    else if (!strcmp(w, ".connect")) s_req_session = true;
    else if (!strcmp(w, ".forget")) s_req_forget = true;
    else if (!strcmp(w, ".cal")) s_req_cal = true;
    else if (!strcmp(w, ".imu")) s_req_imu = true;
    else if (!strcmp(w, ".debug=1")) s_debug = true;
    else if (!strcmp(w, ".debug=0")) s_debug = false;
    else {
        printf("@aqua usage: aqua[.status|.connect|.on|.off|.pair|.forget|.cal|.imu|.debug=0/1]\n");
        return true;
    }
    printf("@aqua ok\n");
    return true;
}
