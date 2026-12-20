/* Bitrate Boost (SMOD v2 + SMNU submenu) -- ILCE-6400 FW 2.00 public updater (8.2.5.7)
 *
 * RAM-only patch of Sony's XAVC S encoder start-parameter table `config_start_param_avc`
 * (av-cam.bin VA 0x63E24648, PA 0x03E24648, stride 0x64, 148 rows). Sony's lookup
 * (0x639C8AF8) picks one row per record start and copies it field by field into the
 * encoder start message (0x639C8258..) and into the open-complete message that tells the
 * recorder the bitrate (0x639C9544). No range check exists on that path.
 *
 * Row fields used here (all little-endian u32 words):
 *   +0x1C  M (u8: I/P distance, 3 = two B-frames) | pad (u8) | N (u16 at +0x1E: GOP length, frames)
 *   +0x20  Nd (u16: IDR period, frames) | flags (u8) | slices (u8 at +0x23)
 *   +0x24  entropy | profile_idc | level_idc (+0x26) | chroma
 *   +0x34/+0x38  target bitrate: (v+1) << (scale+6)
 *   +0x3C/+0x40  peak (NAL HRD) bitrate: (v+1) << (scale+6)
 *   +0x44/+0x48  CPB size: (v+1) << (scale+4)
 *
 * Patched rows:
 *   HD rows 10..14 (1920x1080 59.94/50/29.97/25/23.976p, quality 13 = "50M"):
 *     50 Mbps L4.1/4.2 -> 97.0 target / 99.99 peak / 104 Mbit CPB at level 5.1
 *     (the exact words of Sony's own 4K 100M and 1080p 120p 100M rows).
 *     Optional slices 4 -> 8 (what Sony's 1080p 120p rows use).
 *   4K rows 0, 1, 4 (3840x2160 29.97/25/23.976p, quality 11 = "100M"):
 *     peak 150 / 200 / 240 Mbps, target = 0.97 x peak, CPB = 1.04 x peak (Sony's 4K ratios).
 *   H.264 High@L5.1 limits: VCL MaxBR 300 Mbps, NAL 360 Mbps, CPB 300 Mbit (VCL); all tiers stay inside.
 *   GOP (all 8 rows, independent of the bitrate items): Sony's marshaller (0x639C8258) copies
 *     +0x1C/+0x1E/+0x20 into MParam/NParam/NdParam of the encoder start message unchecked.
 *     Stock: M=3, N = 0.5 s, Nd = 2N. Short: N = largest multiple of M <= N/2 (6 at 24-30p,
 *     12 at 50p, 15 at 59.94p: 0.2-0.25 s), Nd = 2N. Short no-B: the same N and Nd with M=1
 *     (IPPP, as Sony's own proxy and MP4 rows). N=1 (All-Intra) is not offered: whether the
 *     encoder firmware accepts it is unknown.
 *
 * Submenu (cfg bytes at __smod_bss + 4; 0 = default):
 *   cfg[0] HD 24-60p : 0 = 100 Mbps,        1 = Stock 50 Mbps
 *   cfg[1] 4K 24-30p : 0 = Stock 100 Mbps,  1 = 150 Mbps, 2 = 200 Mbps, 3 = 240 Mbps
 *   cfg[2] HD Slices : 0 = Stock (4),       1 = 8 (as 120p)
 *   cfg[3] GOP       : 0 = Stock,           1 = Short,          2 = Short no-B
 *
 * Safety: checks the ORIL build header, then every row identity word and every target word
 * against stock-or-known-patched before writing one byte (fail-closed). On a write error it
 * rolls everything back to stock. OFF (or a power cycle) restores every word to stock.
 * Log: /tmp_bt/mods/bitrate_boost.log
 */
#include <stdint.h>

#define BB_STATE_MAGIC      0x54524242u /* "BBRT" */
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#if defined(BB_UNIVERSAL)
struct bb_target_desc {
    uint32_t oril_b8;
    uint32_t oril_bc;
    uint32_t row_base_pa;
};
static const struct bb_target_desc bb_targets[7] = {
    {0x644D3380u, 0x000CEE64u, 0x03E24648u}, /* ilce_6400_8257 */
    {0x64560700u, 0x000D7A20u, 0x03E8A620u}, /* zv_e10 */
    {0x64588400u, 0x000CA5C4u, 0x03EA59A8u}, /* ilce_7c_203 */
    {0x64696C80u, 0x000BCC34u, 0x03E34054u}, /* ilce_7m3_404 */
    {0x645B1A00u, 0x000C8B1Cu, 0x03E96244u}, /* ilce_7rm4a_113 */
    {0x644F1000u, 0x000D0798u, 0x03E36C50u}, /* ilce_6100 */
    {0x6458D180u, 0x000C7228u, 0x03E7E4CCu}, /* ilce_7rm4_120 */
};
static inline const struct bb_target_desc *bb_tgt(void);
#define ORIL_DATA_VA_EXP (bb_tgt()->oril_b8)
#define ORIL_DATA_SZ_EXP (bb_tgt()->oril_bc)
#define BB_ROW_BASE_PA   (bb_tgt()->row_base_pa)
#elif defined(TARGET_ZVE10)
#define ORIL_DATA_VA_EXP    0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ORIL_DATA_SZ_EXP    0x000D7A20u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03E8A620u /* config_start_param_avc row 0 */
#endif
#elif defined(TARGET_ILCE7C_203)
#define ORIL_DATA_VA_EXP    0x64588400u /* ILCE-7C 2.03 av-cam.bin 0c77df57... */
#define ORIL_DATA_SZ_EXP    0x000CA5C4u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03EA59A8u /* config_start_param_avc row 0 */
#endif
#elif defined(TARGET_ILCE7M3_404)
#define ORIL_DATA_VA_EXP    0x64696C80u /* ILCE-7M3 4.04 av-cam.bin e1b0f84e... */
#define ORIL_DATA_SZ_EXP    0x000BCC34u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03E34054u /* config_start_param_avc row 0 */
#endif
#elif defined(TARGET_ILCE7RM4_120)
#define ORIL_DATA_VA_EXP    0x6458D180u /* ILCE-7RM4 1.20 av-cam.bin 3bef9488... */
#define ORIL_DATA_SZ_EXP    0x000C7228u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03E7E4CCu /* config_start_param_avc row 0 */
#endif
#elif defined(TARGET_A6100)
#define ORIL_DATA_VA_EXP    0x644F1000u /* ILCE-6100 1.00 av-cam.bin 58b2118d... */
#define ORIL_DATA_SZ_EXP    0x000D0798u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03E36C50u /* config_start_param_avc row 0 */
#endif
#else
#define ORIL_DATA_VA_EXP    0x644D3380u /* 8.2.5.7 av-cam.bin 90d515cf... */
#define ORIL_DATA_SZ_EXP    0x000CEE64u

#ifndef BB_ROW_BASE_PA
#define BB_ROW_BASE_PA      0x03E24648u /* config_start_param_avc row 0 */
#endif
#endif
#define BB_ROW_STRIDE       0x64u

#define OFF_TYPE            0x00u
#define OFF_SIZE            0x04u
#define OFF_FRAME           0x0Cu
#define OFF_QUAL            0x14u
#define OFF_MN              0x1Cu
#define OFF_IDR_SL          0x20u
#define OFF_PROF            0x24u
#define OFF_TGT_S           0x34u
#define OFF_TGT_V           0x38u
#define OFF_PEAK_S          0x3Cu
#define OFF_PEAK_V          0x40u
#define OFF_CPB_S           0x44u
#define OFF_CPB_V           0x48u

#define SIZE_4K             0x08700F00u /* 3840 | 2160 << 16 */
#define SIZE_HD             0x04380780u /* 1920 | 1080 << 16 */

/* Sony's own 100M words (4K rows 0/1/4, 1080p120 rows 6/7) */
#define W100_TGT_V          0x00172068u /* 97,000,000 */
#define W100_PEAK_S         0x00000007u
#define W100_PEAK_V         0x00002FAEu /* 99,999,744 */
#define W100_CPB_S          0x00000005u
#define W100_CPB_V          0x00031974u /* 104,000,000 */
#define W_PROF_L51          0x01336401u /* CABAC, High (100), L5.1 (0x33), 4:2:0 */

/* Stock HD 50M words (rows 10..14) */
#define W50_TGT_V           0x000BEBC1u /* 50,000,000 */
#define W50_PEAK_S          0x00000006u
#define W50_PEAK_V          0x00003937u /* 59,998,208 */
#define W50_CPB_S           0x00000004u
#define W50_CPB_V           0x0003D08Fu /* 64,000,000 */

typedef struct {
    uint8_t  row;
    uint8_t  frame;
    uint16_t n_short;       /* GOP length for the Short options */
    uint32_t prof_stock;
    uint32_t idr_sl_stock;
    uint32_t mn_stock;      /* +0x1C word: M | N << 16 */
} hd_row_t;

static const hd_row_t HD_ROWS[5] = {
    {10, 0, 15, 0x012A6401u, 0x0400003Cu, 0x001E0003u}, /* 59.94p L4.2, M3 N30 Nd60 */
    {11, 1, 12, 0x012A6401u, 0x04000030u, 0x00180003u}, /* 50p    L4.2, M3 N24 Nd48 */
    {12, 2,  6, 0x01296401u, 0x0400001Eu, 0x000F0003u}, /* 29.97p L4.1, M3 N15 Nd30 */
    {13, 3,  6, 0x01296401u, 0x04000018u, 0x000C0003u}, /* 25p    L4.1, M3 N12 Nd24 */
    {14, 5,  6, 0x01296401u, 0x04000018u, 0x000C0003u}, /* 23.98p L4.1, M3 N12 Nd24 */
};

static const uint8_t K4_ROWS[3]   = {0, 1, 4};
static const uint8_t K4_FRAMES[3] = {2, 3, 5};
static const uint32_t K4_MN_STOCK[3]    = {0x000F0003u, 0x000C0003u, 0x000C0003u}; /* M3 N15 / N12 / N12 */
static const uint32_t K4_IDRSL_STOCK[3] = {0x0800001Eu, 0x08000018u, 0x08000018u}; /* Nd 30/24/24, 8 slices */
#define K4_N_SHORT          6u

/* 4K tiers 0..3: {target_v, peak_v, cpb_v}, scales stay 0 / 7 / 5 */
static const uint32_t K4_TIERS[4][3] = {
    {0x00172068u, 0x00002FAEu, 0x00031974u}, /* stock: 97.0 / 99.999744 / 104.0      */
    {0x0022B09Cu, 0x00004785u, 0x0004A62Eu}, /* 150:  145.499968 / 149.995520 / 155.999744 */
    {0x002E40D1u, 0x00005F5Du, 0x000632E9u}, /* 200:  194.000000 / 199.999488 / 208.000000 */
    {0x003780FBu, 0x0000726Fu, 0x0007704Bu}, /* 240:  232.800000 / 239.992832 / 249.600000 */
};
static const uint16_t K4_MBPS[4] = {100, 150, 200, 240};

struct bb_bss_state {
    uint32_t magic;
    uint8_t  cfg[8];          /* offset 4: synced by Mod Loader v2 SMNU (cfg[0..3]) */
    uint32_t active;
    uint32_t apply_count;
    uint32_t last_written;
    uint32_t last_unchanged;
    uint32_t last_error_code; /* 0 ok, 1 open, 2 oril_hdr, 3 preflight, 5 write (rolled back), 6 write+rollback */
    uint32_t last_error_idx;  /* code 3: preflight site; 5/6: apply write | first failed restore << 8 */
    uint32_t hd_applied;      /* 1 = HD rows at 100M */
    uint32_t k4_applied;      /* 4K tier index 0..3 */
    uint32_t sl_applied;      /* 1 = HD slices 8 */
    uint32_t gop_applied;     /* 0 stock, 1 short, 2 short no-B */
#ifdef BB_UNIVERSAL
    uint32_t target_idx;      /* TGT1 bss_idx_off = 52, --bss 56 */
#endif
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define BB_BSS ((struct bb_bss_state *)__smod_bss)
#ifdef BB_UNIVERSAL
_Static_assert(__builtin_offsetof(struct bb_bss_state, target_idx) == 52u, "BB target_idx");
static inline const struct bb_target_desc *bb_tgt(void) {
    uint32_t idx = BB_BSS->target_idx;
    return &bb_targets[idx < 7u ? idx : 0u];
}
#endif

/* ---- Raw Linux ARM EABI syscalls (freestanding) ---- */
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

/* ---- Bounded ASCII logger ---- */
typedef struct {
    char b[240];
    int  n;
} lbuf_t;

static void lb_ch(lbuf_t *l, char c) {
    if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c;
}

static void lb_str(lbuf_t *l, const char *s) {
    while (*s) lb_ch(l, *s++);
}

static void lb_hex(lbuf_t *l, uint32_t v, int digits) {
    for (int sh = (digits - 1) * 4; sh >= 0; sh -= 4) {
        uint32_t nib = (v >> sh) & 0xfu;
        lb_ch(l, (char)(nib < 10u ? ('0' + nib) : ('a' + nib - 10u)));
    }
}

static void lb_dec(lbuf_t *l, uint32_t v) {
    char t[10];
    int n = 0;
    do {
        uint32_t q = 0, r = v;
        while (r >= 10u) { r -= 10u; q++; } /* no __aeabi_uidiv in a freestanding mod */
        t[n++] = (char)('0' + r);
        v = q;
    } while (v && n < 10);
    while (n) lb_ch(l, t[--n]);
}

static void lb_flush(const lbuf_t *l) {
    long fd = sc3(5 /* open */, (long)"/tmp_bt/mods/bitrate_boost.log",
                  01 | 0100 | 02000 /* O_WRONLY | O_CREAT | O_APPEND */, 0644);
    if (fd >= 0) {
        sc3(4 /* write */, fd, (long)l->b, (long)l->n);
        sc3(6 /* close */, fd, 0, 0);
    }
}

/* ---- /dev/mem: one 4 KiB page mapped per access, strict 32-bit alignment ---- */
static int phys_read_u32(long mem_fd, uint32_t pa, uint32_t *out) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, mem_fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    *out = *(const volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    sc3(91 /* munmap */, page, 4096, 0);
    return 0;
}

static int phys_write_u32(long mem_fd, uint32_t pa, uint32_t want, int *wrote) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 3 /* PROT_READ|PROT_WRITE */, 1 /* MAP_SHARED */, mem_fd,
                    (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    volatile uint32_t *p = (volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    int rc = 0;
    *wrote = 0;
    if (*p != want) {
        *p = want;
        __asm__ volatile("dsb sy" ::: "memory");
        if (*p == want) *wrote = 1;
        else rc = -1;
    }
    sc3(91 /* munmap */, page, 4096, 0);
    return rc;
}

static int check_oril_identity(long mem_fd) {
    long page = sc6(192 /* mmap2 */, 0, 4096, 1, 1, mem_fd, (long)(AVCAM_PHYS_BASE >> 12));
    if (page < 0 && page > -4096) return -1;
    const volatile uint32_t *w = (const volatile uint32_t *)(uint32_t)page;
    int ok = (w[0] == ORIL_MAGIC_0 && w[1] == ORIL_MAGIC_1 && w[2] == ORIL_VERSION &&
              w[0xB8u / 4u] == ORIL_DATA_VA_EXP && w[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
    sc3(91 /* munmap */, page, 4096, 0);
    return ok ? 0 : -1;
}

static uint32_t row_pa(uint32_t row) {
    return BB_ROW_BASE_PA + row * BB_ROW_STRIDE;
}

static int expect_eq(long fd, uint32_t pa, uint32_t v) {
    uint32_t cur;
    return phys_read_u32(fd, pa, &cur) == 0 && cur == v;
}

static int expect_any(long fd, uint32_t pa, uint32_t a, uint32_t b) {
    uint32_t cur;
    return phys_read_u32(fd, pa, &cur) == 0 && (cur == a || cur == b);
}

static int expect_k4(long fd, uint32_t pa, int col) {
    uint32_t cur;
    if (phys_read_u32(fd, pa, &cur) != 0) return 0;
    for (int t = 0; t < 4; t++)
        if (cur == K4_TIERS[t][col]) return 1;
    return 0;
}

static uint32_t hd_slices8(uint32_t stock) {
    return (stock & 0x00FFFFFFu) | 0x08000000u;
}

/* +0x1C word for a GOP option: stock, or M (3, or 1 for no-B) | N_short << 16 */
static uint32_t gop_mn(uint32_t stock, uint32_t n_short, int gop) {
    if (gop == 0) return stock;
    return (gop == 2 ? 1u : 3u) | (n_short << 16);
}

/* +0x20 word for a GOP option: keeps flags/slices, Nd = 2 * N_short */
static uint32_t gop_idr(uint32_t idr_sl, uint32_t n_short, int gop) {
    if (gop == 0) return idr_sl;
    return (idr_sl & 0xFFFF0000u) | (2u * n_short);
}

static int expect_mn(long fd, uint32_t pa, uint32_t stock, uint32_t n_short) {
    uint32_t cur;
    if (phys_read_u32(fd, pa, &cur) != 0) return 0;
    for (int g = 0; g < 3; g++)
        if (cur == gop_mn(stock, n_short, g)) return 1;
    return 0;
}

/* HD +0x20: stock or 8 slices, each with stock or short Nd */
static int expect_hd_idr(long fd, uint32_t pa, uint32_t stock, uint32_t n_short) {
    uint32_t cur;
    if (phys_read_u32(fd, pa, &cur) != 0) return 0;
    uint32_t v[2] = {stock, hd_slices8(stock)};
    for (int i = 0; i < 2; i++)
        if (cur == v[i] || cur == gop_idr(v[i], n_short, 1)) return 1;
    return 0;
}

/* Phase 1: read-only preflight; returns 0 or a site index (1-based) on mismatch. */
static uint32_t preflight(long fd) {
    uint32_t idx = 0u;
    for (int i = 0; i < 5; i++) {
        uint32_t b = row_pa(HD_ROWS[i].row);
        idx = 0x10u + (uint32_t)i * 0x10u;
        if (!expect_eq(fd, b + OFF_TYPE, 4u)) return idx + 0;
        if (!expect_eq(fd, b + OFF_SIZE, SIZE_HD)) return idx + 1;
        if (!expect_eq(fd, b + OFF_FRAME, HD_ROWS[i].frame)) return idx + 2;
        if (!expect_eq(fd, b + OFF_QUAL, 13u)) return idx + 3;
        if (!expect_eq(fd, b + OFF_TGT_S, 0u)) return idx + 4;
        if (!expect_hd_idr(fd, b + OFF_IDR_SL, HD_ROWS[i].idr_sl_stock, HD_ROWS[i].n_short)) return idx + 5;
        uint32_t prof_cur = 0;
        if (phys_read_u32(fd, b + OFF_PROF, &prof_cur)) return idx + 6;
        if (prof_cur != HD_ROWS[i].prof_stock && prof_cur != W_PROF_L51 && prof_cur != 0x02337A01u) return idx + 6;
        if (!expect_any(fd, b + OFF_TGT_V, W50_TGT_V, W100_TGT_V)) return idx + 7;
        if (!expect_any(fd, b + OFF_PEAK_S, W50_PEAK_S, W100_PEAK_S)) return idx + 8;
        if (!expect_any(fd, b + OFF_PEAK_V, W50_PEAK_V, W100_PEAK_V)) return idx + 9;
        if (!expect_any(fd, b + OFF_CPB_S, W50_CPB_S, W100_CPB_S)) return idx + 10;
        if (!expect_any(fd, b + OFF_CPB_V, W50_CPB_V, W100_CPB_V)) return idx + 11;
        if (!expect_mn(fd, b + OFF_MN, HD_ROWS[i].mn_stock, HD_ROWS[i].n_short)) return idx + 12;
    }
    for (int i = 0; i < 3; i++) {
        uint32_t b = row_pa(K4_ROWS[i]);
        idx = 0x70u + (uint32_t)i * 0x10u;
        if (!expect_eq(fd, b + OFF_TYPE, 4u)) return idx + 0;
        if (!expect_eq(fd, b + OFF_SIZE, SIZE_4K)) return idx + 1;
        if (!expect_eq(fd, b + OFF_FRAME, K4_FRAMES[i])) return idx + 2;
        if (!expect_eq(fd, b + OFF_QUAL, 11u)) return idx + 3;
        if (!expect_eq(fd, b + OFF_TGT_S, 0u)) return idx + 4;
        if (!expect_eq(fd, b + OFF_PEAK_S, W100_PEAK_S)) return idx + 5;
        if (!expect_eq(fd, b + OFF_CPB_S, W100_CPB_S)) return idx + 6;
        uint32_t prof_cur = 0;
        if (phys_read_u32(fd, b + OFF_PROF, &prof_cur)) return idx + 7;
        if (prof_cur != W_PROF_L51 && prof_cur != 0x01336E01u && prof_cur != 0x02337A01u) return idx + 7;
        if (!expect_k4(fd, b + OFF_TGT_V, 0)) return idx + 8;
        if (!expect_k4(fd, b + OFF_PEAK_V, 1)) return idx + 9;
        if (!expect_k4(fd, b + OFF_CPB_V, 2)) return idx + 10;
        uint32_t mn_cur = 0, idr_cur = 0;
        if (phys_read_u32(fd, b + OFF_MN, &mn_cur) || phys_read_u32(fd, b + OFF_IDR_SL, &idr_cur)) return idx + 11;
        if (mn_cur != 0x00010001u && !expect_mn(fd, b + OFF_MN, K4_MN_STOCK[i], K4_N_SHORT)) return idx + 11;
        if ((idr_cur & 0xFFFFu) != 1u &&
            !expect_any(fd, b + OFF_IDR_SL, K4_IDRSL_STOCK[i], gop_idr(K4_IDRSL_STOCK[i], K4_N_SHORT, 1))) return idx + 12;
    }
    return 0u;
}

/* One pass over the 55 words. MODE_APPLY stops at the first failed write; MODE_RESTORE writes every
 * word independently and counts the failures; MODE_VERIFY only reads back and counts mismatches. */
enum { MODE_APPLY = 0, MODE_RESTORE = 1, MODE_VERIFY = 2 };

typedef struct {
    uint32_t written;
    uint32_t unchanged;
    uint32_t n;       /* words visited, 1-based index of the current one */
    uint32_t fail;    /* failed writes (or mismatches when verifying) */
    uint32_t first;   /* index of the first failure, 0 = none */
    int mode;
} acc_t;

static void put(long fd, acc_t *a, uint32_t pa, uint32_t v) {
    int w = 0;
    a->n++;
    if (a->fail && a->mode == MODE_APPLY) return;
    int bad;
    if (a->mode == MODE_VERIFY) {
        bad = !expect_eq(fd, pa, v);
    } else {
        bad = phys_write_u32(fd, pa, v, &w) != 0;
        if (!bad) {
            if (w) a->written++;
            else a->unchanged++;
        }
    }
    if (bad) {
        a->fail++;
        if (!a->first) a->first = a->n;
    }
}

static void acc_init(acc_t *a, int mode) {
    a->written = 0u;
    a->unchanged = 0u;
    a->n = 0u;
    a->fail = 0u;
    a->first = 0u;
    a->mode = mode;
}

/* Phase 2: write the wanted state (hd: 0/1, tier: 0..3, sl8: 0/1, gop: 0..2). */
static void commit(long fd, acc_t *a, int hd, int tier, int sl8, int gop) {
    for (int i = 0; i < 5; i++) {
        uint32_t b = row_pa(HD_ROWS[i].row);
        put(fd, a, b + OFF_TGT_V, hd ? W100_TGT_V : W50_TGT_V);
        put(fd, a, b + OFF_PEAK_S, hd ? W100_PEAK_S : W50_PEAK_S);
        put(fd, a, b + OFF_PEAK_V, hd ? W100_PEAK_V : W50_PEAK_V);
        put(fd, a, b + OFF_CPB_S, hd ? W100_CPB_S : W50_CPB_S);
        put(fd, a, b + OFF_CPB_V, hd ? W100_CPB_V : W50_CPB_V);
        uint32_t prof_cur = 0;
        uint32_t prof_want = hd ? W_PROF_L51 : HD_ROWS[i].prof_stock;
        if (!phys_read_u32(fd, b + OFF_PROF, &prof_cur) && (prof_cur & 0xFFFFu) != 0x6401u) {
            prof_want = (prof_cur & 0xFF00FFFFu) | ((hd ? 0x33u : ((HD_ROWS[i].prof_stock >> 16) & 0xFFu)) << 16);
        }
        put(fd, a, b + OFF_PROF, prof_want);
        uint32_t idr = sl8 ? hd_slices8(HD_ROWS[i].idr_sl_stock) : HD_ROWS[i].idr_sl_stock;
        put(fd, a, b + OFF_IDR_SL, gop_idr(idr, HD_ROWS[i].n_short, gop));
        put(fd, a, b + OFF_MN, gop_mn(HD_ROWS[i].mn_stock, HD_ROWS[i].n_short, gop));
    }
    for (int i = 0; i < 3; i++) {
        uint32_t b = row_pa(K4_ROWS[i]);
        put(fd, a, b + OFF_TGT_V, K4_TIERS[tier][0]);
        put(fd, a, b + OFF_PEAK_V, K4_TIERS[tier][1]);
        put(fd, a, b + OFF_CPB_V, K4_TIERS[tier][2]);
        put(fd, a, b + OFF_IDR_SL, gop_idr(K4_IDRSL_STOCK[i], K4_N_SHORT, gop));
        put(fd, a, b + OFF_MN, gop_mn(K4_MN_STOCK[i], K4_N_SHORT, gop));
    }
}

static void bb_apply(int enable, int reason) {
    struct bb_bss_state *s = BB_BSS;
    if (s->magic != BB_STATE_MAGIC) {
        s->magic = BB_STATE_MAGIC;
        s->active = 0u;
        s->apply_count = 0u;
        s->last_written = 0u;
        s->last_unchanged = 0u;
        s->last_error_code = 0u;
        s->last_error_idx = 0u;
        s->hd_applied = 0u;
        s->k4_applied = 0u;
        s->sl_applied = 0u;
        s->gop_applied = 0u;
    }
    uint8_t c_hd = (s->cfg[0] <= 1u) ? s->cfg[0] : 0u;
    uint8_t c_4k = (s->cfg[1] <= 3u) ? s->cfg[1] : 0u;
    uint8_t c_sl = (s->cfg[2] <= 1u) ? s->cfg[2] : 0u;
    uint8_t c_gop = (s->cfg[3] <= 2u) ? s->cfg[3] : 0u;

    int want_hd = enable && c_hd == 0u;
    int want_tier = enable ? (int)c_4k : 0;
    int want_sl8 = enable && want_hd && c_sl == 1u; /* 8 slices only together with the HD boost */
    int want_gop = enable ? (int)c_gop : 0;

    lbuf_t l;
    l.n = 0;
    lb_str(&l, enable ? "BB_ON rsn=" : "BB_OFF rsn=");
    lb_hex(&l, (uint32_t)reason, 1);
    lb_str(&l, " cfg=");
    lb_hex(&l, c_hd, 1);
    lb_hex(&l, c_4k, 1);
    lb_hex(&l, c_sl, 1);
    lb_hex(&l, c_gop, 1);
    lb_str(&l, " hd=");
    lb_dec(&l, want_hd ? 100u : 50u);
    lb_str(&l, " 4k=");
    lb_dec(&l, K4_MBPS[want_tier]);
    lb_str(&l, " sl=");
    lb_dec(&l, want_sl8 ? 8u : 4u);
    lb_str(&l, " gop=");
    lb_dec(&l, (uint32_t)want_gop);

    long fd = sc3(5 /* open */, (long)"/dev/mem", 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        s->last_error_code = 1u;
        lb_str(&l, " err=open\n");
        lb_flush(&l);
        return;
    }
    if (check_oril_identity(fd) != 0) {
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = 2u;
        lb_str(&l, " err=oril_hdr\n");
        lb_flush(&l);
        return;
    }
    uint32_t bad = preflight(fd);
    if (bad) {
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = 3u;
        s->last_error_idx = bad;
        lb_str(&l, " err=preflight idx=");
        lb_hex(&l, bad, 2);
        lb_ch(&l, '\n');
        lb_flush(&l);
        return;
    }

    acc_t a, rb, vf;
    acc_init(&a, MODE_APPLY);
    acc_init(&rb, MODE_RESTORE);
    acc_init(&vf, MODE_VERIFY);
    commit(fd, &a, want_hd, want_tier, want_sl8, want_gop);
    int rolled = 0, rb_err = 0;
    if (a.fail) {
        /* Restore every word to stock even if some restore writes fail, then read all of them back. */
        commit(fd, &rb, 0, 0, 0, 0);
        commit(fd, &vf, 0, 0, 0, 0);
        rolled = 1;
        rb_err = rb.fail || vf.fail;
    }

    uint32_t r10t = 0, r10p = 0, r10l = 0, r0t = 0, r0p = 0, r0mn = 0;
    phys_read_u32(fd, row_pa(10) + OFF_TGT_V, &r10t);
    phys_read_u32(fd, row_pa(10) + OFF_PEAK_V, &r10p);
    phys_read_u32(fd, row_pa(10) + OFF_PROF, &r10l);
    phys_read_u32(fd, row_pa(0) + OFF_TGT_V, &r0t);
    phys_read_u32(fd, row_pa(0) + OFF_PEAK_V, &r0p);
    phys_read_u32(fd, row_pa(0) + OFF_MN, &r0mn);
    sc3(6 /* close */, fd, 0, 0);

    s->apply_count++;
    s->last_written = a.written;
    s->last_unchanged = a.unchanged;
    s->last_error_idx = rolled ? (a.first | (rb.first << 8)) : 0u;
    if (!rolled) {
        s->active = enable ? 1u : 0u;
        s->hd_applied = (uint32_t)want_hd;
        s->k4_applied = (uint32_t)want_tier;
        s->sl_applied = (uint32_t)want_sl8;
        s->gop_applied = (uint32_t)want_gop;
        s->last_error_code = 0u;
    } else {
        s->active = 0u;
        s->hd_applied = 0u;
        s->k4_applied = 0u;
        s->sl_applied = 0u;
        s->gop_applied = 0u;
        s->last_error_code = rb_err ? 6u : 5u;
    }

    lb_str(&l, rolled ? (rb_err ? " st=write_err rb=fail" : " st=write_err rb=ok") : " st=ok");
    if (rolled) {
        lb_str(&l, " at=");
        lb_hex(&l, a.first, 2);
        lb_str(&l, " rbf=");
        lb_dec(&l, rb.fail);
        lb_str(&l, " rbat=");
        lb_hex(&l, rb.first, 2);
        lb_str(&l, " bad=");
        lb_dec(&l, vf.fail);
    }
    lb_str(&l, " w=");
    lb_dec(&l, a.written);
    lb_str(&l, " u=");
    lb_dec(&l, a.unchanged);
    lb_str(&l, " r10=");
    lb_hex(&l, r10t, 8);
    lb_ch(&l, '/');
    lb_hex(&l, r10p, 8);
    lb_ch(&l, '/');
    lb_hex(&l, r10l, 8);
    lb_str(&l, " r0=");
    lb_hex(&l, r0t, 8);
    lb_ch(&l, '/');
    lb_hex(&l, r0p, 8);
    lb_ch(&l, '/');
    lb_hex(&l, r0mn, 8);
    lb_ch(&l, '\n');
    lb_flush(&l);
}

__attribute__((visibility("default"))) void bb_on(int reason) {
    bb_apply(1, reason);
}

__attribute__((visibility("default"))) void bb_off(int reason) {
    bb_apply(0, reason);
}

__attribute__((visibility("default"))) void bb_cfg(int reason) {
    if (BB_BSS->active) bb_apply(1, reason);
}
