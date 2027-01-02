/* S-Log3 Ext (SMOD v2, plain ON/OFF) -- ILCE-6400 FW 2.00 public updater (8.2.5.7)
 *
 * RAM-only change of Sony's S-Log3 tone record (EC record 31, VA 0x63E3C9D8, 105 words: 96 x
 * 10-bit code << 6 at 96 knots of a 13-bit linear input, then 9 knot-spacing exponents). Only
 * directory slot 63 of the curve table 0x64564EC8 points to it (VA 0x64564FC4); Movie PP S-Log3
 * selects it (QEMU: work record +0x639 = 31, +0x636 = 1 with PP8), and EC rebuilds the Movie gamma
 * buffer from it every frame (upstream E0505, on a camera).
 *
 * Stock: codes rise to 803 at input 4096 (half the input range, 4.94 stops over 18 % grey) and stay
 * 803 for the last eight knots (4608 ... 8191). ON writes the published S-Log3 curve (Sony formula,
 * fitted to Sony's own knots 40..87, rms 0.27 code) above 4096, anchored at 803:
 *   knots 88..95: 816 828 839 849 858 867 874 882  (10-bit codes; stock 803 x 8)
 * Every knot at or below input 4096 is unchanged, so shadows and mid-tones are untouched.
 * It only adds highlight codes if the sensor/ISP delivers EC input above 4096; only footage can show that.
 *
 * The record lives in the av-cam image that LIRO loads from flash at every boot (not in Backup RAM,
 * not a CamShadow buffer): a power cycle restores it (upstream E0505 saw a RAM change of record 31
 * return to stock after a restart).
 *
 * ON : ORIL build header; slot 63 must point at the record; FNV-1a of words 0..87 and 96..104 must
 *      equal the retail record; words 88..95 must be all stock (then written) or all ours (no-op).
 * OFF: words 88..95 back to stock only if each is still stock or ours (this also undoes a partial
 *      application); anything else is left alone.
 * Read-back of every write; on a write error every top word is written back to stock and read back:
 * "st=write_err rb=stock" only when all eight read back stock, else "st=write_err rb=fail"
 * (error code 8; the record is left mixed and ON refuses it, OFF retries it).
 * Log: /tmp_bt/mods/slog3_ext.log
 */
#include <stdint.h>

#if defined(SL_UNIVERSAL)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define VA2PA               0x60000000u

struct sl_target_desc {
    uint32_t oril_b8;
    uint32_t oril_bc;
    uint32_t rec31_va;
    uint32_t slot63_pa;
    uint32_t rec_fnv_exp;
    uint32_t is_u16;
};
static const struct sl_target_desc sl_targets[7] = {
    {0x644D3380u, 0x000CEE64u, 0x63E3C9D8u, 0x04564FC4u, 0x0F64E280u, 0u}, /* ilce_6400_8257 */
    {0x64560700u, 0x000D7A20u, 0x63EA7A18u, 0x045F5D24u, 0x0F64E280u, 0u}, /* zv_e10 */
    {0x64588400u, 0x000CA5C4u, 0x63EBF190u, 0x04620B0Cu, 0x0F64E280u, 0u}, /* ilce_7c_203 */
    {0x64696C80u, 0x000BCC34u, 0x63E7D90Cu, 0x0472949Cu, 0xC2EE2F98u, 1u}, /* ilce_7m3_404 */
    {0x645B1A00u, 0x000C8B1Cu, 0x63EB41FCu, 0x04648EC0u, 0x0F64E280u, 0u}, /* ilce_7rm4a_113 */
    {0x644F1000u, 0x000D0798u, 0x63E536BCu, 0x04584538u, 0x0F64E280u, 0u}, /* ilce_6100 */
    {0x6458D180u, 0x000C7228u, 0x63E986FCu, 0x04622DACu, 0x0F64E280u, 0u}, /* ilce_7rm4_120 */
};
static inline const struct sl_target_desc *sl_tgt(void);
#define ORIL_DATA_VA_EXP (sl_tgt()->oril_b8)
#define ORIL_DATA_SZ_EXP (sl_tgt()->oril_bc)
#define REC31_VA         (sl_tgt()->rec31_va)
#define SLOT63_PA        (sl_tgt()->slot63_pa)
#define REC_FNV_EXP      (sl_tgt()->rec_fnv_exp)
#define SL_IS_U16        (sl_tgt()->is_u16)
#elif defined(TARGET_ZVE10)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ORIL_DATA_SZ_EXP    0x000D7A20u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63EA7A18u
#endif
#define SLOT63_PA           0x045F5D24u /* curve table + 63*4 */
#define REC_FNV_EXP         0x0F64E280u /* FNV-1a of words 0..87 and 96..104 (retail) */
#elif defined(TARGET_ILCE7C_203)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x64588400u /* ILCE-7C 2.03 av-cam.bin 0c77df57... */
#define ORIL_DATA_SZ_EXP    0x000CA5C4u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63EBF190u
#endif
#define SLOT63_PA           0x04620B0Cu /* curve table 0x64620A10 + 63*4 */
#define REC_FNV_EXP         0x0F64E280u /* FNV-1a of words 0..87 and 96..104 (retail) */
#elif defined(TARGET_ILCE7M3_404)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x64696C80u /* ILCE-7M3 4.04 av-cam.bin e1b0f84e... */
#define ORIL_DATA_SZ_EXP    0x000BCC34u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63E7D90Cu
#endif
#define SLOT63_PA           0x0472949Cu /* curve table 0x647293A0 + 63*4 */
#define REC_IS_U16          1u          /* u16[96] knots (192 B) + u16[9] exponents (18 B) */
#define REC_FNV_EXP         0xC2EE2F98u /* FNV-1a of u16[0..87] and exp u16[96..104] (retail) */
#elif defined(TARGET_ILCE7RM4_120)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x6458D180u /* ILCE-7RM4 1.20 av-cam.bin 3bef9488... */
#define ORIL_DATA_SZ_EXP    0x000C7228u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63E986FCu
#endif
#define SLOT63_PA           0x04622DACu /* curve table 0x64622CB0 + 63*4 */
#define REC_FNV_EXP         0x0F64E280u /* FNV-1a of words 0..87 and 96..104 (retail) */
#elif defined(TARGET_A6100)
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x644F1000u /* ILCE-6100 1.00 av-cam.bin 58b2118d... */
#define ORIL_DATA_SZ_EXP    0x000D0798u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63E536BCu
#endif
#define SLOT63_PA           0x04584538u /* curve table 0x6458443C + 63*4 */
#define REC_FNV_EXP         0x0F64E280u /* FNV-1a of words 0..87 and 96..104 (retail) */
#else
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x644D3380u /* 8.2.5.7 av-cam.bin 90d515cf... */
#define ORIL_DATA_SZ_EXP    0x000CEE64u
#define VA2PA               0x60000000u

#ifndef REC31_VA
#define REC31_VA            0x63E3C9D8u
#endif
#define SLOT63_PA           0x04564FC4u /* curve table 0x64564EC8 + 63*4 */
#define REC_FNV_EXP         0x0F64E280u /* FNV-1a of words 0..87 and 96..104 (retail) */
#endif
#define STOCK_TOP           (803u << 6)

static const uint16_t ext_codes[8] = {816u, 828u, 839u, 849u, 858u, 867u, 874u, 882u};

struct st {
    uint32_t magic, active, apply_count, last_error_code;
#ifdef SL_UNIVERSAL
    uint32_t target_idx; /* TGT1 bss_idx_off = 16, --bss 20 */
#endif
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((struct st *)__smod_bss)
#ifdef SL_UNIVERSAL
_Static_assert(__builtin_offsetof(struct st, target_idx) == 16u, "SL target_idx");
static inline const struct sl_target_desc *sl_tgt(void) {
    uint32_t idx = ST->target_idx;
    return &sl_targets[idx < 7u ? idx : 0u];
}
#endif

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

typedef struct { char b[160]; int n; } lbuf_t;
static void lb_ch(lbuf_t *l, char c) { if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c; }
static void lb_str(lbuf_t *l, const char *s) { while (*s) lb_ch(l, *s++); }
static void lb_hex(lbuf_t *l, uint32_t v) {
    for (int sh = 28; sh >= 0; sh -= 4) {
        uint32_t nib = (v >> sh) & 0xfu;
        lb_ch(l, (char)(nib < 10u ? ('0' + nib) : ('a' + nib - 10u)));
    }
}
static void lb_flush(const lbuf_t *l) {
    long fd = sc3(5 /* open */, (long)"/tmp_bt/mods/slog3_ext.log", 01 | 0100 | 02000, 0644);
    if (fd >= 0) {
        sc3(4 /* write */, fd, (long)l->b, (long)l->n);
        sc3(6 /* close */, fd, 0, 0);
    }
}

/* map the 4 KiB page holding pa; returns the page VA or 0 */
static uint32_t map_page(long fd, uint32_t pa, int prot) {
    long page = sc6(192 /* mmap2 */, 0, 4096, prot, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return 0u;
    return (uint32_t)page;
}

static int check_oril(long fd) {
    uint32_t pg = map_page(fd, AVCAM_PHYS_BASE, 1);
    if (!pg) return -1;
    const volatile uint32_t *w = (const volatile uint32_t *)pg;
    int ok = (w[0] == ORIL_MAGIC_0 && w[1] == ORIL_MAGIC_1 && w[2] == ORIL_VERSION &&
              w[0xB8u / 4u] == ORIL_DATA_VA_EXP && w[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
    sc3(91 /* munmap */, (long)pg, 4096, 0);
    return ok ? 0 : -1;
}

static int read_u32(long fd, uint32_t pa, uint32_t *out) {
    uint32_t pg = map_page(fd, pa, 1);
    if (!pg) return -1;
    *out = *(const volatile uint32_t *)(pg + (pa & 0xfffu));
    sc3(91 /* munmap */, (long)pg, 4096, 0);
    return 0;
}

static void apply(int enable, int reason) {
    struct st *s = ST;
    if (s->magic != 0x33474F4Cu) { s->magic = 0x33474F4Cu; s->active = 0; s->apply_count = 0; s->last_error_code = 0; }
    lbuf_t l; l.n = 0;
    lb_str(&l, enable ? "SL3X_ON rsn=" : "SL3X_OFF rsn=");
    lb_ch(&l, (char)('0' + (reason & 7)));
    long fd = sc3(5 /* open */, (long)"/dev/mem", 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) { s->last_error_code = 1u; lb_str(&l, " err=open\n"); lb_flush(&l); return; }
    const uint32_t rec_pa = REC31_VA - VA2PA;
    uint32_t slot = 0, code = 0u;
    if (check_oril(fd) != 0) code = 2u;
    else if (read_u32(fd, SLOT63_PA, &slot) != 0 || slot != REC31_VA) code = 3u;
#ifndef SL_UNIVERSAL
#ifdef REC_IS_U16
#define SL_IS_U16 1u
#else
#define SL_IS_U16 0u
#endif
#endif
    const uint32_t is_u16 = SL_IS_U16;
    const uint32_t rec_bytes = is_u16 ? 210u : 420u;
    uint32_t pg = 0u;
    if (!code) {
        if (((rec_pa & 0xfffu) + rec_bytes) > 4096u) code = 4u;
        else if (!(pg = map_page(fd, rec_pa, 3))) code = 1u;
    }
    volatile uint16_t *w16 = (volatile uint16_t *)(pg + (rec_pa & 0xfffu));
    volatile uint32_t *w32 = (volatile uint32_t *)(pg + (rec_pa & 0xfffu));
    uint32_t state = 0u;
    if (!code) {
        uint32_t h = 0x811C9DC5u;
        for (uint32_t i = 0; i < 105u; i++) {
            if (i >= 88u && i < 96u) continue;
            uint32_t v = is_u16 ? (uint32_t)w16[i] : w32[i];
            uint32_t nb = is_u16 ? 2u : 4u;
            for (uint32_t k = 0; k < nb; k++) { h ^= (v >> (8u * k)) & 0xffu; h *= 0x01000193u; }
        }
        if (h != REC_FNV_EXP) code = 5u;
        int all_stock = 1, all_ours = 1, all_known = 1;
        for (uint32_t i = 0; i < 8u; i++) {
            uint32_t v = is_u16 ? (uint32_t)w16[88u + i] : w32[88u + i];
            if (v != STOCK_TOP) all_stock = 0;
            if (v != ((uint32_t)ext_codes[i] << 6)) all_ours = 0;
            if (v != STOCK_TOP && v != ((uint32_t)ext_codes[i] << 6)) all_known = 0;
        }
        state = all_stock ? 1u : all_ours ? 2u : all_known ? 4u : 3u;
        if (!code && (state == 3u || (enable && state == 4u))) code = 6u;
    }
    lb_str(&l, " top=");
    lb_hex(&l, pg ? (is_u16 ? (uint32_t)w16[95] : w32[95]) : 0u);
    if (code) {
        if (pg) sc3(91 /* munmap */, (long)pg, 4096, 0);
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = code;
        lb_str(&l, code == 2u ? " err=oril_hdr\n" : code == 3u ? " err=slot\n" : code == 5u ? " err=record\n"
                   : code == 6u ? " err=top_moved\n" : " err=map\n");
        lb_flush(&l);
        return;
    }
    uint32_t written = 0u;
    int err = 0, rb_ok = 1;
    if ((enable && state == 1u) || (!enable && (state == 2u || state == 4u))) {
        for (uint32_t i = 0; i < 8u; i++) {
            uint32_t want = enable ? ((uint32_t)ext_codes[i] << 6) : STOCK_TOP;
            if (is_u16) {
                w16[88u + i] = (uint16_t)want;
                __asm__ volatile("dsb sy" ::: "memory");
                if ((uint32_t)w16[88u + i] != (uint16_t)want) err = 1;
            } else {
                w32[88u + i] = want;
                __asm__ volatile("dsb sy" ::: "memory");
                if (w32[88u + i] != want) err = 1;
            }
            written++;
        }
        if (err) {
            for (uint32_t i = 0; i < 8u; i++) {
                if (is_u16) w16[88u + i] = (uint16_t)STOCK_TOP;
                else w32[88u + i] = STOCK_TOP;
            }
            __asm__ volatile("dsb sy" ::: "memory");
            for (uint32_t i = 0; i < 8u; i++) {
                uint32_t got = is_u16 ? (uint32_t)w16[88u + i] : w32[88u + i];
                if (got != STOCK_TOP) rb_ok = 0;
            }
        }
    }
    uint32_t top = is_u16 ? (uint32_t)w16[95] : w32[95];
    sc3(91 /* munmap */, (long)pg, 4096, 0);
    sc3(6 /* close */, fd, 0, 0);
    s->apply_count++;
    s->active = (!err && enable) ? 1u : 0u;
    s->last_error_code = !err ? 0u : rb_ok ? 7u : 8u;
    lb_str(&l, !err ? " st=ok w=" : rb_ok ? " st=write_err rb=stock w=" : " st=write_err rb=fail w=");
    lb_hex(&l, written);
    lb_str(&l, " now=");
    lb_hex(&l, top);
    lb_ch(&l, '\n');
    lb_flush(&l);
}

__attribute__((visibility("default"))) void sl_on(int reason) { apply(1, reason); }
__attribute__((visibility("default"))) void sl_off(int reason) { apply(0, reason); }
