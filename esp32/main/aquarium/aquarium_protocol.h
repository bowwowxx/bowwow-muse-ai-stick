/*
 * Bowwow Aquarium BLE Protocol v1: pure encode/decode, no ESP-IDF.
 * Little-endian, serialized by hand; see AQUARIUM_INTEGRATION.md.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AQ_VERSION 1
#define AQ_CMD_LEN 12
#define AQ_ACK_LEN 12
#define AQ_STATUS_LEN 20
#define AQ_FEED_AMOUNT 12

/* Service and characteristic UUIDs, 8e2100xx-7b44-4f91-a7d2-1c0a6e120001. */
#define AQ_UUID_SERVICE 0x01
#define AQ_UUID_COMMAND 0x02
#define AQ_UUID_ACK 0x03
#define AQ_UUID_STATUS 0x04
/* The 16 bytes of one of the UUIDs above, little-endian (NimBLE's order). */
void aq_uuid128(uint8_t which, uint8_t out[16]);

typedef enum { AQ_OP_NEAR = 1, AQ_OP_FAR = 2, AQ_OP_FEED = 3 } aq_op_t;

typedef enum {
    AQ_ACCEPTED = 0,
    AQ_COOLDOWN = 1,
    AQ_NOT_NEAR = 2,
    AQ_BUSY = 3,
    AQ_BAD_REQUEST = 4,
    AQ_WRONG_BOOT = 5,
    AQ_UNAUTHORIZED = 6,
} aq_result_t;

typedef struct {
    uint8_t op;
    uint32_t boot_id;
    uint32_t request_id;
    uint8_t amount;
} aq_cmd_t;

typedef struct {
    uint32_t boot_id;
    uint32_t request_id;
    uint8_t result;
    uint8_t accepted_count;
} aq_ack_t;

#define AQ_FLAG_NEAR 0x01
#define AQ_FLAG_FEEDING 0x02
#define AQ_FLAG_NIGHT 0x04

typedef struct {
    uint8_t flags;
    uint32_t boot_id;
    uint32_t feed_count;
    uint32_t care_minutes;
    uint8_t satiety[2];
    uint8_t affinity[2];
    uint8_t growth[2];
} aq_status_t;

/* A command with the fixed amount for its opcode (12 for FEED, else 0). */
aq_cmd_t aq_cmd(aq_op_t op, uint32_t boot_id, uint32_t request_id);

void aq_encode_cmd(const aq_cmd_t *in, uint8_t out[AQ_CMD_LEN]);
void aq_encode_ack(const aq_ack_t *in, uint8_t out[AQ_ACK_LEN]);
void aq_encode_status(const aq_status_t *in, uint8_t out[AQ_STATUS_LEN]);

/* False for a wrong length, version, opcode, amount, reserved byte or range. */
bool aq_decode_cmd(const uint8_t *buf, size_t len, aq_cmd_t *out);
bool aq_decode_ack(const uint8_t *buf, size_t len, aq_ack_t *out);
bool aq_decode_status(const uint8_t *buf, size_t len, aq_status_t *out);

/* The next request ID after *counter, never 0; updates *counter. */
uint32_t aq_next_request_id(uint32_t *counter);

const char *aq_result_name(uint8_t result);

#ifdef __cplusplus
}
#endif
