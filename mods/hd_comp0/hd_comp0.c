/* HD 10-bit 4:2:2 (HdComp0, SMOD v2) -- ILCE-6400 FW 2.00 camera build (dd8f8d0c...)
 *
 * RAM-only patch enabling uncompressed 4:2:2 UYVY capture from RCV into 0x2d9
 * and 10-bit High 4:2:2 H.264 encoding (50M XAVC S HD 24p/25p/30p/60p) via IMOLA:
 *
 *   - SSYC YC mode table (0x0434d304, 0x0434d34c, 0x0434d370): mem=0x2d9, comp=0
 *   - VFX format (0x0393ca76, 0x0393cb90): uncompressed 4:2:2 source/dest formats
 *   - Sequence_Movie / Sequence_MovieSplit APL0 bypass (0x03906f0c): skip APL0
 *     compression so RCV writes clean uncompressed UYVY directly to 0x2d9
 *   - IMOLA input chroma (0x03682d2e): input_image_chroma = 1 (interleaved UYVY)
 *   - IMOLA input stride (0x039d6d3c): double InputBufferWidth (1920 -> 3840)
 *     when input_image_compress == 0 (compressed modes remain unchanged)
 *   - AVC 50M HD encoder tables (60p/30p/25p/24p): High 4:2:2 (profile 122), 10-bit
 *
 * Safety: verifies ORIL header at PA 0x035C6000, checks every site against
 * stock or patched bytes before writing (fail-closed), verifies readback,
 * and rolls back all written sites on any error. OFF restores stock bytes.
 * Log: /tmp_bt/mods/hd_comp0.log
 */
#include <stdint.h>

#define HC_STATE_MAGIC      0x30434448u /* "HDC0" */
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x644F1000u /* camera av-cam.bin dd8f8d0c... */
#define ORIL_DATA_SZ_EXP    0x000D0798u

#define MAX_SITE_LEN        26u
#define NUM_SITES           19u

typedef struct {
    uint32_t pa;
    uint8_t  len;
    uint8_t  stock[MAX_SITE_LEN];
    uint8_t  patched[MAX_SITE_LEN];
} hc_site_t;

static const hc_site_t SITES[NUM_SITES] = {
    /* SSYC YC mode table (6 sites) */
    {0x0434d304u, 4, {0x95,0x02,0x00,0x00}, {0xd9,0x02,0x00,0x00}},
    {0x0434d308u, 4, {0x01,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00}},
    {0x0434d34cu, 4, {0x95,0x02,0x00,0x00}, {0xd9,0x02,0x00,0x00}},
    {0x0434d350u, 4, {0x01,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00}},
    {0x0434d370u, 4, {0x95,0x02,0x00,0x00}, {0xd9,0x02,0x00,0x00}},
    {0x0434d374u, 4, {0x01,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00}},

    /* VFX transfer formats (2 sites) */
    {0x0393ca76u, 6, {0x04,0x22,0x12,0x92,0x03,0x32}, {0x06,0x22,0x12,0x92,0x01,0x32}},
    {0x0393cb90u, 6, {0x04,0x22,0x24,0x92,0x03,0x32}, {0x06,0x22,0x24,0x92,0x01,0x32}},

    /* AVC 50M HD encoder profile/bit-depth/chroma tables (8 sites) */
    {0x03e36fddu, 6, {0x64,0x2a,0x01,0x00,0x05,0x07}, {0x7a,0x2a,0x02,0x01,0x04,0x06}},
    {0x03e3b700u, 6, {0x00,0x01,0x01,0x03,0x05,0x07}, {0x01,0x02,0x01,0x03,0x04,0x06}},
    {0x03e370a5u, 6, {0x64,0x29,0x01,0x00,0x05,0x07}, {0x7a,0x29,0x02,0x01,0x04,0x06}},
    {0x03e3b750u, 6, {0x00,0x01,0x01,0x03,0x05,0x07}, {0x01,0x02,0x01,0x03,0x04,0x06}},
    {0x03e37109u, 6, {0x64,0x29,0x01,0x00,0x05,0x07}, {0x7a,0x29,0x02,0x01,0x04,0x06}},
    {0x03e3b778u, 6, {0x00,0x01,0x01,0x03,0x05,0x07}, {0x01,0x02,0x01,0x03,0x04,0x06}},
    {0x03e3716du, 6, {0x64,0x29,0x01,0x00,0x05,0x07}, {0x7a,0x29,0x02,0x01,0x04,0x06}},
    {0x03e3b7a0u, 6, {0x00,0x01,0x01,0x03,0x05,0x07}, {0x01,0x02,0x01,0x03,0x04,0x06}},

    /* Sequence_Movie APL0 bypass (1 site) */
    {0x03906f0cu, 8, {0x01,0x3b,0x04,0x2b,0x1a,0xd8,0xe6,0x4b}, {0x00,0x2b,0x1b,0xd0,0x01,0x23,0x17,0xe0}},

    /* IMOLA encoder input_image_chroma = 1 (1 site) */
    {0x03682d2eu, 2, {0x00,0x23}, {0x01,0x23}},

    /* IMOLA encoder InputBufferWidth *= 2 when input_image_compress == 0 (1 site) */
    {0x039d6d3cu, 26,
     {0x84,0xf8,0x20,0x60,0x84,0xf8,0x21,0x60,0xe3,0x61,0x02,0x23,0x84,0xf8,0x22,0x60,0x84,0xf8,0x23,0x30,0xd5,0xf8,0xb0,0x77,0x00,0x2f},
     {0x26,0x62,0xd5,0xf8,0xb0,0x77,0x00,0x2f,0x08,0xbf,0x5b,0x00,0xe3,0x61,0x02,0x23,0x84,0xf8,0x23,0x30,0x00,0x2f,0x00,0xbf,0x00,0xbf}},
};

struct hc_bss_state {
    uint32_t magic;
    uint32_t active;
    uint32_t apply_count;
    uint32_t last_written;
    uint32_t last_unchanged;
    uint32_t last_error_code; /* 0 ok, 1 open, 2 oril_hdr, 3 preflight, 5 write (rolled back), 6 write+rollback */
    uint32_t last_error_idx;
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define HC_BSS ((struct hc_bss_state *)__smod_bss)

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

typedef struct {
    char b[192];
    int  n;
} lbuf_t;

static void lb_ch(lbuf_t *l, char c) {
    if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c;
}

static void lb_str(lbuf_t *l, const char *s) {
    while (*s) lb_ch(l, *s++);
}

static void lb_hex(lbuf_t *l, uint32_t v) {
    for (int i = 28; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xfu;
        lb_ch(l, (char)(d < 10 ? ('0' + d) : ('a' + d - 10)));
    }
}

static void lb_flush(lbuf_t *l) {
    long fd = sc3(5 /* SYS_open */, (long)"/tmp_bt/mods/hd_comp0.log",
                  0x441 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (fd >= 0) {
        sc3(4 /* SYS_write */, fd, (long)l->b, l->n);
        sc3(6 /* SYS_close */, fd, 0, 0);
    }
}

static void *map_page(long fd, uint32_t pa, int rw) {
    long prot = rw ? 3 /* PROT_READ|PROT_WRITE */ : 1 /* PROT_READ */;
    long ret = sc6(192 /* SYS_mmap2 */, 0, 4096, prot, 1 /* MAP_SHARED */, fd,
                   (long)(pa >> 12));
    if ((unsigned long)ret >= 0xfffff000UL) return (void *)0;
    return (void *)ret;
}

static int bytes_eq(const volatile uint8_t *a, const uint8_t *b, uint8_t len) {
    for (uint8_t i = 0; i < len; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static int check_oril(long fd) {
    const volatile uint32_t *hdr = (const volatile uint32_t *)map_page(fd, AVCAM_PHYS_BASE, 0);
    if (!hdr) return 0;
    int ok = (hdr[0] == ORIL_MAGIC_0 &&
              hdr[1] == ORIL_MAGIC_1 &&
              hdr[2] == ORIL_VERSION &&
              hdr[0xB8u / 4u] == ORIL_DATA_VA_EXP &&
              hdr[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
    sc3(91 /* SYS_munmap */, (long)hdr, 4096, 0);
    return ok;
}

static int site_write(long fd, const hc_site_t *s, const uint8_t *want) {
    uint32_t page_pa = s->pa & ~0xfffu;
    uint32_t off = s->pa & 0xfffu;
    if (off + s->len > 4096u) return -1;
    volatile uint8_t *map = (volatile uint8_t *)map_page(fd, page_pa, 1);
    if (!map) return -1;
    volatile uint8_t *p = map + off;
    if (bytes_eq(p, want, s->len)) {
        sc3(91 /* SYS_munmap */, (long)map, 4096, 0);
        return 0;
    }
    for (uint8_t i = 0; i < s->len; i++) {
        p[i] = want[i];
    }
    __sync_synchronize();
    int ok = bytes_eq(p, want, s->len);
    sc3(91 /* SYS_munmap */, (long)map, 4096, 0);
    return ok ? 1 : -1;
}

static int hc_apply(int enable) {
    lbuf_t l;
    l.n = 0;
    lb_str(&l, enable ? "hc_on: " : "hc_off: ");

    if (HC_BSS->magic != HC_STATE_MAGIC) {
        HC_BSS->magic = HC_STATE_MAGIC;
        HC_BSS->active = 0;
        HC_BSS->apply_count = 0;
    }

    long fd = sc3(5 /* SYS_open */, (long)"/dev/mem",
                  2 /* O_RDWR */ | 0x101000 /* O_SYNC */, 0);
    if (fd < 0) {
        HC_BSS->last_error_code = 1;
        HC_BSS->last_error_idx = 0;
        lb_str(&l, "open_err\n");
        lb_flush(&l);
        return -1;
    }

    if (!check_oril(fd)) {
        HC_BSS->last_error_code = 2;
        HC_BSS->last_error_idx = 0;
        sc3(6 /* SYS_close */, fd, 0, 0);
        lb_str(&l, "oril_err\n");
        lb_flush(&l);
        return -1;
    }

    /* Preflight: every site must match stock or patched before any write */
    for (uint32_t i = 0; i < NUM_SITES; i++) {
        const hc_site_t *s = &SITES[i];
        uint32_t off = s->pa & 0xfffu;
        const volatile uint8_t *map = (const volatile uint8_t *)map_page(fd, s->pa & ~0xfffu, 0);
        if (!map || off + s->len > 4096u) {
            if (map) sc3(91, (long)map, 4096, 0);
            HC_BSS->last_error_code = 3;
            HC_BSS->last_error_idx = i;
            sc3(6, fd, 0, 0);
            lb_str(&l, "preflight_map_err i=");
            lb_hex(&l, i);
            lb_ch(&l, '\n');
            lb_flush(&l);
            return -1;
        }
        int match = bytes_eq(map + off, s->stock, s->len) ||
                    bytes_eq(map + off, s->patched, s->len);
        sc3(91 /* SYS_munmap */, (long)map, 4096, 0);
        if (!match) {
            HC_BSS->last_error_code = 3;
            HC_BSS->last_error_idx = i;
            sc3(6, fd, 0, 0);
            lb_str(&l, "preflight_mismatch i=");
            lb_hex(&l, i);
            lb_ch(&l, '\n');
            lb_flush(&l);
            return -1;
        }
    }

    uint32_t written = 0, unchanged = 0;
    for (uint32_t i = 0; i < NUM_SITES; i++) {
        const hc_site_t *s = &SITES[i];
        int r = site_write(fd, s, enable ? s->patched : s->stock);
        if (r < 0) {
            int rb_err = 0;
            for (uint32_t j = 0; j < i; j++) {
                if (site_write(fd, &SITES[j], SITES[j].stock) < 0) rb_err = 1;
            }
            HC_BSS->last_error_code = rb_err ? 6u : 5u;
            HC_BSS->last_error_idx = i;
            HC_BSS->active = 0;
            sc3(6, fd, 0, 0);
            lb_str(&l, rb_err ? "write_rb_err i=" : "write_err i=");
            lb_hex(&l, i);
            lb_ch(&l, '\n');
            lb_flush(&l);
            return -1;
        }
        if (r == 1) written++;
        else unchanged++;
    }

    sc3(6 /* SYS_close */, fd, 0, 0);
    HC_BSS->active = enable ? 1u : 0u;
    HC_BSS->apply_count++;
    HC_BSS->last_written = written;
    HC_BSS->last_unchanged = unchanged;
    HC_BSS->last_error_code = 0;
    HC_BSS->last_error_idx = 0;

    lb_str(&l, "ok w=");
    lb_hex(&l, written);
    lb_str(&l, " u=");
    lb_hex(&l, unchanged);
    lb_ch(&l, '\n');
    lb_flush(&l);
    return 0;
}

__attribute__((visibility("default"))) int hc_on(void) {
    return hc_apply(1);
}

__attribute__((visibility("default"))) int hc_off(void) {
    return hc_apply(0);
}
