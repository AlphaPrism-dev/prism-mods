/* Host checks for the Wi-Fi power pin unit (wifisync_pin.c): Sony's derivation and
 * every reason code, the two reads and nothing else, the lookup checks, wl_reg_on=,
 * the SHADOW and CAMERA decisions, the log lines.
 *
 * No firmware here: the two functions' bytes are synthetic, so their hashes are set
 * for this build (the real ones are checked against the firmware files by
 * test_wifisync_pin_unicorn.py).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -Imods/wifisync -o pin_host mods/wifisync/test_pin_host.c && ./pin_host
 */
#define WS_PIN_FN_FNV     0x782e9485u   /* FNV-1a of syn_fn below */
#define WS_PIN_HELPER_FNV 0x6461bccdu   /* FNV-1a of syn_helper below */
#include "wifisync_pin.c"

#include <stdio.h>
#include <string.h>

static int g_checks, g_fail;

static void chk(const char *name, int ok) {
    g_checks++;
    if (!ok) {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

/* ------------------------------------------------------------ a fake Backup_read_4Byte */
static uint32_t g_ids[16];
static uint32_t g_nids;
static uint32_t g_any_other_id;      /* any ID but the two, over the whole run */
static uint32_t g_val_group = 9, g_val_bit = 18;

static uint32_t fake_read(uint32_t id) {
    if (g_nids < 16) g_ids[g_nids] = id;
    g_nids++;
    if (id == WS_PIN_ID_GROUP) return g_val_group;
    if (id == WS_PIN_ID_BIT) return g_val_bit;
    g_any_other_id++;
    return WS_PIN_NO_ANSWER;
}

static void fake_reset(uint32_t group, uint32_t bit) {
    g_nids = 0;
    g_val_group = group;
    g_val_bit = bit;
}

/* ------------------------------------------------------------ a fake lookup */
static uint8_t syn_fn[WS_PIN_FN_SIZE], syn_helper[WS_PIN_HELPER_SIZE];

typedef struct {
    uint32_t fn_rc, fn_addr, fn_size;
    uint32_t h_rc, h_addr, h_size;
    int null_bytes;
    uint32_t func_calls;
    char asked[2][24];
} fake_lk;

static uint32_t lk_func(void *ctx, const char *name, uint32_t *addr, uint32_t *size) {
    fake_lk *f = (fake_lk *)ctx;
    if (f->func_calls < 2) snprintf(f->asked[f->func_calls], sizeof(f->asked[0]), "%s", name);
    f->func_calls++;
    if (!strcmp(name, "Backup_read_4Byte")) {
        if (f->fn_rc) return f->fn_rc;
        *addr = f->fn_addr;
        *size = f->fn_size;
        return 0;
    }
    if (!strcmp(name, "backup_sync_msg")) {
        if (f->h_rc) return f->h_rc;
        *addr = f->h_addr;
        *size = f->h_size;
        return 0;
    }
    return 27;
}

static const uint8_t *lk_bytes(void *ctx, uint32_t addr, uint32_t n) {
    fake_lk *f = (fake_lk *)ctx;
    if (f->null_bytes) return 0;
    if (addr == 0x40001234u && n == WS_PIN_FN_SIZE) return syn_fn;
    if (addr == 0x40000f64u && n == WS_PIN_HELPER_SIZE) return syn_helper;
    return 0;
}

static void lk_good(fake_lk *f) {
    memset(f, 0, sizeof(*f));
    f->fn_addr = 0x40001235u;
    f->fn_size = WS_PIN_FN_SIZE;
    f->h_addr = 0x40000f65u;
    f->h_size = WS_PIN_HELPER_SIZE;
}

static uint32_t find_with(fake_lk *f, uint32_t *fn, uint32_t *lw) {
    ws_pin_lookup lk;
    lk.ctx = f;
    lk.func = lk_func;
    lk.bytes = lk_bytes;
    return ws_pin_find(&lk, fn, lw);
}

/* ------------------------------------------------------------ a log sink */
static char g_log[2048];

static void log_sink(void *ctx, const char *name, uint32_t value) {
    size_t n = strlen(g_log);
    (void)ctx;
    snprintf(g_log + n, sizeof(g_log) - n, "%s %u\n", name, value);
}

/* ------------------------------------------------------------ checks */
static void check_derive(void) {
    struct { uint32_t g, b, why, og, ob; const char *name; } v[] = {
        { 9, 18, WS_PIN_OK, 9, 18, "derive_6400" },
        { 3, 26, WS_PIN_OK, 3, 26, "derive_other_pin" },
        { 0, 18, WS_PIN_OK, 0, 18, "derive_group_0" },
        { 9, 0, WS_PIN_OK, 9, 0, "derive_bit_0" },
        { 254, 31, WS_PIN_OK, 254, 31, "derive_edges" },
        { 0xFFFFFFFFu, 18, WS_PIN_E_NO_ANSWER, 0, 0, "derive_no_answer_group" },
        { 9, 0xFFFFFFFFu, WS_PIN_E_NO_ANSWER, 0, 0, "derive_no_answer_bit" },
        { 0x109, 18, WS_PIN_E_WIDE, 0, 0, "derive_wide_group" },
        { 9, 0x112, WS_PIN_E_WIDE, 0, 0, "derive_wide_bit" },
        { 0xFFFFFF09u, 18, WS_PIN_E_WIDE, 0, 0, "derive_wide_high_bits" },
        { 0xFF, 18, WS_PIN_E_UNSET, 0, 0, "derive_unset_group" },
        { 9, 0xFF, WS_PIN_E_UNSET, 0, 0, "derive_unset_bit" },
        { 9, 32, WS_PIN_E_BIT_RANGE, 0, 0, "derive_bit_32" },
        { 9, 0xFE, WS_PIN_E_BIT_RANGE, 0, 0, "derive_bit_fe" },
        { 0, 0, WS_PIN_E_ZERO, 0, 0, "derive_zero" },
    };
    ws_pin_value out;
    uint32_t i;
    for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        uint32_t rc = ws_pin_derive(v[i].g, v[i].b, &out);
        chk(v[i].name, rc == v[i].why && out.why == v[i].why && out.group == v[i].og && out.bit == v[i].ob);
    }
    chk("derive_null", ws_pin_derive(9, 18, 0) == WS_PIN_E_ARG);
}

static void check_read(void) {
    ws_pin_camera c;
    ws_pin_camera_init(&c);
    chk("camera_init", c.v.why == WS_PIN_E_NOT_READ && c.reads == 0 && c.fn == 0);
    fake_reset(9, 18);
    chk("read_ok", ws_pin_read(fake_read, &c) == WS_PIN_OK && c.v.group == 9 && c.v.bit == 18 &&
                   c.raw_group == 9 && c.raw_bit == 18 && c.reads == 2);
    chk("read_two_ids_in_order", g_nids == 2 && g_ids[0] == 0x00F905EDu && g_ids[1] == 0x00F905EEu);
    fake_reset(0xFFFFFFFFu, 0xFFFFFFFFu);
    chk("read_no_answer", ws_pin_read(fake_read, &c) == WS_PIN_E_NO_ANSWER && c.reads == 2 &&
                          c.raw_group == 0xFFFFFFFFu && c.v.group == 0 && g_nids == 2);
    fake_reset(0xFF, 18);
    chk("read_unset", ws_pin_read(fake_read, &c) == WS_PIN_E_UNSET && c.raw_group == 0xFF && g_nids == 2);
    fake_reset(9, 18);
    chk("read_null_fn", ws_pin_read(0, &c) == WS_PIN_E_ARG && c.reads == 0 && c.v.why == WS_PIN_E_ARG &&
                        g_nids == 0);
    chk("read_null_out", ws_pin_read(fake_read, 0) == WS_PIN_E_ARG && g_nids == 0);
}

static void check_find(void) {
    fake_lk f;
    uint32_t fn, lw, rc;
    uint32_t i;
    for (i = 0; i < WS_PIN_FN_SIZE; i++) syn_fn[i] = (uint8_t)(i * 7u + 3u);
    for (i = 0; i < WS_PIN_HELPER_SIZE; i++) syn_helper[i] = (uint8_t)(i * 5u + 1u);
    chk("synthetic_hashes", ws_pin_fnv1a(syn_fn, sizeof(syn_fn)) == WS_PIN_FN_FNV &&
                            ws_pin_fnv1a(syn_helper, sizeof(syn_helper)) == WS_PIN_HELPER_FNV);
    chk("fnv_vectors", ws_pin_fnv1a((const uint8_t *)"", 0) == 0x811c9dc5u &&
                       ws_pin_fnv1a((const uint8_t *)"a", 1) == 0xe40c292cu);

    g_nids = 0;
    lk_good(&f);
    rc = find_with(&f, &fn, &lw);
    chk("find_ok", rc == WS_PIN_OK && fn == 0x40001235u && lw == 0);
    chk("find_asks_both_names", f.func_calls == 2 && !strcmp(f.asked[0], "Backup_read_4Byte") &&
                                !strcmp(f.asked[1], "backup_sync_msg"));
    chk("find_calls_nothing", g_nids == 0);

    lk_good(&f); f.fn_rc = 27;
    rc = find_with(&f, &fn, &lw);
    chk("find_lookup_refused", rc == WS_PIN_E_LOOKUP && lw == 27 && fn == 0 && f.func_calls == 1);
    lk_good(&f); f.fn_size = 52;
    chk("find_fn_size", find_with(&f, &fn, &lw) == WS_PIN_E_FN_SIZE && fn == 0);
    lk_good(&f); f.fn_addr = 0x40001234u;
    chk("find_fn_no_thumb", find_with(&f, &fn, &lw) == WS_PIN_E_FN_CODE && fn == 0);
    lk_good(&f); f.null_bytes = 1;
    chk("find_fn_unreadable", find_with(&f, &fn, &lw) == WS_PIN_E_FN_CODE && fn == 0);
    lk_good(&f); syn_fn[20] ^= 1u;
    chk("find_fn_code", find_with(&f, &fn, &lw) == WS_PIN_E_FN_CODE && fn == 0);
    syn_fn[20] ^= 1u;
    lk_good(&f); f.h_rc = 30;
    chk("find_helper_refused", find_with(&f, &fn, &lw) == WS_PIN_E_HELPER && lw == 30 && fn == 0);
    lk_good(&f); f.h_size = 200;
    chk("find_helper_size", find_with(&f, &fn, &lw) == WS_PIN_E_HELPER && lw == 0 && fn == 0);
    lk_good(&f); syn_helper[100] ^= 0x80u;
    chk("find_helper_code", find_with(&f, &fn, &lw) == WS_PIN_E_HELPER && fn == 0);
    syn_helper[100] ^= 0x80u;
    lk_good(&f); f.h_addr = 0x40000f64u;
    chk("find_helper_no_thumb", find_with(&f, &fn, &lw) == WS_PIN_E_HELPER && fn == 0);
    {
        ws_pin_lookup lk = { 0, 0, 0 };
        chk("find_no_lookup", ws_pin_find(0, &fn, &lw) == WS_PIN_E_ARG && fn == 0);
        chk("find_empty_lookup", ws_pin_find(&lk, &fn, &lw) == WS_PIN_E_ARG);
        chk("find_null_out", ws_pin_find(&lk, 0, &lw) == WS_PIN_E_ARG && ws_pin_find(&lk, &fn, 0) == WS_PIN_E_ARG);
    }
    chk("find_never_called_the_reader", g_nids == 0);
}

static void check_cfg_value(void) {
    struct { const char *s; uint32_t why, g, b; } v[] = {
        { "9,18", WS_PIN_OK, 9, 18 },
        { "009,018", WS_PIN_OK, 9, 18 },
        { "0,1", WS_PIN_OK, 0, 1 },
        { "254,31", WS_PIN_OK, 254, 31 },
        { "3,26", WS_PIN_OK, 3, 26 },
        { "", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,", WS_PIN_E_CFG_FORM, 0, 0 },
        { ",18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9, 18", WS_PIN_E_CFG_FORM, 0, 0 },
        { " 9,18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,18 ", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9;18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9/18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9 18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,18,1", WS_PIN_E_CFG_FORM, 0, 0 },
        { "-9,18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "+9,18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "0x9,18", WS_PIN_E_CFG_FORM, 0, 0 },
        { "1234,1", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,0018", WS_PIN_E_CFG_FORM, 0, 0 },
        { "255,1", WS_PIN_E_CFG_FORM, 0, 0 },
        { "256,1", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,32", WS_PIN_E_CFG_FORM, 0, 0 },
        { "9,255", WS_PIN_E_CFG_FORM, 0, 0 },
        { "0,0", WS_PIN_E_CFG_FORM, 0, 0 },
    };
    ws_pin_value out;
    uint32_t i, all = 1;
    for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        uint32_t rc = ws_pin_cfg_value(v[i].s, (uint32_t)strlen(v[i].s), &out);
        int ok = rc == v[i].why && out.why == v[i].why && out.group == v[i].g && out.bit == v[i].b;
        if (!ok) printf("  cfg_value \"%s\": rc %u group %u bit %u\n", v[i].s, rc, out.group, out.bit);
        all &= (uint32_t)ok;
    }
    chk("cfg_value_table", all);
    chk("cfg_value_null", ws_pin_cfg_value(0, 3, &out) == WS_PIN_E_CFG_FORM && ws_pin_cfg_value("9,18", 4, 0) == WS_PIN_E_ARG);
    chk("cfg_value_length_bound", ws_pin_cfg_value("9,18", 3, &out) == WS_PIN_OK && out.bit == 1);
}

static uint32_t scan(const char *text, ws_pin_value *out) {
    return ws_pin_cfg_scan(text, (uint32_t)strlen(text), out);
}

static void check_cfg_scan(void) {
    ws_pin_value out;
    static char big[8192];
    size_t n = 0;
    uint32_t i;
    chk("scan_absent", scan("ssid=Cam\npsk=12345678\n", &out) == WS_PIN_E_CFG_ABSENT && out.why == WS_PIN_E_CFG_ABSENT);
    chk("scan_empty", scan("", &out) == WS_PIN_E_CFG_ABSENT && ws_pin_cfg_scan(0, 4, &out) == WS_PIN_E_CFG_ABSENT);
    chk("scan_one", scan("ssid=Cam\nwl_reg_on=9,18\nchannel=36\n", &out) == WS_PIN_OK && out.group == 9 && out.bit == 18);
    chk("scan_crlf_and_spaces", scan("ssid=Cam\r\nwl_reg_on=3,26  \r\n", &out) == WS_PIN_OK && out.group == 3 && out.bit == 26);
    chk("scan_leading_blanks", scan(" \twl_reg_on=9,18", &out) == WS_PIN_OK && out.bit == 18);
    chk("scan_comment", scan("#wl_reg_on=3,26\n# wl_reg_on=1,1\n", &out) == WS_PIN_E_CFG_ABSENT);
    chk("scan_other_keys", scan("wl_reg_on2=3,26\nxwl_reg_on=3,26\nwl_reg_on =3,26\nwl_reg_o=1,1\n", &out) == WS_PIN_E_CFG_ABSENT);
    chk("scan_form", scan("wl_reg_on=9 18\n", &out) == WS_PIN_E_CFG_FORM);
    chk("scan_empty_value", scan("wl_reg_on=\n", &out) == WS_PIN_E_CFG_FORM);
    chk("scan_twice", scan("wl_reg_on=9,18\nssid=x\nwl_reg_on=9,18\n", &out) == WS_PIN_E_CFG_TWICE && out.group == 0);
    chk("scan_twice_one_bad", scan("wl_reg_on=x\nwl_reg_on=9,18\n", &out) == WS_PIN_E_CFG_TWICE);
    chk("scan_len_bound", ws_pin_cfg_scan("ssid=a\nwl_reg_on=9,18\n", 6, &out) == WS_PIN_E_CFG_ABSENT);
    chk("scan_nul_stops", ws_pin_cfg_scan("ssid=a\0wl_reg_on=9,18\n", 23, &out) == WS_PIN_E_CFG_ABSENT);
    chk("scan_null_out", ws_pin_cfg_scan("x", 1, 0) == WS_PIN_E_ARG);
    /* The line cap: a line past the 256th is not read. */
    for (i = 0; i < 256; i++) n += (size_t)snprintf(big + n, sizeof(big) - n, "#\n");
    snprintf(big + n, sizeof(big) - n, "wl_reg_on=9,18\n");
    chk("scan_line_cap", scan(big, &out) == WS_PIN_E_CFG_ABSENT);
    n = 0;
    for (i = 0; i < 255; i++) n += (size_t)snprintf(big + n, sizeof(big) - n, "#\n");
    snprintf(big + n, sizeof(big) - n, "wl_reg_on=9,18\n");
    chk("scan_line_255_read", scan(big, &out) == WS_PIN_OK);
}

static void cam_set(ws_pin_camera *c, uint32_t g, uint32_t b) {
    ws_pin_camera_init(c);
    c->reads = 2;
    c->raw_group = g;
    c->raw_bit = b;
    (void)ws_pin_derive(g, b, &c->v);
}

static ws_pin_value val(uint32_t g, uint32_t b, uint32_t why) {
    ws_pin_value v;
    v.group = g;
    v.bit = b;
    v.why = why;
    return v;
}

static void check_decide(void) {
    ws_pin_camera cam9, cam3, camno, camnot;
    ws_pin_value prof = val(9, 18, WS_PIN_OK), noprof = val(0, 0, WS_PIN_E_NONE);
    ws_pin_value cfg9 = val(9, 18, WS_PIN_OK), cfg3 = val(3, 26, WS_PIN_OK);
    ws_pin_value cfgabs = val(0, 0, WS_PIN_E_CFG_ABSENT), cfgbad = val(0, 0, WS_PIN_E_CFG_FORM);
    ws_pin_value cfg2 = val(0, 0, WS_PIN_E_CFG_TWICE);
    ws_pin_decision d;
    cam_set(&cam9, 9, 18);
    cam_set(&cam3, 3, 26);
    cam_set(&camno, 0xFFFFFFFFu, 0xFFFFFFFFu);
    ws_pin_camera_init(&camnot);

#define DEC(name, md_, cam, cfg, prof_, why_, g_, b_, src_, sh_)                                           \
    do {                                                                                                  \
        uint32_t rc_ = ws_pin_decide(md_, cam, cfg, prof_, &d);                                           \
        int ok_ = rc_ == (why_) && d.why == (why_) && d.group == (g_) && d.bit == (b_) &&                 \
                  d.source == (src_) && d.shadow == (sh_) && d.mode == (md_);                            \
        if (!ok_) printf("  %s: why %u group %u bit %u source %u shadow %u\n", name, d.why, d.group,     \
                         d.bit, d.source, d.shadow);                                                      \
        chk(name, ok_);                                                                                   \
    } while (0)
    /* SHADOW: the profile decides; a valid camera pin that differs refuses. */
    DEC("shadow_same", WS_PIN_MODE_SHADOW, &cam9, 0, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_SAME);
    DEC("shadow_differs", WS_PIN_MODE_SHADOW, &cam3, 0, &prof, WS_PIN_E_PROFILE_DIFFERS, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_DIFFERS);
    DEC("shadow_no_answer", WS_PIN_MODE_SHADOW, &camno, 0, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("shadow_not_read", WS_PIN_MODE_SHADOW, &camnot, 0, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("shadow_no_camera_struct", WS_PIN_MODE_SHADOW, 0, 0, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("shadow_no_profile", WS_PIN_MODE_SHADOW, &cam9, 0, &noprof, WS_PIN_E_NONE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_PROFILE);
    DEC("shadow_null_profile", WS_PIN_MODE_SHADOW, &cam9, 0, 0, WS_PIN_E_NONE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_PROFILE);
    DEC("shadow_cfg_same", WS_PIN_MODE_SHADOW, &cam9, &cfg9, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_SAME);
    DEC("shadow_cfg_absent", WS_PIN_MODE_SHADOW, &cam9, &cfgabs, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_PROFILE, WS_PIN_SHADOW_SAME);
    DEC("shadow_cfg_differs", WS_PIN_MODE_SHADOW, &camno, &cfg3, &prof, WS_PIN_E_CFG_DIFFERS, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("shadow_cfg_form", WS_PIN_MODE_SHADOW, &cam9, &cfgbad, &prof, WS_PIN_E_CFG_FORM, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_SAME);
    DEC("shadow_cfg_twice", WS_PIN_MODE_SHADOW, &cam9, &cfg2, &prof, WS_PIN_E_CFG_TWICE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_SAME);
    /* CAMERA: the camera decides; wl_reg_on= when it gives none; else refused. */
    DEC("camera_ok", WS_PIN_MODE_CAMERA, &cam9, 0, 0, WS_PIN_OK, 9, 18, WS_PIN_SRC_CAMERA, WS_PIN_SHADOW_NO_PROFILE);
    DEC("camera_other_pin", WS_PIN_MODE_CAMERA, &cam3, &cfgabs, 0, WS_PIN_OK, 3, 26, WS_PIN_SRC_CAMERA, WS_PIN_SHADOW_NO_PROFILE);
    DEC("camera_with_profile", WS_PIN_MODE_CAMERA, &cam9, 0, &prof, WS_PIN_OK, 9, 18, WS_PIN_SRC_CAMERA, WS_PIN_SHADOW_SAME);
    DEC("camera_profile_differs", WS_PIN_MODE_CAMERA, &cam3, 0, &prof, WS_PIN_E_PROFILE_DIFFERS, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_DIFFERS);
    DEC("camera_cfg_same", WS_PIN_MODE_CAMERA, &cam9, &cfg9, 0, WS_PIN_OK, 9, 18, WS_PIN_SRC_CAMERA, WS_PIN_SHADOW_NO_PROFILE);
    DEC("camera_cfg_differs", WS_PIN_MODE_CAMERA, &cam9, &cfg3, 0, WS_PIN_E_CFG_DIFFERS, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_PROFILE);
    DEC("camera_fallback_cfg", WS_PIN_MODE_CAMERA, &camno, &cfg3, 0, WS_PIN_OK, 3, 26, WS_PIN_SRC_CFG, WS_PIN_SHADOW_NO_CAMERA);
    DEC("camera_fallback_cfg_not_read", WS_PIN_MODE_CAMERA, &camnot, &cfg9, 0, WS_PIN_OK, 9, 18, WS_PIN_SRC_CFG, WS_PIN_SHADOW_NO_CAMERA);
    DEC("camera_fallback_cfg_profile_differs", WS_PIN_MODE_CAMERA, &camno, &cfg3, &prof, WS_PIN_E_PROFILE_DIFFERS, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("camera_none", WS_PIN_MODE_CAMERA, &camno, &cfgabs, 0, WS_PIN_E_NONE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("camera_none_profile_not_used", WS_PIN_MODE_CAMERA, &camno, 0, &prof, WS_PIN_E_NONE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("camera_cfg_form", WS_PIN_MODE_CAMERA, &cam9, &cfgbad, 0, WS_PIN_E_CFG_FORM, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_PROFILE);
    DEC("camera_cfg_twice", WS_PIN_MODE_CAMERA, &camno, &cfg2, 0, WS_PIN_E_CFG_TWICE, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_NO_CAMERA);
    DEC("mode_zero", 0u, &cam9, 0, &prof, WS_PIN_E_ARG, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_SAME);
    DEC("mode_three", 3u, &cam9, 0, &prof, WS_PIN_E_ARG, 0, 0, WS_PIN_SRC_NONE, WS_PIN_SHADOW_SAME);
#undef DEC
    chk("decide_null_out", ws_pin_decide(WS_PIN_MODE_SHADOW, &cam9, 0, &prof, 0) == WS_PIN_E_ARG);
}

static void check_log(void) {
    ws_pin_camera cam, camno;
    ws_pin_value prof = val(9, 18, WS_PIN_OK), cfg = val(3, 26, WS_PIN_OK), cfgabs = val(0, 0, WS_PIN_E_CFG_ABSENT);
    ws_pin_decision d;
    cam_set(&cam, 9, 18);
    (void)ws_pin_decide(WS_PIN_MODE_SHADOW, &cam, &cfgabs, &prof, &d);
    g_log[0] = 0;
    ws_pin_log(&cam, &cfgabs, &prof, &d, log_sink, 0);
    chk("log_shadow_same", !strcmp(g_log,
        "pin_camera 0\npin_raw_group 9\npin_raw_bit 18\npin_cfg 11\npin_profile_group 9\n"
        "pin_profile_bit 18\npin_shadow 0\npin_group 9\npin_bit 18\npin_source 3\n"));

    cam_set(&camno, 0xFFFFFFFFu, 18);
    (void)ws_pin_decide(WS_PIN_MODE_CAMERA, &camno, &cfg, 0, &d);
    g_log[0] = 0;
    ws_pin_log(&camno, &cfg, 0, &d, log_sink, 0);
    chk("log_camera_fallback", !strcmp(g_log,
        "pin_camera 6\npin_raw_group 4294967295\npin_raw_bit 18\npin_cfg 0\npin_cfg_group 3\n"
        "pin_cfg_bit 26\npin_shadow 2\npin_group 3\npin_bit 26\npin_source 2\n"));

    ws_pin_camera_init(&cam);
    cam.v.why = WS_PIN_E_LOOKUP;
    cam.lookup_why = 27;
    (void)ws_pin_decide(WS_PIN_MODE_CAMERA, &cam, 0, 0, &d);
    g_log[0] = 0;
    ws_pin_log(&cam, 0, 0, &d, log_sink, 0);
    chk("log_lookup_refused", !strcmp(g_log, "pin_camera 2\npin_lookup 27\npin_shadow 2\npin_refused 16\n"));
    g_log[0] = 0;
    ws_pin_log(&cam, 0, 0, &d, 0, 0);
    chk("log_no_sink", g_log[0] == 0);
}

static void check_names(void) {
    uint32_t i, distinct = 1;
    for (i = 0; i < WS_PIN_E_COUNT; i++) {
        uint32_t j;
        if (!strcmp(ws_pin_reason_name(i), "?") || !ws_pin_reason_name(i)[0]) distinct = 0;
        for (j = 0; j < i; j++)
            if (!strcmp(ws_pin_reason_name(i), ws_pin_reason_name(j))) distinct = 0;
    }
    chk("reason_names", distinct && !strcmp(ws_pin_reason_name(WS_PIN_E_COUNT), "?") &&
                        !strcmp(ws_pin_reason_name(WS_PIN_E_NO_ANSWER), "no_answer") &&
                        !strcmp(ws_pin_reason_name(WS_PIN_E_NOT_READ), "not_read"));
    chk("ids_are_sonys", WS_PIN_ID_GROUP == 0x00F905EDu && WS_PIN_ID_BIT == 0x00F905EEu);
}

int main(void) {
    check_derive();
    check_read();
    check_find();
    check_cfg_value();
    check_cfg_scan();
    check_decide();
    check_log();
    check_names();
    chk("no_other_backup_id_ever_asked", g_any_other_id == 0);
    printf("pin host checks: %d, failures: %d\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
