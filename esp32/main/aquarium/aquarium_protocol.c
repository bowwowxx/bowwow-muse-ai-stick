/*
 * Bowwow Aquarium BLE Protocol v1: pure encode/decode.
 */
#include "aquarium_protocol.h"

#include <string.h>

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void aq_uuid128(uint8_t which, uint8_t out[16])
{
    /* 8e2100WW-7b44-4f91-a7d2-1c0a6e120001, written last byte first. */
    static const uint8_t base[16] = {
        0x01, 0x00, 0x12, 0x6e, 0x0a, 0x1c, 0xd2, 0xa7,
        0x91, 0x4f, 0x44, 0x7b, 0x00, 0x00, 0x21, 0x8e,
    };
    memcpy(out, base, 16);
    out[12] = which;
}

aq_cmd_t aq_cmd(aq_op_t op, uint32_t boot_id, uint32_t request_id)
{
    aq_cmd_t c = { (uint8_t)op, boot_id, request_id, op == AQ_OP_FEED ? AQ_FEED_AMOUNT : 0 };
    return c;
}

void aq_encode_cmd(const aq_cmd_t *in, uint8_t out[AQ_CMD_LEN])
{
    out[0] = AQ_VERSION;
    out[1] = in->op;
    put32(out + 2, in->boot_id);
    put32(out + 6, in->request_id);
    out[10] = in->amount;
    out[11] = 0;
}

void aq_encode_ack(const aq_ack_t *in, uint8_t out[AQ_ACK_LEN])
{
    out[0] = AQ_VERSION;
    out[1] = AQ_OP_FEED;
    put32(out + 2, in->boot_id);
    put32(out + 6, in->request_id);
    out[10] = in->result;
    out[11] = in->accepted_count;
}

void aq_encode_status(const aq_status_t *in, uint8_t out[AQ_STATUS_LEN])
{
    out[0] = AQ_VERSION;
    out[1] = in->flags;
    put32(out + 2, in->boot_id);
    put32(out + 6, in->feed_count);
    put32(out + 10, in->care_minutes);
    out[14] = in->satiety[0];
    out[15] = in->satiety[1];
    out[16] = in->affinity[0];
    out[17] = in->affinity[1];
    out[18] = in->growth[0];
    out[19] = in->growth[1];
}

bool aq_decode_cmd(const uint8_t *buf, size_t len, aq_cmd_t *out)
{
    if (!buf || len != AQ_CMD_LEN || buf[0] != AQ_VERSION || buf[11] != 0) return false;
    uint8_t op = buf[1];
    if (op < AQ_OP_NEAR || op > AQ_OP_FEED) return false;
    if (buf[10] != (op == AQ_OP_FEED ? AQ_FEED_AMOUNT : 0)) return false;
    out->op = op;
    out->boot_id = get32(buf + 2);
    out->request_id = get32(buf + 6);
    out->amount = buf[10];
    return true;
}

bool aq_decode_ack(const uint8_t *buf, size_t len, aq_ack_t *out)
{
    if (!buf || len != AQ_ACK_LEN || buf[0] != AQ_VERSION || buf[1] != AQ_OP_FEED) return false;
    uint8_t result = buf[10], count = buf[11];
    if (result > AQ_UNAUTHORIZED) return false;
    if (count != (result == AQ_ACCEPTED ? AQ_FEED_AMOUNT : 0)) return false;
    out->boot_id = get32(buf + 2);
    out->request_id = get32(buf + 6);
    out->result = result;
    out->accepted_count = count;
    return true;
}

bool aq_decode_status(const uint8_t *buf, size_t len, aq_status_t *out)
{
    if (!buf || len != AQ_STATUS_LEN || buf[0] != AQ_VERSION) return false;
    if (buf[1] & ~(AQ_FLAG_NEAR | AQ_FLAG_FEEDING | AQ_FLAG_NIGHT)) return false;
    uint32_t boot = get32(buf + 2);
    if (boot == 0) return false;
    for (int i = 14; i < 20; i++) {
        if (buf[i] > 100) return false;
    }
    out->flags = buf[1];
    out->boot_id = boot;
    out->feed_count = get32(buf + 6);
    out->care_minutes = get32(buf + 10);
    out->satiety[0] = buf[14];
    out->satiety[1] = buf[15];
    out->affinity[0] = buf[16];
    out->affinity[1] = buf[17];
    out->growth[0] = buf[18];
    out->growth[1] = buf[19];
    return true;
}

uint32_t aq_next_request_id(uint32_t *counter)
{
    (*counter)++;
    if (*counter == 0) (*counter)++;
    return *counter;
}

const char *aq_result_name(uint8_t result)
{
    static const char *const names[] = {
        "ACCEPTED", "COOLDOWN", "NOT_NEAR", "BUSY", "BAD_REQUEST", "WRONG_BOOT", "UNAUTHORIZED",
    };
    return result <= AQ_UNAUTHORIZED ? names[result] : "UNKNOWN";
}
