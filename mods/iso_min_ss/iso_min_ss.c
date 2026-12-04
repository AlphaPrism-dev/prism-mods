/* ISO AUTO Min. SS (SMOD v2) -- Sony ZV-E10 FW 2.02/2.03
 *
 * Ports ILCE-6400's ISO AUTO Minimum Shutter Speed setting to the ZV-E10.
 * ZV-E10's av-cam.bin already contains CheckSetIsoAutoMinShutSpeed (ID 0x4104,
 * writer 0x63c1bb60, AE consumer 0x63bd3fdc), reading:
 *   mode  @ VA 0x6448e734 (PA 0x0448e734, u32): 0 = Manual (numer/denom), != 0 = Auto
 *   denom @ VA 0x6448e738 (PA 0x0448e738, u32): shutter denominator (250 for 1/250s)
 *   numer @ VA 0x6448e73c (PA 0x0448e73c, u16): shutter numerator (1)
 *
 * Log: /tmp_bt/mods/iso_min_ss.log
 */
#include <stdint.h>

#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ORIL_DATA_SZ_EXP    0x000D7A20u

#define MINSS_MODE_PA       0x0448E734u /* u32 */
#define MINSS_DENOM_PA      0x0448E738u /* u32 */
#define MINSS_NUMER_PA      0x0448E73Cu /* u16 (low 16 bits) */
#define MINSS_DEFAULT_DENOM 250u        /* 1/250s */

#define ST_MAGIC            0x53534D49u /* "IMSS" */

struct st {
    uint32_t magic;
    uint32_t active;
    uint32_t saved_valid;
    uint32_t saved_mode;
    uint32_t saved_denom;
    uint16_t saved_numer;
    uint16_t pad;
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((struct st *)__smod_bss)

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

struct lb {
    char buf[160];
    uint32_t n;
};

static void lb_ch(struct lb *l, char c) {
    if (l->n < sizeof(l->buf)) l->buf[l->n++] = c;
}

static void lb_str(struct lb *l, const char *s) {
    while (*s) lb_ch(l, *s++);
}

static void lb_hex(struct lb *l, uint32_t v) {
    for (int i = 28; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xfu;
        lb_ch(l, (char)(d < 10u ? ('0' + d) : ('a' + d - 10u)));
    }
}

static void lb_flush(struct lb *l) {
    char p[32];
    const char *src = "/tmp_bt/mods/iso_min_ss.log";
    uint32_t i = 0;
    while (src[i]) { p[i] = src[i]; i++; }
    p[i] = '\0';
    long fd = sc3(5 /* open */, (long)p, 0x441 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (fd >= 0) {
        sc3(4 /* write */, fd, (long)l->buf, (long)l->n);
        sc3(6 /* close */, fd, 0, 0);
    }
}

static volatile uint8_t *map_page(long fd, uint32_t pa, int prot) {
    long r = sc6(192 /* mmap2 */, 0, 4096, prot, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    if (r < 0 && r >= -4095) return (volatile uint8_t *)0;
    return (volatile uint8_t *)r;
}

static void apply(int enable, int reason) {
    struct st *s = ST;
    if (s->magic != ST_MAGIC) {
        s->magic = ST_MAGIC;
        s->active = 0u;
        s->saved_valid = 0u;
    }

    struct lb l;
    l.n = 0;
    lb_str(&l, enable ? "on r=" : "off r=");
    lb_hex(&l, (uint32_t)reason);

    char dev[16];
    const char *d = "/dev/mem";
    uint32_t di = 0;
    while (d[di]) { dev[di] = d[di]; di++; }
    dev[di] = '\0';

    long fd = sc3(5 /* open */, (long)dev, 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        lb_str(&l, " err=open\n");
        lb_flush(&l);
        return;
    }

    volatile uint8_t *hdr_pg = map_page(fd, AVCAM_PHYS_BASE, 1 /* PROT_READ */);
    int hdr_ok = 0;
    if (hdr_pg) {
        volatile const uint32_t *h = (volatile const uint32_t *)(hdr_pg + (AVCAM_PHYS_BASE & 0xfffu));
        hdr_ok = (h[0] == ORIL_MAGIC_0 && h[1] == ORIL_MAGIC_1 &&
                  h[2] == ORIL_VERSION &&
                  h[0xB8u / 4u] == ORIL_DATA_VA_EXP &&
                  h[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
        sc3(91 /* munmap */, (long)hdr_pg, 4096, 0);
    }
    if (!hdr_ok) {
        sc3(6 /* close */, fd, 0, 0);
        lb_str(&l, " err=oril\n");
        lb_flush(&l);
        return;
    }

    volatile uint8_t *pg = map_page(fd, MINSS_MODE_PA, 3 /* PROT_READ|PROT_WRITE */);
    if (!pg) {
        sc3(6 /* close */, fd, 0, 0);
        lb_str(&l, " err=map\n");
        lb_flush(&l);
        return;
    }

    volatile uint32_t *p_mode  = (volatile uint32_t *)(pg + (MINSS_MODE_PA  & 0xfffu));
    volatile uint32_t *p_denom = (volatile uint32_t *)(pg + (MINSS_DENOM_PA & 0xfffu));
    volatile uint32_t *p_numer = (volatile uint32_t *)(pg + (MINSS_NUMER_PA & 0xfffu));

    if (!s->saved_valid) {
        s->saved_mode = *p_mode;
        s->saved_denom = *p_denom;
        s->saved_numer = (uint16_t)(*p_numer & 0xffffu);
        s->saved_valid = 1u;
    }

    if (enable) {
        *p_mode = 0u; /* 0 = Manual exact numer/denom */
        *p_denom = MINSS_DEFAULT_DENOM;
        *p_numer = (*p_numer & 0xffff0000u) | 1u;
        __asm__ volatile("dsb sy" ::: "memory");
        s->active = 1u;
        lb_str(&l, " denom=");
        lb_hex(&l, *p_denom);
    } else {
        if (s->saved_valid) {
            *p_mode = s->saved_mode;
            *p_denom = s->saved_denom;
            *p_numer = (*p_numer & 0xffff0000u) | (uint32_t)s->saved_numer;
            __asm__ volatile("dsb sy" ::: "memory");
        }
        s->active = 0u;
        lb_str(&l, " restored");
    }

    lb_str(&l, " m=");
    lb_hex(&l, *p_mode);
    lb_ch(&l, '\n');
    lb_flush(&l);

    sc3(91 /* munmap */, (long)pg, 4096, 0);
    sc3(6 /* close */, fd, 0, 0);
}

__attribute__((visibility("default"))) void min_ss_on(int reason) { apply(1, reason); }
__attribute__((visibility("default"))) void min_ss_off(int reason) { apply(0, reason); }
