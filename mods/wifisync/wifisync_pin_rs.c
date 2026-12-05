/* WiFiSync: the pin unit over the resolver. See wifisync_pin_rs.h. */
#include "wifisync_pin_rs.h"

static uint32_t rs_pin_func(void *ctx, const char *name, uint32_t *addr, uint32_t *size) {
    const rs_image *img = (const rs_image *)ctx;
    rs_sym s;
    uint32_t rc, a;
    if (!img) return RS_E_ARG;
    if (img->type != RS_ET_DYN) return RS_E_TYPE;
    rc = rs_func(img, name, 0, 2u, &s);
    if (rc) return rc;
    a = img->bias + s.value;
    if (a < img->bias) return RS_E_BOUNDS;
    *addr = a;
    *size = s.size;
    return RS_OK;
}

static const uint8_t *rs_pin_bytes(void *ctx, uint32_t addr, uint32_t n) {
    const rs_image *img = (const rs_image *)ctx;
    uint32_t i;
    if (!img || !n) return 0;
    for (i = 0; i < img->nregions && i < RS_MAX_REGIONS; i++) {
        const rs_region *r = &img->region[i];
        if (addr >= r->addr && n <= r->len && addr - r->addr <= r->len - n && (r->flags & RS_R))
            return r->mem + (addr - r->addr);
    }
    return 0;
}

void ws_pin_rs_lookup(const rs_image *img, ws_pin_lookup *out) {
    if (!out) return;
    out->ctx = (void *)img;
    out->func = rs_pin_func;
    out->bytes = rs_pin_bytes;
}

uint32_t ws_pin_rs_read(const rs_image *img, uint32_t open_rc, ws_pin_camera *out,
                        ws_pin_log_fn log, void *ctx) {
    ws_pin_lookup lk;
    uint32_t rc;
    if (!out) return WS_PIN_E_ARG;
    ws_pin_camera_init(out);
    if (!img) return WS_PIN_E_NOT_READ;
    if (open_rc != RS_OK) {
        out->lookup_why = open_rc;
        out->v.why = WS_PIN_E_LOOKUP;
        return WS_PIN_E_LOOKUP;
    }
    ws_pin_rs_lookup(img, &lk);
    rc = ws_pin_find(&lk, &out->fn, &out->lookup_why);
    if (rc) {
        out->v.why = rc;
        return rc;
    }
    if (log) log(ctx, "pin_read_start", 0);
    return ws_pin_read((ws_pin_read_fn)(uintptr_t)out->fn, out);
}
