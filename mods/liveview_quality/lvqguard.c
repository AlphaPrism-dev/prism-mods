/* lvqguard: RAM-only PC Remote live-view quality setting for ILCE-6400 FW 2.00 (8.2.5.7).
 *
 *   lvqguard status    read-only: build check and the two fields (no writes)
 *   lvqguard install   stock -> LVQ+ (preflight, write, read back, roll back on any error)
 *   lvqguard remove    LVQ+ -> stock (same protocol); both words restored byte for byte
 *
 * Target: av-cam's live-view JPEG object (static, VA 0x643A6C8C = PA 0x043A6C8C in build 90d515cf).
 * JPEG open (av-cam 0x63A8293C) copies the SET_PATH payload into it; the per-frame rate controller
 * (0x63A834A8) steps the quality index (+0x1D4) with the encoded size against
 *   T = width * height * 2 / ratio(+0x2B)  and clamps it to [min(+0x246), max(+0x244)].
 * Stock: ratio 5, max 40, min 5.  LVQ+: ratio 6, max 80 (min unchanged).
 * Effect: the index may climb past 40 (finer quantisation tables) while frames stay small, and the
 * climb stops at 108/128 T (196 KB at 1024x680) instead of 235 KB, the -1 step starts at 121/128 T
 * (219 KB) instead of 263 KB: frames stay further below the encoder's 256,000-byte output extent.
 * Two aligned words change: +0x28 (byte +0x2B) and +0x244 (halfword +0x244). Nothing else.
 * A USB reconnect re-runs JPEG open, which reloads stock values: run install again to re-arm.
 * Nothing is written to a file, Backup or NAND; a reboot reloads av-cam from flash.
 * Route: /dev/mem (O_SYNC), the same as the BitrateBoost and S-Log3 Ext av-cam data mods.
 * Freestanding (raw EABI syscalls), static, no libc.
 */
#include <stdint.h>

#define AVCAM_PHYS_BASE   0x035C6000u
#define ORIL_MAGIC_0      0xEA00000Au
#define ORIL_MAGIC_1      0x4C49524Fu
#define ORIL_VERSION      0x00000004u
#define ORIL_DATA_VA_EXP  0x644D3380u
#define ORIL_DATA_SZ_EXP  0x000CEE64u

#define OBJ_PA            0x043A6C8Cu
#define OBJ_VTBL_EXP      0x64500638u   /* +0x00 */
#define W28_PA            (OBJ_PA + 0x28u)   /* bytes +0x28..+0x2B: ?, fps, ?, ratio */
#define W2C_PA            (OBJ_PA + 0x2Cu)   /* width u16, explicit height u16 */
#define W30_PA            (OBJ_PA + 0x30u)   /* size limit KiB (clamped 2..256) */
#define W244_PA           (OBJ_PA + 0x244u)  /* max index u16, min index u16 */
#define RATIO_STOCK 5u
#define RATIO_LVQ   6u
#define MAXQ_STOCK  40u
#define MAXQ_LVQ    80u
#define MINQ_STOCK  5u

#if defined(TARGET_ILCE7C_203) || defined(TARGET_ILCE7M3_404)
#include "lvq_targets.h"
#endif

static long sc(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f, r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_munmap 91
#define SYS_mmap2 192
#define SYS_nanosleep 162

static char obuf[1024];
static unsigned olen;
static void flush(void) { if (olen) sc(SYS_write, 1, (long)obuf, olen, 0, 0, 0); olen = 0; }
static void puts_(const char *s) { while (*s) { if (olen == sizeof(obuf)) flush(); obuf[olen++] = *s++; } }
static void hex(uint32_t v) {
    char b[11] = "0x"; for (int i = 0; i < 8; i++) { uint32_t d = (v >> (28 - 4 * i)) & 15; b[2 + i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[10] = 0; puts_(b);
}
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static long memfd = -1;
static int rd(uint32_t pa, uint32_t *out) {
    long page = sc(SYS_mmap2, 0, 4096, 1, 1, memfd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    *out = *(const volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    sc(SYS_munmap, page, 4096, 0, 0, 0, 0);
    return 0;
}
static int wr(uint32_t pa, uint32_t v) {
    long page = sc(SYS_mmap2, 0, 4096, 3, 1, memfd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    volatile uint32_t *p = (volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    *p = v;
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t back = *p;
    sc(SYS_munmap, page, 4096, 0, 0, 0, 0);
    return back == v ? 0 : -1;
}
static void msleep(long ms) { long ts[2] = {ms / 1000, (ms % 1000) * 1000000L}; sc(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0); }

struct st { uint32_t vt, w28, w2c, w30, w244; };
static int snap(struct st *s) {
    return rd(OBJ_PA, &s->vt) | rd(W28_PA, &s->w28) | rd(W2C_PA, &s->w2c) | rd(W30_PA, &s->w30) | rd(W244_PA, &s->w244);
}
static int oril_ok(void) {
    uint32_t w0, w1, w2, wb8, wbc;
    if (rd(AVCAM_PHYS_BASE, &w0) | rd(AVCAM_PHYS_BASE + 4, &w1) | rd(AVCAM_PHYS_BASE + 8, &w2) |
        rd(AVCAM_PHYS_BASE + 0xB8, &wb8) | rd(AVCAM_PHYS_BASE + 0xBC, &wbc)) return 0;
    return w0 == ORIL_MAGIC_0 && w1 == ORIL_MAGIC_1 && w2 == ORIL_VERSION && wb8 == ORIL_DATA_VA_EXP && wbc == ORIL_DATA_SZ_EXP;
}
/* 0 stock, 1 LVQ+, -1 unknown (refuse) */
static int classify(const struct st *s) {
    uint32_t ratio = s->w28 >> 24, maxq = s->w244 & 0xffffu, minq = s->w244 >> 16;
    if (s->vt != OBJ_VTBL_EXP || (s->w2c & 0xffffu) != 0x400u || (s->w2c >> 16) != 0 || s->w30 != 0x100u || minq != MINQ_STOCK)
        return -1;
    if (ratio == RATIO_STOCK && maxq == MAXQ_STOCK) return 0;
    if (ratio == RATIO_LVQ && maxq == MAXQ_LVQ) return 1;
    return -1;
}
static void show(const char *tag, const struct st *s) {
    puts_(tag); puts_(" vt="); hex(s->vt); puts_(" w28="); hex(s->w28); puts_(" w2c="); hex(s->w2c);
    puts_(" w30="); hex(s->w30); puts_(" w244="); hex(s->w244); puts_("\n");
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "status";
    int rc = 0;
    memfd = sc(SYS_open, (long)"/dev/mem", 02 | 04010000, 0, 0, 0, 0);
    if (memfd < 0) { puts_("err=open_devmem\n"); flush(); return 2; }
    if (!oril_ok()) { puts_("err=oril_hdr (not build 8.2.5.7): nothing written\n"); flush(); return 3; }
    struct st s;
    if (snap(&s)) { puts_("err=read\n"); flush(); return 4; }
    show("before", &s);
    int k = classify(&s);
    puts_(k == 0 ? "state=stock\n" : k == 1 ? "state=lvq+\n" : "state=unknown\n");
    if (streq(cmd, "status")) goto out;
    int want = streq(cmd, "install") ? 1 : streq(cmd, "remove") ? 0 : -1;
    if (want < 0) { puts_("usage: lvqguard status|install|remove\n"); rc = 1; goto out; }
    if (k < 0) { puts_("err=preflight (unexpected object state, e.g. live view not open or another mode): nothing written\n"); rc = 5; goto out; }
    if (k == want) { puts_("st=already\n"); goto out; }
    uint32_t n28 = (s.w28 & 0x00ffffffu) | ((want ? RATIO_LVQ : RATIO_STOCK) << 24);
    uint32_t n244 = (s.w244 & 0xffff0000u) | (want ? MAXQ_LVQ : MAXQ_STOCK);
    int e = wr(W244_PA, n244);
    if (!e) e = wr(W28_PA, n28);
    if (e) {   /* roll back both words to what they were */
        int r1 = wr(W244_PA, s.w244), r2 = wr(W28_PA, s.w28);
        puts_(r1 || r2 ? "st=write_err rb=fail\n" : "st=write_err rb=ok\n");
        rc = 6; goto out;
    }
    msleep(1500);   /* the words are set only at JPEG open: they must still hold after frames ran */
    struct st a;
    snap(&a);
    show("after ", &a);
    if (classify(&a) != want) { puts_("st=did_not_hold (reopen or cache writeback?)\n"); rc = 7; goto out; }
    puts_(want ? "st=ok lvq+ armed\n" : "st=ok stock restored\n");
out:
    flush();
    sc(SYS_close, memfd, 0, 0, 0, 0, 0);
    return rc;
}
