/*
 * The aquarium's GATT client on the shared NimBLE host (main/ble_server.c owns
 * the stack). Callbacks run on the NimBLE host task and only post events.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "host/ble_hs.h"

#include "aquarium_protocol.h"

typedef enum {
    AQB_EV_LINK_UP,        /* secure, authorized, Ack subscribed, Status read */
    AQB_EV_LINK_DOWN,      /* disconnected or failed before LINK_UP */
    AQB_EV_UNAUTHORIZED,   /* a tank we aren't paired with: dropped */
    AQB_EV_PAIRED,         /* the pairing window bonded this tank (peer set) */
    AQB_EV_ACK,
    AQB_EV_STATUS,         /* a later Status read */
    AQB_EV_INCOMPATIBLE,   /* Status didn't decode as v1 */
} aqb_event_type_t;

typedef struct {
    aqb_event_type_t type;
    int reason;
    ble_addr_t peer;
    aq_ack_t ack;
    aq_status_t status;
} aqb_event_t;

void aqb_init(QueueHandle_t events);
/* The bonded tank's identity address; NULL forgets it. */
void aqb_set_authorized(const ble_addr_t *peer);
/* Until this time (ms, esp_timer), a new tank may bond and become authorized. */
void aqb_set_pairing_until(uint32_t until_ms);

/* Passive low-duty scan; connects to the first tank advertising the service at
 * or above connect_dbm. */
bool aqb_scan_start(int connect_dbm);
void aqb_scan_stop(void);
bool aqb_scanning(void);
bool aqb_busy(void);        /* connecting or connected */
bool aqb_linked(void);      /* LINK_UP posted and still connected */
void aqb_disconnect(void);
/* Forget all link state without touching the stack (it stopped under us). */
void aqb_reset(void);
/* The authorized tank, if any. */
bool aqb_authorized(ble_addr_t *out);

int aqb_write_cmd(const uint8_t cmd[AQ_CMD_LEN]);
int aqb_read_status(void);
bool aqb_rssi(int *out);
