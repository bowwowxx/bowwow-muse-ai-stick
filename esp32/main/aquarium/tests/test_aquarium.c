/*
 * Host tests for the aquarium skill's pure modules:
 *   cc -std=c11 -Wall -Wextra -I.. ../aquarium_protocol.c ../aquarium_motion.c test_aquarium.c -lm -o /tmp/t && /tmp/t
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aquarium_motion.h"
#include "aquarium_protocol.h"

static int s_fail, s_pass;
#define CHECK(c) do { if (c) s_pass++; else { s_fail++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool hex_eq(const uint8_t *b, size_t n, const char *hex)
{
    if (strlen(hex) + 1 < n * 3) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(hex + i * 3, "%2x", &v) != 1 || v != b[i]) return false;
    }
    return true;
}

static size_t parse_hex(const char *hex, uint8_t *out)
{
    size_t n = 0, len = strlen(hex);
    unsigned v;
    while (n * 3 + 2 <= len && sscanf(hex + n * 3, "%2x", &v) == 1) out[n++] = (uint8_t)v;
    return n;
}

static void test_vectors(void)
{
    uint8_t b[20];
    aq_cmd_t feed = aq_cmd(AQ_OP_FEED, 0x12345678, 0x01020304);
    aq_encode_cmd(&feed, b);
    CHECK(hex_eq(b, 12, "01 03 78 56 34 12 04 03 02 01 0C 00"));

    aq_cmd_t near = aq_cmd(AQ_OP_NEAR, 0x12345678, 0x01020304);
    aq_encode_cmd(&near, b);
    CHECK(hex_eq(b, 12, "01 01 78 56 34 12 04 03 02 01 00 00"));

    aq_ack_t ack;
    size_t n = parse_hex("01 03 78 56 34 12 04 03 02 01 00 0C", b);
    CHECK(aq_decode_ack(b, n, &ack) && ack.result == AQ_ACCEPTED && ack.accepted_count == 12
          && ack.boot_id == 0x12345678 && ack.request_id == 0x01020304);
    uint8_t re[12];
    aq_encode_ack(&ack, re);
    CHECK(!memcmp(re, b, 12));

    n = parse_hex("01 03 78 56 34 12 04 03 02 01 01 00", b);
    CHECK(aq_decode_ack(b, n, &ack) && ack.result == AQ_COOLDOWN && ack.accepted_count == 0);

    aq_status_t st;
    n = parse_hex("01 01 78 56 34 12 05 00 00 00 3C 00 00 00 50 41 14 1E 0A 0C", b);
    CHECK(aq_decode_status(b, n, &st) && st.flags == AQ_FLAG_NEAR && st.feed_count == 5 && st.care_minutes == 60
          && st.satiety[0] == 80 && st.satiety[1] == 65 && st.affinity[0] == 20 && st.affinity[1] == 30
          && st.growth[0] == 10 && st.growth[1] == 12);
    uint8_t rs[20];
    aq_encode_status(&st, rs);
    CHECK(!memcmp(rs, b, 20));

    aq_cmd_t dc;
    aq_encode_cmd(&feed, b);
    CHECK(aq_decode_cmd(b, 12, &dc) && dc.op == AQ_OP_FEED && dc.amount == 12 && dc.request_id == 0x01020304);
}

static void test_rejects(void)
{
    uint8_t b[20];
    aq_ack_t ack;
    aq_status_t st;
    aq_cmd_t c;
    size_t n = parse_hex("01 03 78 56 34 12 04 03 02 01 00 0C", b);
    CHECK(!aq_decode_ack(b, n - 1, &ack));             /* truncated */
    CHECK(!aq_decode_ack(b, 13, &ack));                /* too long */
    b[0] = 2;  CHECK(!aq_decode_ack(b, n, &ack));      /* version */
    b[0] = 1; b[1] = 1; CHECK(!aq_decode_ack(b, n, &ack));   /* opcode */
    b[1] = 3; b[10] = 7; CHECK(!aq_decode_ack(b, n, &ack));  /* result range */
    b[10] = 0; b[11] = 5; CHECK(!aq_decode_ack(b, n, &ack)); /* accepted count */
    b[10] = 1; b[11] = 12; CHECK(!aq_decode_ack(b, n, &ack));
    CHECK(!aq_decode_ack(NULL, 12, &ack));

    n = parse_hex("01 01 78 56 34 12 05 00 00 00 3C 00 00 00 50 41 14 1E 0A 0C", b);
    b[1] = 0x08; CHECK(!aq_decode_status(b, n, &st));  /* reserved flag */
    b[1] = 0x01; b[14] = 101; CHECK(!aq_decode_status(b, n, &st));
    b[14] = 80; b[2] = b[3] = b[4] = b[5] = 0; CHECK(!aq_decode_status(b, n, &st));   /* zero boot id */
    CHECK(!aq_decode_status(b, 19, &st));

    aq_cmd_t feed = aq_cmd(AQ_OP_FEED, 1, 2);
    aq_encode_cmd(&feed, b);
    b[11] = 1; CHECK(!aq_decode_cmd(b, 12, &c));       /* reserved */
    b[11] = 0; b[10] = 11; CHECK(!aq_decode_cmd(b, 12, &c));  /* amount */
    b[10] = 12; b[1] = 4; CHECK(!aq_decode_cmd(b, 12, &c));   /* opcode */
    aq_cmd_t far = aq_cmd(AQ_OP_FAR, 1, 2);
    CHECK(far.amount == 0);

    uint32_t ctr = 0xFFFFFFFE;
    CHECK(aq_next_request_id(&ctr) == 0xFFFFFFFF);
    CHECK(aq_next_request_id(&ctr) == 1);             /* skips 0 */

    uint8_t u[16];
    aq_uuid128(AQ_UUID_COMMAND, u);
    CHECK(u[15] == 0x8e && u[14] == 0x21 && u[13] == 0x00 && u[12] == 0x02 && u[0] == 0x01 && u[3] == 0x6e);
}

static aq_prox_cfg_t prox_cfg(void)
{
    aq_prox_cfg_t c = { -45, 800, -65, 1500, 0.25f };
    return c;
}

static void test_proximity(void)
{
    aq_prox_cfg_t cfg = prox_cfg();
    aq_prox_t p;
    aq_prox_init(&p, &cfg);
    uint32_t t = 0;
    int near = 0, far = 0;
    /* Sitting at -55 (between thresholds): never near. */
    for (int i = 0; i < 100; i++, t += 200) if (aq_prox_update(&p, -55, t) == AQ_PROX_NEAR) near++;
    CHECK(near == 0 && !p.near);
    /* One strong spike doesn't make it near. */
    aq_prox_update(&p, -20, t); t += 200;
    for (int i = 0; i < 3; i++, t += 200) if (aq_prox_update(&p, -55, t) == AQ_PROX_NEAR) near++;
    CHECK(near == 0);
    /* Close for long enough: near once. */
    uint32_t start = t;
    uint32_t at = 0;
    for (int i = 0; i < 20; i++, t += 200) {
        if (aq_prox_update(&p, -40, t) == AQ_PROX_NEAR) { near++; if (!at) at = t; }
    }
    CHECK(near == 1 && p.near && at - start >= 800);
    /* Walk away: far after the exit hold, once. */
    for (int i = 0; i < 30; i++, t += 200) if (aq_prox_update(&p, -75, t) == AQ_PROX_FAR) far++;
    CHECK(far == 1 && !p.near);
    aq_prox_reset(&p);
    CHECK(!p.has && !p.near);
}

/* A sample stream generator in the default frame: upright gravity is -y. */
static aq_gesture_event_t feed_pose(aq_gesture_t *g, float tilt_deg, uint32_t *t, uint32_t ms, int *feeds)
{
    float r = tilt_deg / 57.29578f;
    /* Rotating the device about z by tilt: the down vector moves from -y toward +x then +y. */
    float ax = sinf(r), ay = -cosf(r);
    aq_gesture_event_t last = AQG_EV_NONE;
    for (uint32_t e = 0; e < ms; e += 25, *t += 25) {
        aq_gesture_event_t ev = aq_gesture_update(g, ax, ay, 0, *t);
        if (ev == AQG_EV_FEED) (*feeds)++;
        if (ev != AQG_EV_NONE) last = ev;
    }
    return last;
}

static void test_gesture(void)
{
    aq_gesture_cfg_t cfg;
    aq_gesture_defaults(&cfg);
    aq_gesture_t g;
    aq_gesture_init(&g, &cfg);
    uint32_t t = 1000;
    int feeds = 0;

    /* Far away (inactive): pouring does nothing. */
    feed_pose(&g, 0, &t, 1000, &feeds);
    feed_pose(&g, 150, &t, 2000, &feeds);
    CHECK(feeds == 0 && g.state == AQG_IDLE);

    /* Near but already tilted: must be upright first. */
    aq_gesture_set_active(&g, true);
    feed_pose(&g, 150, &t, 3000, &feeds);
    CHECK(feeds == 0 && g.state == AQG_WAIT_UPRIGHT);

    /* Upright 300 ms arms; tilt 70 deg only (top not below horizontal): no feed. */
    feed_pose(&g, 0, &t, 600, &feeds);
    CHECK(g.state == AQG_ARMED);
    feed_pose(&g, 70, &t, 2000, &feeds);
    CHECK(feeds == 0);

    /* A pour (top down, 130 deg) held: exactly one feed. */
    feed_pose(&g, 130, &t, 2000, &feeds);
    CHECK(feeds == 1 && g.state == AQG_LOCKED);

    /* Staying tilted and shaking: no more. */
    for (int i = 0; i < 40; i++) {
        feed_pose(&g, 130, &t, 100, &feeds);
        aq_gesture_update(&g, 2.5f, 0, 0, t); t += 25;   /* jolt, out of the 0.75-1.25 g band */
    }
    CHECK(feeds == 1);

    /* Upright again but within the cooldown: still locked. */
    t = g.fed_at + 1000;
    feed_pose(&g, 0, &t, 1000, &feeds);
    CHECK(g.state == AQG_LOCKED);
    /* After the cooldown, upright re-arms and a new pour feeds again. */
    feed_pose(&g, 0, &t, 4000, &feeds);
    CHECK(g.state == AQG_ARMED);
    feed_pose(&g, 130, &t, 1000, &feeds);
    CHECK(feeds == 2);

    /* Short spike toward the pour pose: no feed. */
    feed_pose(&g, 0, &t, 7000, &feeds);
    CHECK(g.state == AQG_ARMED);
    feed_pose(&g, 130, &t, 100, &feeds);
    feed_pose(&g, 0, &t, 1000, &feeds);
    CHECK(feeds == 2);

    /* Leaving resets: back near, pouring at once does nothing. */
    aq_gesture_set_active(&g, false);
    aq_gesture_set_active(&g, true);
    feed_pose(&g, 130, &t, 2000, &feeds);
    CHECK(feeds == 2 && g.state == AQG_WAIT_UPRIGHT);

    /* Random jitter around upright never feeds. */
    unsigned seed = 1;
    for (int i = 0; i < 4000; i++, t += 25) {
        seed = seed * 1103515245u + 12345u;
        float j = ((seed >> 16) % 2000) / 1000.0f - 1.0f;
        if (aq_gesture_update(&g, 0.3f * j, -1.0f + 0.2f * j, 0.2f * j, t) == AQG_EV_FEED) feeds++;
    }
    CHECK(feeds == 2);
}

/* 40 Hz samples at 1 g, except |a| = 2.5 g at the listed peak times (ms). */
static int shake_run(aq_shake_t *sh, uint32_t t0, uint32_t dur, const uint32_t *peaks, int n)
{
    int feeds = 0;
    for (uint32_t t = 0; t < dur; t += 25) {
        float m = 1.0f;
        for (int i = 0; i < n; i++) {
            if (t <= peaks[i] && peaks[i] < t + 25) m = 2.5f;
        }
        if (aq_shake_update(sh, 0.0f, m, 0.0f, t0 + t) == AQG_EV_FEED) feeds++;
    }
    return feeds;
}

static void test_shake(void)
{
    aq_shake_cfg_t c;
    aq_shake_defaults(&c);
    aq_shake_t sh;
    const uint32_t two_shakes[] = { 100, 250, 400, 550 };
    const uint32_t one_swing[] = { 100, 250 };
    const uint32_t slow[] = { 100, 700, 1300 };
    const uint32_t bounce[] = { 100, 125, 150 };

    aq_shake_init(&sh, &c);
    CHECK(shake_run(&sh, 1000, 2000, two_shakes, 4) == 0);      /* not near */

    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 1000, 3000, NULL, 0) == 0);            /* held still */
    CHECK(shake_run(&sh, 4000, 2000, two_shakes, 4) == 1);      /* two shakes: one feed */

    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 10000, 2000, one_swing, 2) == 0);      /* one swing isn't enough */
    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 20000, 3000, slow, 3) == 0);           /* too slow */
    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 30000, 2000, bounce, 3) == 0);         /* a set-down bounce */

    /* Shaking for 10 s feeds once; still for a moment, then shaking again, feeds again. */
    uint32_t cont[80];
    for (int i = 0; i < 80; i++) cont[i] = 100 + (uint32_t)i * 125;
    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 40000, 10200, cont, 80) == 1);
    CHECK(shake_run(&sh, 50200, 1000, NULL, 0) == 0);
    CHECK(shake_run(&sh, 51200, 2000, two_shakes, 4) == 1);

    /* Within the cooldown: a second burst doesn't feed. */
    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 60000, 1000, two_shakes, 4) == 1);
    CHECK(shake_run(&sh, 61000, 1000, two_shakes, 4) == 0);
    CHECK(shake_run(&sh, 62000, 5000, NULL, 0) == 0);
    CHECK(shake_run(&sh, 67000, 1000, two_shakes, 4) == 1);

    /* Leaving forgets a half-done burst. */
    aq_shake_set_active(&sh, true);
    CHECK(shake_run(&sh, 70000, 300, two_shakes, 2) == 0);
    aq_shake_set_active(&sh, false);
    aq_shake_set_active(&sh, true);
    const uint32_t last[] = { 100 };
    CHECK(shake_run(&sh, 70300, 1000, last, 1) == 0);
}

int main(void)
{
    test_vectors();
    test_rejects();
    test_proximity();
    test_gesture();
    test_shake();
    printf("%d passed, %d failed\n", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
