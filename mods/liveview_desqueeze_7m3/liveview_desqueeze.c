/* LiveView Desqueeze 7M3 (SMOD v2 + SMNU submenu) -- ILCE-7M3 FW 4.04 only.
 * EXPERIMENTAL: built and Unicorn-tested on the host only, NOT TESTED ON A CAMERA OR IN QEMU.
 *
 * im.elf asks the camera core's display framework (VDF) to place live view on the monitor / EVF / HDMI with one
 * 0x28-byte VDF_PRM_INPUT_SET_YUV_LAYOUT message (A3 report, verified):
 *   +0x08 sel     output bitmask: 1 = panel (LCD), 2 = EVF, 4 = Line (HDMI)
 *   +0x09 layout  1 = AUTO (VDF computes the box), 0 = MAN (use OutYuvArea)
 *   +0x0C In  (x, y, w, h) u16      source area, normalised to the pin's valid area (640x480 = whole pin,
 *                                    av-cam 0x63CB8078)
 *   +0x14 Out (x, y, w, h) u16      destination box in the logical 640x480 raster (av-cam scales it per device)
 *   +0x1C aspect                    stored as a word by av-cam (D+0xABC/0xAC0/0xAC4); read only when the device box
 *                                    is all zero (0x63727254), so a MAN box ignores it
 * libBizFw VdfCh::setYUVLayout copies prm+8..+0x27 field by field into the message (libBizFw 0x394A6..0x394F4),
 * so the prm and the message share this layout.
 *
 * Three hooks (round-3 design artifacts/opengate-v17/round3/r3-desqueeze-fix_REPORT.md + _VERIFY.md):
 *   ds_biz_hook  libBizFw +0x39464  VdfCh::setYUVLayout entry                     (reference 0x055CF464)
 *   ds_obj_hook  libObj   +0x2540FA ExecCommandSetYuvLayout send site             (reference 0x065140FA)
 *   ds_col_hook  libObj   +0x2A2DA4 OBJRENDERER live layout dispatcher (column)  (reference 0x06562DA4)
 * The column hook records the target aspect column (r3). Column 1 is the 16:9 pin (libObj 0x2A2F88 tbb at
 * 0x2A3048: aspect 2 -> column 1). 0xD (override cell, caller 0x2A2F06) is ignored. The constructor initialises
 * [obj+0x38] to 0x0C (outside the mapping) and [obj+0x38] is recomputed only when [obj+0x36] != 0, so an unknown or
 * stale column never equals 1 unless OBJRENDERER really chose the 16:9 column; the gate then fails safe (stock).
 *
 * Gate: a message is rewritten only when the option is on, layout == AUTO (Out and In are ignored: the
 * override-type AUTO cell carries a non-zero Out, libObj 0x2552C8), it names the panel and/or the EVF, and the last
 * recorded column is 1 (16:9). Every other message (MAN cells such as the panel 3:2 type 2, stills columns, Line
 * only) goes out unchanged with the caller's own pointer.
 *
 * Rewrite: a COPY with layout = MAN, sel = panel + EVF (always both: av-cam re-applies the STORED panel box in
 * 0x6372FDD4 and the stored EVF box in 0x6372FC8C on SetPanelOut, when vt+0x79C is neither 1 nor 3), In =
 * (0,0,640,480) as AUTO uses (0x6372F3F4), Out = the option's box, aspect +0x1C = 0. Any Line bit (or any other
 * non-panel/EVF bit) goes first in an unmodified copy with only those bits, so clean HDMI keeps Sony's geometry. The
 * hook returns the panel/EVF send status (OnEntry checks r0 at 0x23E0BE/0x23E166); a failed Line send is counted.
 * The caller's struct is never modified.
 *
 * Not known (see README.md): the AUTO fit for a zero destination box (done outside av-cam ARM code), the pin valid
 * area of the Mode A 16:9 pin (assumed to be the whole image), and whether every movie layout send passes the column
 * dispatcher. A new option applies at the next layout message; this mod does not force a relayout.
 * The encoder never reads this message (VDF is the display path), so recorded video is not affected [inference].
 */
#include <stdint.h>

#define DS_MAGIC 0x44535134u /* "DSQ4": state layout changed, forces re-init */
#define VDF_ENDPOINT 0x0059000Eu   /* libObj literal at +0x254298 */
#define MSG_LEN 0x28u
/* ObjAvbbcCmn::OsalSndMsg(this, endpoint, msg, len): libObj PLT stub +0x101F3C (ARM state), reference layout
 * address; Mod Loader v2 relocates it to the live libObj base. */
#define OSAL_SND_MSG_REF 0x063C1F3Cu

#define LAYOUT_AUTO   1u
#define SEL_PANEL_EVF 3u           /* panel (1) + EVF (2) */
#define COL_16_9      1u           /* libObj 0x2A2F88: aspect 2 -> target column 1 */
#define COL_OVERRIDE  0x0Du        /* libObj 0x2A2F06 passes 0xD (override-type cell), not an aspect column */
#define COL_UNKNOWN   0xFFu
#define LOG_MAX       16u          /* stock messages logged after each ON (first-try diagnostics) */

enum { OPT_OFF = 0, OPT_OG_1185 = 1, OPT_ANA_133 = 2, OPT_ANA_150 = 3, N_OPTS = 4 };

struct ds_state {                  /* pack with --bss 48 (0x28 used) */
    uint32_t magic;                /* +0x00 */
    uint8_t  cfg[4];               /* +0x04 SMNU (__smod_bss + 4): [0] = desqueeze option */
    uint32_t active;               /* +0x08 */
    uint32_t n_seen;               /* +0x0C */
    uint32_t n_rewritten;          /* +0x10 */
    uint32_t n_split;              /* +0x14 */
    uint32_t n_skip;               /* +0x18 Off / not AUTO / no panel-EVF bit / column not 16:9 */
    uint32_t n_rest_err;           /* +0x1C unmodified Line-part send returned != 0 */
    uint32_t n_col;                /* +0x20 ds_col_c hits */
    uint8_t  last_col;             /* +0x24 last target column at libObj 0x2A2DA4 (0xD ignored) */
    uint8_t  n_logged;             /* +0x25 */
    uint8_t  pad[2];
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((volatile struct ds_state *)__smod_bss)

/* Assembly side (liveview_desqueeze_trampoline.S): replay of setYUVLayout's displaced prologue. */
extern int ds_biz_orig(void *self, const uint8_t *prm);

typedef int (*osal_snd_t)(void *self, uint32_t endpoint, const uint8_t *msg, uint32_t len);

/* Out boxes in the logical 640x480 raster: x, y, w, h. Row 0 = option 1. x = 0 and w = 640 everywhere, so the
 * av-cam x-parity (0x6372F4F0) and w%4 (0x6372F508) helpers change nothing; y is centred, (480 - h) / 2. */
static const uint16_t BOX[N_OPTS - 1][4] = {
    {0u, 27u, 640u, 426u},  /* 1.185x open gate: whole 16:9 pin into a 3:2 window (1.502) */
    {0u, 105u, 640u, 270u}, /* 1.33x anamorphic on 16:9: 2.370 */
    {0u, 120u, 640u, 240u}, /* 1.5x anamorphic on 16:9: 2.667 */
};

static void put16(uint8_t *m, uint32_t off, uint16_t v) { m[off] = (uint8_t)v; m[off + 1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *m, uint32_t off) { return (uint16_t)(m[off] | (m[off + 1] << 8)); }

static void copy_msg(volatile uint8_t *dst, const volatile uint8_t *src) {
    for (uint32_t i = 0; i < MSG_LEN; i++) dst[i] = src[i];
}

static void rewrite(uint8_t *m, uint8_t opt) {
    const uint16_t *b = BOX[opt - 1u];
    m[9] = 0u;                                                       /* MAN */
    put16(m, 0x0C, 0u); put16(m, 0x0E, 0u); put16(m, 0x10, 640u); put16(m, 0x12, 480u);   /* In = whole pin */
    for (uint32_t i = 0; i < 4u; i++) put16(m, 0x14u + 2u * i, b[i]);
    m[0x1C] = 0u;            /* aspect: stock MAN cells use 0; av-cam reads it only with a zero device box */
}

static int gate(const uint8_t *src) {
    if (src[9] != LAYOUT_AUTO) return 0;              /* AUTO only; Out/In ignored (override-type AUTO) */
    if ((src[8] & SEL_PANEL_EVF) == 0u) return 0;     /* needs a panel or EVF bit */
    if (ST->last_col != COL_16_9) return 0;           /* 16:9 pin only */
    return 1;
}

/* kind 0: libBizFw path (ctx = VdfCh this), kind 1: libObj path (ctx = ObjAvbbcCmn this). noinline keeps one
 * OsalSndMsg literal (one relocated word). */
__attribute__((noinline)) static int send(int kind, void *ctx, const uint8_t *m) {
    if (kind == 0) return ds_biz_orig(ctx, m);
    osal_snd_t f = (osal_snd_t)OSAL_SND_MSG_REF;
    return f(ctx, VDF_ENDPOINT, m, MSG_LEN);
}

/* ---------------------------------------------------------------- log helpers */
static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

typedef struct { char b[160]; int n; } lbuf_t;
static void lb_ch(lbuf_t *l, char c) { if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c; }
static void lb_str(lbuf_t *l, const char *s) { while (*s) lb_ch(l, *s++); }
static void lb_hex(lbuf_t *l, uint32_t v) {
    for (int i = 28; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xfu;
        lb_ch(l, (char)(d < 10 ? ('0' + d) : ('a' + d - 10)));
    }
}

static void ds_write(const lbuf_t *l) {
    long fd = sc3(5, (long)"/tmp_bt/mods/liveview_desqueeze.log", 0x441 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)l->b, l->n);
        sc3(6, fd, 0, 0);
    }
}

/* First-try diagnostics: the stock message before any rewrite (first LOG_MAX after each ON). */
static void log_stock(int kind, const uint8_t *m) {
    if (ST->n_logged >= LOG_MAX) return;
    ST->n_logged++;
    lbuf_t l;
    l.n = 0;
    lb_str(&l, kind ? "OBJ" : "BIZ");
    lb_str(&l, " col="); lb_hex(&l, ST->last_col);
    lb_str(&l, " sel/lay/asp="); lb_hex(&l, (uint32_t)m[8] << 16 | (uint32_t)m[9] << 8 | m[0x1C]);
    lb_str(&l, " in="); lb_hex(&l, (uint32_t)get16(m, 0x0C) << 16 | get16(m, 0x0E));
    lb_hex(&l, (uint32_t)get16(m, 0x10) << 16 | get16(m, 0x12));
    lb_str(&l, " out="); lb_hex(&l, (uint32_t)get16(m, 0x14) << 16 | get16(m, 0x16));
    lb_hex(&l, (uint32_t)get16(m, 0x18) << 16 | get16(m, 0x1A));
    lb_ch(&l, '\n');
    ds_write(&l);
}

static void ds_log(const char *what) {
    lbuf_t l;
    l.n = 0;
    lb_str(&l, what);
    lb_str(&l, " opt="); lb_ch(&l, (char)('0' + (ST->cfg[0] & 7u)));
    lb_str(&l, " seen="); lb_hex(&l, ST->n_seen);
    lb_str(&l, " rw="); lb_hex(&l, ST->n_rewritten);
    lb_str(&l, " split="); lb_hex(&l, ST->n_split);
    lb_str(&l, " skip="); lb_hex(&l, ST->n_skip);
    lb_str(&l, " rerr="); lb_hex(&l, ST->n_rest_err);
    lb_str(&l, " ncol="); lb_hex(&l, ST->n_col);
    lb_str(&l, " col="); lb_hex(&l, ST->last_col);
    lb_ch(&l, '\n');
    ds_write(&l);
}

/* ---------------------------------------------------------------- dispatch */
static int dispatch(int kind, void *ctx, const uint8_t *src) {
    uint8_t opt = ST->cfg[0];
    ST->n_seen++;
    if (ST->magic != DS_MAGIC || !ST->active) return send(kind, ctx, src);
    log_stock(kind, src);
    if (opt == OPT_OFF || opt >= N_OPTS || !gate(src)) {
        ST->n_skip++;
        return send(kind, ctx, src);
    }
    uint8_t rest = (uint8_t)(src[8] & ~SEL_PANEL_EVF);   /* Line (and any other bit): unmodified */
    uint8_t a[MSG_LEN], b[MSG_LEN];
    if (rest) {
        copy_msg(b, src);
        b[8] = rest;
        if (send(kind, ctx, b) != 0) ST->n_rest_err++;
        ST->n_split++;
    }
    copy_msg(a, src);
    a[8] = SEL_PANEL_EVF;          /* always both: stores the EVF/panel box even when stock named only one */
    rewrite(a, opt);
    ST->n_rewritten++;
    return send(kind, ctx, a);     /* panel/EVF status; 0 = success for both senders (libBizFw 0x3950A cbz r0) */
}

__attribute__((visibility("default"))) int ds_biz_c(void *self, const uint8_t *prm) {
    return dispatch(0, self, prm);
}

__attribute__((visibility("default"))) int ds_obj_c(void *self, const uint8_t *msg) {
    return dispatch(1, self, msg);
}

/* Hook 3 C side: libObj 0x2A2DA4 entry, r2 = contMode ([obj+0x37]), r3 = target column ([obj+0x38] or 0xD). */
__attribute__((visibility("default"))) void ds_col_c(uint32_t cont_mode, uint32_t target) {
    (void)cont_mode;
    if (ST->magic != DS_MAGIC) return;
    ST->n_col++;
    if (target != COL_OVERRIDE) ST->last_col = (uint8_t)target;
}

/* ---------------------------------------------------------------- lifecycle */
__attribute__((visibility("default"))) void ds_on(int reason) {
    (void)reason;
    if (ST->magic != DS_MAGIC) {
        ST->n_seen = ST->n_rewritten = ST->n_split = ST->n_skip = ST->n_rest_err = ST->n_col = 0;
        ST->magic = DS_MAGIC;
    }
    /* The column hook is not installed while the mod is OFF, so a column recorded before OFF may be stale:
     * start unknown (no rewrite) until OBJRENDERER picks a column again. */
    ST->last_col = COL_UNKNOWN;
    ST->n_logged = 0;
    ST->active = 1u;
    ds_log("DSQ_ON");
}

__attribute__((visibility("default"))) void ds_off(int reason) {
    (void)reason;
    ST->active = 0u;
    ds_log("DSQ_OFF");
}

__attribute__((visibility("default"))) void ds_cfg(int reason) {
    (void)reason;
    ds_log("DSQ_CFG");
}
