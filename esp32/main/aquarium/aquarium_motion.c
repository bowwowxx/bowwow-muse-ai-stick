/*
 * Pure logic for the aquarium skill: RSSI proximity and the pour gesture.
 */
#include "aquarium_motion.h"

#include <math.h>
#include <string.h>

/* ---- Proximity ------------------------------------------------------- */

void aq_prox_init(aq_prox_t *p, const aq_prox_cfg_t *cfg)
{
    memset(p, 0, sizeof(*p));
    p->cfg = *cfg;
}

void aq_prox_reset(aq_prox_t *p)
{
    aq_prox_cfg_t cfg = p->cfg;
    aq_prox_init(p, &cfg);
}

aq_prox_event_t aq_prox_update(aq_prox_t *p, int rssi, uint32_t now_ms)
{
    p->ema = p->has ? p->ema + p->cfg.alpha * ((float)rssi - p->ema) : (float)rssi;
    p->has = true;
    bool crossing = p->near ? p->ema <= (float)p->cfg.exit_dbm : p->ema >= (float)p->cfg.enter_dbm;
    if (!crossing) {
        p->timing = false;
        return AQ_PROX_NONE;
    }
    if (!p->timing) {
        p->timing = true;
        p->since = now_ms;
    }
    if (now_ms - p->since < (p->near ? p->cfg.exit_ms : p->cfg.enter_ms)) return AQ_PROX_NONE;
    p->timing = false;
    p->near = !p->near;
    return p->near ? AQ_PROX_NEAR : AQ_PROX_FAR;
}

/* ---- Pour gesture ---------------------------------------------------- */

static const float RAD2DEG = 57.29578f;

static float dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void normalize3(float v[3])
{
    float n = sqrtf(dot3(v, v));
    if (n > 1e-6f) {
        v[0] /= n;
        v[1] /= n;
        v[2] /= n;
    }
}

void aq_gesture_defaults(aq_gesture_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->upright[1] = -1.0f;   /* replaced by the board's or the user's calibration */
    cfg->exit_axis[1] = 1.0f;
    cfg->upright_max_deg = 25.0f;
    cfg->upright_ms = 300;
    cfg->tilt_min_deg = 60.0f;
    cfg->exit_dot_min = 0.2f;
    cfg->hysteresis_deg = 10.0f;
    cfg->pour_ms = 250;
    cfg->mag_min_g = 0.75f;
    cfg->mag_max_g = 1.25f;
    cfg->cooldown_ms = 5000;
    cfg->filter_k = 0.2f;
}

void aq_gesture_init(aq_gesture_t *g, const aq_gesture_cfg_t *cfg)
{
    memset(g, 0, sizeof(*g));
    g->cfg = *cfg;
    normalize3(g->cfg.upright);
    normalize3(g->cfg.exit_axis);
}

void aq_gesture_set_active(aq_gesture_t *g, bool active)
{
    if (active == (g->state != AQG_IDLE)) return;
    g->state = active ? AQG_WAIT_UPRIGHT : AQG_IDLE;
    g->has_g = false;
    g->timing = false;
}

aq_gesture_event_t aq_gesture_update(aq_gesture_t *g, float ax, float ay, float az, uint32_t now_ms)
{
    if (g->state == AQG_IDLE) return AQG_EV_NONE;
    float a[3] = { ax, ay, az };
    float mag = sqrtf(dot3(a, a));
    if (mag < g->cfg.mag_min_g || mag > g->cfg.mag_max_g) {
        g->timing = false;   /* a jolt or a swing: nothing counts, and the filter keeps gravity */
        return AQG_EV_NONE;
    }
    if (!g->has_g) {
        memcpy(g->g, a, sizeof(a));
        g->has_g = true;
    } else {
        for (int i = 0; i < 3; i++) g->g[i] += g->cfg.filter_k * (a[i] - g->g[i]);
    }
    float down[3] = { g->g[0], g->g[1], g->g[2] };
    normalize3(down);
    float c = dot3(down, g->cfg.upright);
    c = c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
    float tilt = acosf(c) * RAD2DEG;
    float exit_dot = dot3(g->cfg.exit_axis, down);
    g->last_tilt_deg = tilt;
    g->last_exit_dot = exit_dot;

    bool candidate;
    uint32_t hold;
    if (g->state == AQG_ARMED) {
        float h = g->timing ? g->cfg.hysteresis_deg : 0.0f;
        candidate = tilt >= g->cfg.tilt_min_deg - h && exit_dot >= g->cfg.exit_dot_min - (g->timing ? 0.1f : 0.0f);
        hold = g->cfg.pour_ms;
    } else {
        float h = g->timing ? g->cfg.hysteresis_deg : 0.0f;
        candidate = tilt <= g->cfg.upright_max_deg + h;
        hold = g->cfg.upright_ms;
    }
    if (!candidate) {
        g->timing = false;
        return AQG_EV_NONE;
    }
    if (!g->timing) {
        g->timing = true;
        g->since = now_ms;
    }
    if (now_ms - g->since < hold) return AQG_EV_NONE;
    if (g->state == AQG_LOCKED && now_ms - g->fed_at < g->cfg.cooldown_ms) return AQG_EV_NONE;
    g->timing = false;
    if (g->state == AQG_ARMED) {
        g->state = AQG_LOCKED;
        g->fed_at = now_ms;
        return AQG_EV_FEED;
    }
    g->state = AQG_ARMED;
    return AQG_EV_ARMED;
}

const char *aq_gesture_state_name(aq_gesture_state_t s)
{
    switch (s) {
    case AQG_IDLE: return "idle";
    case AQG_WAIT_UPRIGHT: return "wait_upright";
    case AQG_ARMED: return "armed";
    case AQG_LOCKED: return "locked";
    }
    return "?";
}

/* ---- Shake ------------------------------------------------------------- */

void aq_shake_defaults(aq_shake_cfg_t *cfg)
{
    *cfg = (aq_shake_cfg_t){
        .peak_g = 1.8f,
        .quiet_g = 1.3f,
        .peaks = 3,
        .window_ms = 1000,
        .min_gap_ms = 100,
        .cooldown_ms = 5000,
        .rearm_quiet_ms = 600,
    };
}

void aq_shake_init(aq_shake_t *s, const aq_shake_cfg_t *cfg)
{
    memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
}

void aq_shake_set_active(aq_shake_t *s, bool active)
{
    aq_shake_cfg_t cfg = s->cfg;
    aq_shake_init(s, &cfg);
    s->active = active;
}

aq_gesture_event_t aq_shake_update(aq_shake_t *s, float ax, float ay, float az, uint32_t now_ms)
{
    if (!s->active) return AQG_EV_NONE;
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    s->last_mag = mag;
    if (s->in_peak) {
        if (mag <= s->cfg.quiet_g) s->in_peak = false;
    } else if (mag >= s->cfg.peak_g) {
        s->in_peak = true;
        if (!s->last_peak_at || now_ms - s->last_peak_at >= s->cfg.min_gap_ms) {
            if (s->count == 0 || now_ms - s->first_at > s->cfg.window_ms) {
                s->count = 1;
                s->first_at = now_ms;
            } else {
                s->count++;
            }
        }
        s->last_peak_at = now_ms;
    }
    if (s->locked) {
        if (now_ms - s->fed_at >= s->cfg.cooldown_ms && now_ms - s->last_peak_at >= s->cfg.rearm_quiet_ms) {
            s->locked = false;
            s->count = 0;
        }
        return AQG_EV_NONE;
    }
    if (s->count >= s->cfg.peaks) {
        s->locked = true;
        s->fed_at = now_ms;
        s->count = 0;
        return AQG_EV_FEED;
    }
    return AQG_EV_NONE;
}
