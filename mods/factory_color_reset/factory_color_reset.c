/* FactoryColorReset (SMOD v2, plain ON/OFF) -- Sony ILCE-7RM4 FW 1.20 (39110_04.2020071501)
 *
 * One-click recovery mod ("Reset Stock Color") that unconditionally restores factory stock
 * values to all eight CamShadow ISP color/AWB tables modified by film-simulation / color-look /
 * AWB mods on Sony ILCE-7RM4 FW 1.20 (av-cam.bin SHA-256 3bef9488..., ORIL 0x6458D180 /
 * 0x000C7228), recovering cleanly from Sony's CamShadowWriteBackupAll (E0505 Hazard H01)
 * backup persistence if the camera was powered off with a CamShadow-modifying mod left ON.
 *
 * Targets restored on ON (all 28/28 BK4 factory presets identical; every target fits inside
 * a single 4 KiB page):
 *   1. lm  : CamShadow[1] +0x0150..+0x0155 (PA 0x044E6D2A, 6 B)    LutMode selectors
 *   2. a0  : CamShadow[1] +0x0200..+0x0211 (PA 0x044E6DDA, 18 B)   CC matrix A0 (s16[9])
 *   3. a1  : CamShadow[1] +0x0212..+0x0223 (PA 0x044E6DEC, 18 B)   CC matrix A1 (s16[9])
 *   4. b2  : CamShadow[1] +0x1124..+0x1135 (PA 0x044E7CFE, 18 B)   CC matrix B2 (s16[9])
 *   5. ycc : CamShadow[1] +0x0900..+0x092F (PA 0x044E74DA, 48 B)   YCbCr Chroma table (s16[24])
 *   6. l3  : CamShadow[7] +0x0000..+0x04BE (PA 0x0454B286, 1215 B) RefAdr[3] 3D LUT (all 0x00)
 *   7. awb : CamShadow[0] +0x0903..+0x0931 (PA 0x043F706F..9D, 6 B) Low-CT AWB retention bytes
 *   8. ct  : CamShadow[0] +0x0400..+0x040D (PA 0x043F6B6C, 14 B)   YCbCr/AWB CT knots (u16[7])
 *
 * Safety invariants:
 *   - Strict ORIL header guard (PA 0x035C6000, 5 words, PROT_READ) + unmodified CamShadow[1]
 *     and CamShadow[0] structural sentinels (PROT_READ). Refuses with rc=x and zero PROT_WRITE
 *     mappings if any guard mismatches.
 *   - LutMode (lm) is restored and readback-verified BEFORE RefAdr[3] (l3) is zeroed. If lm
 *     cannot be confirmed stock, l3 is skipped ('x') so Live View / JPEG never samples a zeroed
 *     3D LUT while LutMode is still 0x03.
 *   - Read-only preflight per table: already-stock tables return 'a' with zero PROT_WRITE
 *     mappings and zero writes. Dirty tables map RW, write exact stock bytes, issue a data
 *     synchronization barrier, and readback-verify ('w' on match, 'v' on verify mismatch).
 *   - OFF is an intentional harmless no-op ("factory_color_reset on=0 rc=a", returns 0, zero
 *     /dev/mem opens, zero writes) because there is no un-reset action.
 *
 * Log: /tmp_bt/mods/factory_color_reset.log
 *   OFF           : "factory_color_reset on=0 rc=a\n"
 *   ON early fail : "factory_color_reset on=1 rc=<e|x>\n"
 *   ON result     : "factory_color_reset on=1 lm=<c> a0=<c> a1=<c> b2=<c> ycc=<c> l3=<c> awb=<c> ct=<c>\n"
 *     w = written & readback-verified
 *     a = already stock (0 writes, 0 PROT_WRITE mmaps)
 *     v = post-write readback mismatch
 *     x = skipped / guard refused
 *     e = /dev/mem open or mmap2 error
 */
#include <stdint.h>

#define FCR_STATE_MAGIC     0x52434653u /* "SFCR" */

#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x6458D180u /* ILCE-7RM4 FW 1.20 av-cam.bin */
#define ORIL_DATA_SZ_EXP    0x000C7228u

/* Five single-page CamShadow physical pages on ILCE-7RM4 FW 1.20 */
#define CS1_LO_PAGE_PA      0x044E6000u
#define CS1_HI_PAGE_PA      0x044E7000u
#define CS7_L3_PAGE_PA      0x0454B000u
#define CS0_HI_PAGE_PA      0x043F7000u
#define CS0_LO_PAGE_PA      0x043F6000u

/* Structural sentinels (never modified by any mod; verified identical across 28/28 BK4 presets) */
#define CS1_TAIL_OFF        0xD30u /* CS1+0x156..+0x159 == 0xFF, 0xFF, 0xFF, 0xFF */
#define CS1_LUT_EN_OFF      0xD3Cu /* CS1+0x162 == 0x01 */
#define CS1_YCC_EN_OFF      0xFD2u /* CS1+0x3F8 == 0x01 */
#define CS0_HDR_OFF         0x06Cu /* CS0+0x900..+0x902 == 0x71, 0x7B, 0x00 */
#define CS0_GATE_OFF        0x071u /* CS0+0x905..+0x909 == 0x00, 0x4A, 0xFF, 0xFF, 0x31 */

/* Page offsets for the 8 factory stock tables */
#define LM_PAGE_OFF         0xD2Au /* PA 0x044E6D2A, 6 B */
#define A0_PAGE_OFF         0xDDAu /* PA 0x044E6DDA, 18 B (9 x s16) */
#define A1_PAGE_OFF         0xDECu /* PA 0x044E6DEC, 18 B (9 x s16) */
#define B2_PAGE_OFF         0xCFEu /* PA 0x044E7CFE, 18 B (9 x s16) */
#define YCC_PAGE_OFF        0x4DAu /* PA 0x044E74DA, 48 B (24 x s16) */
#define L3_PAGE_OFF         0x286u /* PA 0x0454B286, 1215 B (all 0x00) */
#define L3_LEN              1215u
#define CT_PAGE_OFF         0xB6Cu /* PA 0x043F6B6C, 14 B (7 x u16) */

/* Exact factory stock tables (verified identical across all 28/28 ILCE-7RM4 FW 1.20 BK4 presets) */
static const uint8_t STOCK_LM[6] = {
    0x02u, 0x02u, 0x01u, 0x01u, 0x00u, 0x00u
};

static const uint16_t STOCK_A0[9] = {
    0x0475u, 0xFF33u, 0x0058u,
    0xFFCCu, 0x04CDu, 0xFF66u,
    0x0046u, 0xFF1Fu, 0x049Bu
};

static const uint16_t STOCK_A1[9] = {
    0x0436u, 0xFF66u, 0x0064u,
    0x000Fu, 0x04BEu, 0xFF33u,
    0xFFBBu, 0xFF14u, 0x0530u
};

static const uint16_t STOCK_B2[9] = {
    0x02FAu, 0x0130u, 0xFFD7u,
    0xFFD2u, 0x048Bu, 0xFFA3u,
    0xFFC7u, 0xFEC3u, 0x0577u
};

static const uint16_t STOCK_YCC[24] = {
    0xFFF2u, 0xFFB5u, 0xFFD7u, 0xFFE9u, 0xFFD9u, 0x0000u, 0xFFF9u, 0xFFE2u,
    0xFFE7u, 0x002Au, 0xFFC7u, 0x002Fu, 0x0004u, 0xFFF0u, 0x001Cu, 0xFFFFu,
    0xFFE0u, 0x0025u, 0xFFD5u, 0x0002u, 0x000Bu, 0xFFE2u, 0x001Bu, 0xFFF1u
};

static const uint16_t AWB6_OFFS[6] = {
    0x06Fu, 0x070u, 0x07Du, 0x07Eu, 0x09Cu, 0x09Du
};

static const uint8_t STOCK_AWB6[6] = {
    0x80u, 0x80u, 0x80u, 0x80u, 0x58u, 0xD0u
};

static const uint16_t STOCK_CT[7] = {
    0x5000u, 0x4000u, 0x6900u, 0x3800u, 0x6400u, 0x4000u, 0x5000u
};

struct fcr_bss_state {
    uint32_t magic;
    uint32_t run_count;
    uint32_t restore_count;
    uint32_t last_rc;
    uint32_t last_err;
    uint32_t codes_lo; /* lm, a0, a1, b2 */
    uint32_t codes_hi; /* ycc, l3, awb, ct */
    uint32_t reserved;
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define FCR_BSS ((struct fcr_bss_state *)__smod_bss)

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

static void *map_page(long fd, uint32_t pa, int rw) {
    long prot = rw ? 3 /* PROT_READ|PROT_WRITE */ : 1 /* PROT_READ */;
    long ret = sc6(192 /* SYS_mmap2 */, 0, 4096, prot, 1 /* MAP_SHARED */, fd,
                   (long)(pa >> 12));
    if ((unsigned long)ret >= 0xfffff000UL) return (void *)0;
    return (void *)ret;
}

static void unmap_page(const volatile void *p) {
    sc3(91 /* SYS_munmap */, (long)p, 4096, 0);
}

static int append_str(char *dst, int pos, int cap, const char *s) {
    while (*s && pos < cap) {
        dst[pos++] = *s++;
    }
    return pos;
}

static void write_log(const char *line, int len) {
    long fd = sc3(5 /* SYS_open */, (long)"/tmp_bt/mods/factory_color_reset.log",
                  0x441 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (fd >= 0) {
        sc3(4 /* SYS_write */, fd, (long)line, len);
        sc3(6 /* SYS_close */, fd, 0, 0);
    }
}

static void log_simple(int enable, char rc) {
    char buf[40];
    int p = 0;
    int cap = (int)sizeof(buf) - 1;
    p = append_str(buf, p, cap, "factory_color_reset on=");
    if (p < cap) buf[p++] = enable ? '1' : '0';
    p = append_str(buf, p, cap, " rc=");
    if (p < cap) buf[p++] = rc;
    buf[p++] = '\n';
    write_log(buf, p);
}

static void log_tables(const char codes[8]) {
    char buf[96];
    int p = 0;
    int cap = (int)sizeof(buf) - 1;
    p = append_str(buf, p, cap, "factory_color_reset on=1");
    p = append_str(buf, p, cap, " lm=");  if (p < cap) buf[p++] = codes[0];
    p = append_str(buf, p, cap, " a0=");  if (p < cap) buf[p++] = codes[1];
    p = append_str(buf, p, cap, " a1=");  if (p < cap) buf[p++] = codes[2];
    p = append_str(buf, p, cap, " b2=");  if (p < cap) buf[p++] = codes[3];
    p = append_str(buf, p, cap, " ycc="); if (p < cap) buf[p++] = codes[4];
    p = append_str(buf, p, cap, " l3=");  if (p < cap) buf[p++] = codes[5];
    p = append_str(buf, p, cap, " awb="); if (p < cap) buf[p++] = codes[6];
    p = append_str(buf, p, cap, " ct=");  if (p < cap) buf[p++] = codes[7];
    buf[p++] = '\n';
    write_log(buf, p);
}

static void init_bss(void) {
    if (FCR_BSS->magic != FCR_STATE_MAGIC) {
        FCR_BSS->magic = FCR_STATE_MAGIC;
        FCR_BSS->run_count = 0u;
        FCR_BSS->restore_count = 0u;
        FCR_BSS->last_rc = 0u;
        FCR_BSS->last_err = 0u;
        FCR_BSS->codes_lo = 0u;
        FCR_BSS->codes_hi = 0u;
        FCR_BSS->reserved = 0u;
    }
}

/* Returns 1 on match, 0 on mismatch, -1 on map failure. */
static int check_oril(long fd) {
    const volatile uint32_t *hdr = (const volatile uint32_t *)map_page(fd, AVCAM_PHYS_BASE, 0);
    if (!hdr) return -1;
    int ok = (hdr[0] == ORIL_MAGIC_0 &&
              hdr[1] == ORIL_MAGIC_1 &&
              hdr[2] == ORIL_VERSION &&
              hdr[0xB8u / 4u] == ORIL_DATA_VA_EXP &&
              hdr[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
    unmap_page(hdr);
    return ok ? 1 : 0;
}

/* Verify unmodified CamShadow[1] and CamShadow[0] structural sentinels (PROT_READ only).
 * Returns 1 on match, 0 on mismatch, -1 on map failure. */
static int check_sentinels(long fd) {
    const volatile uint8_t *cs1 = (const volatile uint8_t *)map_page(fd, CS1_LO_PAGE_PA, 0);
    if (!cs1) return -1;
    int ok1 = (cs1[CS1_TAIL_OFF + 0u] == 0xFFu &&
               cs1[CS1_TAIL_OFF + 1u] == 0xFFu &&
               cs1[CS1_TAIL_OFF + 2u] == 0xFFu &&
               cs1[CS1_TAIL_OFF + 3u] == 0xFFu &&
               cs1[CS1_LUT_EN_OFF] == 0x01u &&
               cs1[CS1_YCC_EN_OFF] == 0x01u);
    unmap_page(cs1);
    if (!ok1) return 0;

    const volatile uint8_t *cs0 = (const volatile uint8_t *)map_page(fd, CS0_HI_PAGE_PA, 0);
    if (!cs0) return -1;
    int ok0 = (cs0[CS0_HDR_OFF + 0u] == 0x71u &&
               cs0[CS0_HDR_OFF + 1u] == 0x7Bu &&
               cs0[CS0_HDR_OFF + 2u] == 0x00u &&
               cs0[CS0_GATE_OFF + 0u] == 0x00u &&
               cs0[CS0_GATE_OFF + 1u] == 0x4Au &&
               cs0[CS0_GATE_OFF + 2u] == 0xFFu &&
               cs0[CS0_GATE_OFF + 3u] == 0xFFu &&
               cs0[CS0_GATE_OFF + 4u] == 0x31u);
    unmap_page(cs0);
    return ok0 ? 1 : 0;
}

static char restore_u8_span(long fd, uint32_t page_pa, uint32_t off,
                            const uint8_t *stock, uint32_t count) {
    const volatile uint8_t *ro = (const volatile uint8_t *)map_page(fd, page_pa, 0);
    if (!ro) return 'e';
    int match = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (ro[off + i] != stock[i]) {
            match = 0;
            break;
        }
    }
    unmap_page(ro);
    if (match) return 'a';

    volatile uint8_t *rw = (volatile uint8_t *)map_page(fd, page_pa, 1);
    if (!rw) return 'e';
    for (uint32_t i = 0; i < count; i++) {
        rw[off + i] = stock[i];
    }
    __asm__ volatile("dsb" ::: "memory");
    int ok = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (rw[off + i] != stock[i]) {
            ok = 0;
            break;
        }
    }
    unmap_page(rw);
    return ok ? 'w' : 'v';
}

static char restore_u16_span(long fd, uint32_t page_pa, uint32_t off,
                             const uint16_t *stock, uint32_t count) {
    const volatile uint8_t *ro = (const volatile uint8_t *)map_page(fd, page_pa, 0);
    if (!ro) return 'e';
    const volatile uint16_t *ro16 = (const volatile uint16_t *)(ro + off);
    int match = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (ro16[i] != stock[i]) {
            match = 0;
            break;
        }
    }
    unmap_page(ro);
    if (match) return 'a';

    volatile uint8_t *rw = (volatile uint8_t *)map_page(fd, page_pa, 1);
    if (!rw) return 'e';
    volatile uint16_t *rw16 = (volatile uint16_t *)(rw + off);
    for (uint32_t i = 0; i < count; i++) {
        rw16[i] = stock[i];
    }
    __asm__ volatile("dsb" ::: "memory");
    int ok = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (rw16[i] != stock[i]) {
            ok = 0;
            break;
        }
    }
    unmap_page(rw);
    return ok ? 'w' : 'v';
}

static char restore_zero_span(long fd, uint32_t page_pa, uint32_t off, uint32_t count) {
    const volatile uint8_t *ro = (const volatile uint8_t *)map_page(fd, page_pa, 0);
    if (!ro) return 'e';
    int match = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (ro[off + i] != 0u) {
            match = 0;
            break;
        }
    }
    unmap_page(ro);
    if (match) return 'a';

    volatile uint8_t *rw = (volatile uint8_t *)map_page(fd, page_pa, 1);
    if (!rw) return 'e';
    for (uint32_t i = 0; i < count; i++) {
        rw[off + i] = 0u;
    }
    __asm__ volatile("dsb" ::: "memory");
    int ok = 1;
    for (uint32_t i = 0; i < count; i++) {
        if (rw[off + i] != 0u) {
            ok = 0;
            break;
        }
    }
    unmap_page(rw);
    return ok ? 'w' : 'v';
}

static char restore_awb6(long fd) {
    const volatile uint8_t *ro = (const volatile uint8_t *)map_page(fd, CS0_HI_PAGE_PA, 0);
    if (!ro) return 'e';
    int match = 1;
    for (uint32_t i = 0; i < 6u; i++) {
        if (ro[AWB6_OFFS[i]] != STOCK_AWB6[i]) {
            match = 0;
            break;
        }
    }
    unmap_page(ro);
    if (match) return 'a';

    volatile uint8_t *rw = (volatile uint8_t *)map_page(fd, CS0_HI_PAGE_PA, 1);
    if (!rw) return 'e';
    for (uint32_t i = 0; i < 6u; i++) {
        rw[AWB6_OFFS[i]] = STOCK_AWB6[i];
    }
    __asm__ volatile("dsb" ::: "memory");
    int ok = 1;
    for (uint32_t i = 0; i < 6u; i++) {
        if (rw[AWB6_OFFS[i]] != STOCK_AWB6[i]) {
            ok = 0;
            break;
        }
    }
    unmap_page(rw);
    return ok ? 'w' : 'v';
}

static uint32_t pack4(char c0, char c1, char c2, char c3) {
    return ((uint32_t)(uint8_t)c0) |
           ((uint32_t)(uint8_t)c1 << 8) |
           ((uint32_t)(uint8_t)c2 << 16) |
           ((uint32_t)(uint8_t)c3 << 24);
}

__attribute__((visibility("default"))) int fcr_on(void) {
    init_bss();
    FCR_BSS->run_count++;

    long fd = sc3(5 /* SYS_open */, (long)"/dev/mem",
                  2 /* O_RDWR */ | 0x101000 /* O_SYNC */, 0);
    if (fd < 0) {
        FCR_BSS->last_rc = (uint32_t)(uint8_t)'e';
        FCR_BSS->last_err = 1u;
        log_simple(1, 'e');
        return -1;
    }

    int oril_ok = check_oril(fd);
    if (oril_ok <= 0) {
        sc3(6 /* SYS_close */, fd, 0, 0);
        char rc = (oril_ok < 0) ? 'e' : 'x';
        FCR_BSS->last_rc = (uint32_t)(uint8_t)rc;
        FCR_BSS->last_err = (oril_ok < 0) ? 2u : 3u;
        log_simple(1, rc);
        return -1;
    }

    int sent_ok = check_sentinels(fd);
    if (sent_ok <= 0) {
        sc3(6 /* SYS_close */, fd, 0, 0);
        char rc = (sent_ok < 0) ? 'e' : 'x';
        FCR_BSS->last_rc = (uint32_t)(uint8_t)rc;
        FCR_BSS->last_err = (sent_ok < 0) ? 2u : 4u;
        log_simple(1, rc);
        return -1;
    }

    char c[8];
    /* 1. Restore LutMode FIRST before touching RefAdr[3] so Live View / JPEG never
     *    samples a zeroed 3D LUT while LutMode still points to bank 3. */
    c[0] = restore_u8_span(fd, CS1_LO_PAGE_PA, LM_PAGE_OFF, STOCK_LM, 6u);
    /* 2-5. Restore CamShadow[1] color matrices and YCbCr chroma table. */
    c[1] = restore_u16_span(fd, CS1_LO_PAGE_PA, A0_PAGE_OFF, STOCK_A0, 9u);
    c[2] = restore_u16_span(fd, CS1_LO_PAGE_PA, A1_PAGE_OFF, STOCK_A1, 9u);
    c[3] = restore_u16_span(fd, CS1_HI_PAGE_PA, B2_PAGE_OFF, STOCK_B2, 9u);
    c[4] = restore_u16_span(fd, CS1_HI_PAGE_PA, YCC_PAGE_OFF, STOCK_YCC, 24u);
    /* 6. Zero CamShadow[7] RefAdr[3] ONLY if LutMode is confirmed stock ('w' or 'a'). */
    c[5] = (c[0] == 'w' || c[0] == 'a')
         ? restore_zero_span(fd, CS7_L3_PAGE_PA, L3_PAGE_OFF, L3_LEN)
         : 'x';
    /* 7-8. Restore CamShadow[0] low-CT AWB bytes and CT interpolation knots. */
    c[6] = restore_awb6(fd);
    c[7] = restore_u16_span(fd, CS0_LO_PAGE_PA, CT_PAGE_OFF, STOCK_CT, 7u);

    sc3(6 /* SYS_close */, fd, 0, 0);

    FCR_BSS->codes_lo = pack4(c[0], c[1], c[2], c[3]);
    FCR_BSS->codes_hi = pack4(c[4], c[5], c[6], c[7]);

    int all_ok = 1;
    int any_written = 0;
    for (int i = 0; i < 8; i++) {
        if (c[i] == 'w') {
            any_written = 1;
        } else if (c[i] != 'a') {
            all_ok = 0;
        }
    }

    if (all_ok) {
        if (any_written) FCR_BSS->restore_count++;
        FCR_BSS->last_rc = (uint32_t)(uint8_t)(any_written ? 'w' : 'a');
        FCR_BSS->last_err = 0u;
    } else {
        FCR_BSS->last_rc = (uint32_t)(uint8_t)'v';
        FCR_BSS->last_err = 5u;
    }

    log_tables(c);
    return all_ok ? 0 : -1;
}

__attribute__((visibility("default"))) int fcr_off(void) {
    init_bss();
    FCR_BSS->last_rc = (uint32_t)(uint8_t)'a';
    FCR_BSS->last_err = 0u;
    log_simple(0, 'a');
    return 0;
}
