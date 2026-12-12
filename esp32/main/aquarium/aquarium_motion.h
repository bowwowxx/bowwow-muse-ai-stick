/*
 * Pure logic for the aquarium skill: RSSI proximity (EMA + hysteresis) and the
 * pour gesture (filtered gravity, upright -> armed -> pour -> locked). No
 * ESP-IDF; times are monotonic milliseconds from the caller.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Proximity ------------------------------------------------------- */

typedef struct {
    int enter_dbm;      /* -45: EMA at or above this ... */
    uint32_t enter_ms;  /* ... for 800 ms: near */
    int exit_dbm;       /* -65: EMA at or below this ... */
    uint32_t exit_ms;   /* ... for 1500 ms: far */
    float alpha;        /* 0.25 */
} aq_prox_cfg_t;

typedef enum { AQ_PROX_NONE, AQ_PROX_NEAR, AQ_PROX_FAR } aq_prox_event_t;

typedef struct {
    aq_prox_cfg_t cfg;
    float ema;
    bool has;
    bool near;
    bool timing;
    uint32_t since;
} aq_prox_t;

void aq_prox_init(aq_prox_t *p, const aq_prox_cfg_t *cfg);
/* Back to far with no history (a new connection). */
void aq_prox_reset(aq_prox_t *p);
aq_prox_event_t aq_prox_update(aq_prox_t *p, int rssi, uint32_t now_ms);

/* ---- Pour gesture ---------------------------------------------------- */

typedef struct {
    float upright[3];       /* gravity's direction (down) when held upright */
    float exit_axis[3];     /* the virtual feed opening; default -upright (the top) */
    float upright_max_deg;  /* 25 */
    uint32_t upright_ms;    /* 300 */
    float tilt_min_deg;     /* 60 */
    float exit_dot_min;     /* 0.2: dot(exit, down) */
    float hysteresis_deg;   /* 10 */
    uint32_t pour_ms;       /* 250 */
    float mag_min_g;        /* 0.75 */
    float mag_max_g;        /* 1.25 */
    uint32_t cooldown_ms;   /* 5000 */
    float filter_k;         /* low-pass weight per sample, 0.2 at ~40 Hz */
} aq_gesture_cfg_t;

typedef enum {
    AQG_IDLE,           /* not near: no gesture */
    AQG_WAIT_UPRIGHT,   /* near: hold it upright first */
    AQG_ARMED,          /* upright held: a pour feeds */
    AQG_LOCKED,         /* poured: upright again and the cooldown re-arm */
} aq_gesture_state_t;

typedef enum { AQG_EV_NONE, AQG_EV_ARMED, AQG_EV_FEED } aq_gesture_event_t;

typedef struct {
    aq_gesture_cfg_t cfg;
    aq_gesture_state_t state;
    float g[3];             /* filtered gravity (g) */
    bool has_g;
    bool timing;            /* a candidate (upright or pour) is being held */
    uint32_t since;
    uint32_t fed_at;
    float last_tilt_deg;    /* for debug logs */
    float last_exit_dot;
} aq_gesture_t;

void aq_gesture_defaults(aq_gesture_cfg_t *cfg);
void aq_gesture_init(aq_gesture_t *g, const aq_gesture_cfg_t *cfg);
/* Near starts at WAIT_UPRIGHT; not near drops to IDLE and forgets everything. */
void aq_gesture_set_active(aq_gesture_t *g, bool active);
/* One accelerometer sample in g (any fixed frame, the same as cfg's). */
aq_gesture_event_t aq_gesture_update(aq_gesture_t *g, float ax, float ay, float az, uint32_t now_ms);
const char *aq_gesture_state_name(aq_gesture_state_t s);

#ifdef __cplusplus
}
#endif
