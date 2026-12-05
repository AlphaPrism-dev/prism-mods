/* WiFiSync: the Wi-Fi power pin (WL_REG_ON) read from the running camera.
 * See wifisync_pin.h for the contract and the evidence behind it. */
#include "wifisync_pin.h"

uint32_t ws_pin_fnv1a(const uint8_t *p, uint32_t n) {
    uint32_t h = 0x811c9dc5u, i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void value_set(ws_pin_value *v, uint32_t group, uint32_t bit, uint32_t why) {
    v->group = why ? 0u : group;
    v->bit = why ? 0u : bit;
    v->why = why;
}

/* The checks shared by the camera's pin and the card's. */
static uint32_t pin_check(uint32_t group, uint32_t bit) {
    if (group > 0xFFu || bit > 0xFFu) return WS_PIN_E_WIDE;
    if (group == 0xFFu || bit == 0xFFu) return WS_PIN_E_UNSET;
    if (bit > 31u) return WS_PIN_E_BIT_RANGE;
    if (group == 0u && bit == 0u) return WS_PIN_E_ZERO;
    return WS_PIN_OK;
}

uint32_t ws_pin_derive(uint32_t raw_group, uint32_t raw_bit, ws_pin_value *out) {
    uint32_t why;
    if (!out) return WS_PIN_E_ARG;
    if (raw_group == WS_PIN_NO_ANSWER || raw_bit == WS_PIN_NO_ANSWER) why = WS_PIN_E_NO_ANSWER;
    else why = pin_check(raw_group, raw_bit);
    value_set(out, raw_group, raw_bit, why);
    return why;
}

/* One function of libbackup.so: by name (else e_lookup, with the lookup's reason), of
 * `size` bytes (else e_size), Thumb and hashing as `fnv` (else e_code). */
static uint32_t find_one(const ws_pin_lookup *lk, const char *name, uint32_t size, uint32_t fnv,
                         uint32_t e_lookup, uint32_t e_size, uint32_t e_code,
                         uint32_t *addr, uint32_t *lookup_why) {
    uint32_t got_size = 0, a = 0, rc;
    const uint8_t *p;
    *addr = 0;
    rc = lk->func(lk->ctx, name, &a, &got_size);
    if (rc) {
        *lookup_why = rc;
        return e_lookup;
    }
    if (got_size != size) return e_size;
    p = (a & 1u) ? lk->bytes(lk->ctx, a & ~1u, size) : 0;
    if (!p || ws_pin_fnv1a(p, size) != fnv) return e_code;
    *addr = a;
    return WS_PIN_OK;
}

uint32_t ws_pin_find(const ws_pin_lookup *lk, uint32_t *fn, uint32_t *lookup_why) {
    uint32_t rc, fn_addr, helper;
    if (!fn || !lookup_why) return WS_PIN_E_ARG;
    *fn = 0;
    *lookup_why = 0;
    if (!lk || !lk->func || !lk->bytes) return WS_PIN_E_ARG;
    rc = find_one(lk, WS_PIN_FN_NAME, WS_PIN_FN_SIZE, WS_PIN_FN_FNV,
                  WS_PIN_E_LOOKUP, WS_PIN_E_FN_SIZE, WS_PIN_E_FN_CODE, &fn_addr, lookup_why);
    if (rc) return rc;
    rc = find_one(lk, WS_PIN_HELPER_NAME, WS_PIN_HELPER_SIZE, WS_PIN_HELPER_FNV,
                  WS_PIN_E_HELPER, WS_PIN_E_HELPER, WS_PIN_E_HELPER, &helper, lookup_why);
    if (rc) return rc;
    *fn = fn_addr;
    return WS_PIN_OK;
}

void ws_pin_camera_init(ws_pin_camera *c) {
    if (!c) return;
    c->fn = 0;
    c->lookup_why = 0;
    c->reads = 0;
    c->raw_group = 0;
    c->raw_bit = 0;
    value_set(&c->v, 0, 0, WS_PIN_E_NOT_READ);
}

uint32_t ws_pin_read(ws_pin_read_fn fn, ws_pin_camera *out) {
    if (!out) return WS_PIN_E_ARG;
    out->reads = 0;
    out->raw_group = 0;
    out->raw_bit = 0;
    if (!fn) {
        value_set(&out->v, 0, 0, WS_PIN_E_ARG);
        return WS_PIN_E_ARG;
    }
    out->raw_group = fn(WS_PIN_ID_GROUP);
    out->raw_bit = fn(WS_PIN_ID_BIT);
    out->reads = 2;
    return ws_pin_derive(out->raw_group, out->raw_bit, &out->v);
}

/* ------------------------------------------------------------ wl_reg_on= */

/* A decimal number of 1 to 3 digits at v[*i], no sign, no leading '+'. */
static int dec3(const char *v, uint32_t n, uint32_t *i, uint32_t *x) {
    uint32_t k = 0, acc = 0;
    while (*i < n && v[*i] >= '0' && v[*i] <= '9') {
        if (++k > 3u) return 0;
        acc = acc * 10u + (uint32_t)(v[*i] - '0');
        (*i)++;
    }
    *x = acc;
    return k > 0;
}

uint32_t ws_pin_cfg_value(const char *v, uint32_t n, ws_pin_value *out) {
    uint32_t i = 0, group = 0, bit = 0;
    int ok;
    if (!out) return WS_PIN_E_ARG;
    ok = v && dec3(v, n, &i, &group) && i < n && v[i] == ',';
    if (ok) {
        i++;                                   /* past the comma */
        ok = dec3(v, n, &i, &bit) && i == n && pin_check(group, bit) == WS_PIN_OK;
    }
    value_set(out, group, bit, ok ? WS_PIN_OK : WS_PIN_E_CFG_FORM);
    return out->why;
}

#define WS_PIN_CFG_MAX_LINES 256u

/* 1 when line[0..kn) is exactly "wl_reg_on". */
static int key_is_pin(const char *k, uint32_t kn) {
    static const char key[] = "wl_reg_on";
    uint32_t i;
    if (kn != sizeof(key) - 1u) return 0;
    for (i = 0; i < kn; i++)
        if (k[i] != key[i]) return 0;
    return 1;
}

uint32_t ws_pin_cfg_scan(const char *text, uint32_t len, ws_pin_value *out) {
    uint32_t p = 0, lines = 0, found = 0;
    if (!out) return WS_PIN_E_ARG;
    value_set(out, 0, 0, WS_PIN_E_CFG_ABSENT);
    if (!text) return WS_PIN_E_CFG_ABSENT;
    while (p < len && text[p] && lines++ < WS_PIN_CFG_MAX_LINES) {
        uint32_t line = p, end, s, eq, vn;
        while (p < len && text[p] && text[p] != '\n') p++;
        end = p;
        if (p < len && text[p] == '\n') p++;
        s = line;
        while (s < end && (text[s] == ' ' || text[s] == '\t')) s++;
        if (s >= end || text[s] == '#') continue;
        eq = s;
        while (eq < end && text[eq] != '=') eq++;
        if (eq >= end || !key_is_pin(text + s, eq - s)) continue;
        if (found++) {
            value_set(out, 0, 0, WS_PIN_E_CFG_TWICE);
            return WS_PIN_E_CFG_TWICE;
        }
        vn = end - (eq + 1u);
        while (vn && (text[eq + vn] == '\r' || text[eq + vn] == ' ')) vn--;
        (void)ws_pin_cfg_value(text + eq + 1u, vn, out);
    }
    return out->why;
}

/* ------------------------------------------------------------ the decision */

static int same(const ws_pin_value *a, const ws_pin_value *b) {
    return a->group == b->group && a->bit == b->bit;
}

/* v when it holds a pin, else 0. */
static const ws_pin_value *usable(const ws_pin_value *v) {
    return (v && v->why == WS_PIN_OK) ? v : 0;
}

uint32_t ws_pin_decide(uint32_t mode, const ws_pin_camera *cam, const ws_pin_value *cfg,
                       const ws_pin_value *profile, ws_pin_decision *out) {
    const ws_pin_value *cam_pin = cam ? usable(&cam->v) : 0;
    const ws_pin_value *cfg_pin = usable(cfg);
    const ws_pin_value *prof_pin = usable(profile);
    const ws_pin_value *pick = 0;            /* the pin in use */
    uint32_t source = WS_PIN_SRC_NONE, why;
    if (!out) return WS_PIN_E_ARG;
    out->mode = mode;
    out->group = 0;
    out->bit = 0;
    out->source = WS_PIN_SRC_NONE;
    if (!cam_pin) out->shadow = WS_PIN_SHADOW_NO_CAMERA;
    else if (!prof_pin) out->shadow = WS_PIN_SHADOW_NO_PROFILE;
    else if (same(cam_pin, prof_pin)) out->shadow = WS_PIN_SHADOW_SAME;
    else out->shadow = WS_PIN_SHADOW_DIFFERS;

    if (mode == WS_PIN_MODE_SHADOW) {
        pick = prof_pin;
        source = WS_PIN_SRC_PROFILE;
    } else if (mode == WS_PIN_MODE_CAMERA && cam_pin) {
        pick = cam_pin;
        source = WS_PIN_SRC_CAMERA;
    } else if (mode == WS_PIN_MODE_CAMERA) {
        pick = cfg_pin;
        source = WS_PIN_SRC_CFG;
    }

    if (mode != WS_PIN_MODE_SHADOW && mode != WS_PIN_MODE_CAMERA) why = WS_PIN_E_ARG;
    else if (cfg && cfg->why != WS_PIN_OK && cfg->why != WS_PIN_E_CFG_ABSENT) why = cfg->why;   /* written wrongly */
    else if (!pick) why = WS_PIN_E_NONE;
    else if (cam_pin && !same(cam_pin, pick)) why = WS_PIN_E_PROFILE_DIFFERS;   /* SHADOW: the camera disagrees */
    else if (cfg_pin && !same(cfg_pin, pick)) why = WS_PIN_E_CFG_DIFFERS;
    else if (prof_pin && !same(prof_pin, pick)) why = WS_PIN_E_PROFILE_DIFFERS;
    else why = WS_PIN_OK;

    out->why = why;
    if (why == WS_PIN_OK) {
        out->group = pick->group;
        out->bit = pick->bit;
        out->source = source;
    }
    return why;
}

void ws_pin_log(const ws_pin_camera *cam, const ws_pin_value *cfg, const ws_pin_value *profile,
                const ws_pin_decision *d, ws_pin_log_fn log, void *ctx) {
    if (!log) return;
    if (cam) {
        log(ctx, "pin_camera", cam->v.why);
        if (cam->reads) {
            log(ctx, "pin_raw_group", cam->raw_group);
            log(ctx, "pin_raw_bit", cam->raw_bit);
        }
        if (cam->v.why == WS_PIN_E_LOOKUP || cam->v.why == WS_PIN_E_HELPER) log(ctx, "pin_lookup", cam->lookup_why);
    }
    if (cfg) {
        log(ctx, "pin_cfg", cfg->why);
        if (cfg->why == WS_PIN_OK) {
            log(ctx, "pin_cfg_group", cfg->group);
            log(ctx, "pin_cfg_bit", cfg->bit);
        }
    }
    if (profile && profile->why == WS_PIN_OK) {
        log(ctx, "pin_profile_group", profile->group);
        log(ctx, "pin_profile_bit", profile->bit);
    }
    if (d) {
        log(ctx, "pin_shadow", d->shadow);
        if (d->why == WS_PIN_OK) {
            log(ctx, "pin_group", d->group);
            log(ctx, "pin_bit", d->bit);
            log(ctx, "pin_source", d->source);
        } else {
            log(ctx, "pin_refused", d->why);
        }
    }
}

static const char ws_pin_names[WS_PIN_E_COUNT][16] = {
    "ok", "arg", "lookup", "fn_size", "fn_code", "helper", "no_answer", "unset", "wide",
    "bit_range", "zero", "cfg_absent", "cfg_form", "cfg_twice", "cfg_differs", "profile_differs",
    "none", "not_read",
};

const char *ws_pin_reason_name(uint32_t why) {
    return why < WS_PIN_E_COUNT ? ws_pin_names[why] : "?";
}
