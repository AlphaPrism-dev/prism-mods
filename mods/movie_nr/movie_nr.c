/* Movie NR (SMOD v2, ON/OFF + two options) -- ILCE-6400 FW 2.00 public updater (8.2.5.7)
 *
 * RAM-only switches for the two YC noise-reduction blocks that Sony's per-frame video sequence
 * computes from one tuning working copy (GOT slot VA 0x645A6B04 -> VA 0x64338B70, filled at boot
 * from Backup property 0x3002E, 12,544 B):
 *
 * Option "Movie NR" (default Off) -- block 1, CAMNRMOV::job_YC_CalcParam 0x6397EB20 ->
 *   NR::CalcOnOff 0x6397CA18: for ApiIdx 2/4/7 it copies the six on/off bytes 0..5 of the working
 *   copy (stock 01 01 01 01 01 00). Off writes 0 to them (Sony's CamNrMov mode 1 state).
 * Option "2nd NR block" (default Stock) -- block 2, CAMNRSTL::job_YC_CalcParam 0x63977E7C ->
 *   on/off 0x63975820 (ApiIdx 1/2): six switches copied from working copy +0xA60..+0xA65 (stock
 *   01 01 01 01 01 00; +0xA64 = "pbxh_on", +0xA65 = "pbxh_null" per Sony's SetNrOnOff log text)
 *   and six gain gates comparing the query (param +0x5E) with halfword tables indexed by the bank
 *   (param +0x5C): +0x1B00 (q < t), +0x1B10 (q < t), +0x1B20, +0x1B30, +0x1B40, +0x2FA0 (q >= t).
 *   Off writes 0 to the six switches, 0 to the two "q < t" tables and 0xFFFF to the four "q >= t"
 *   tables (8 banks each), so all twelve outputs are 0: the state Sony's own CamNrOnOff == 1 path
 *   writes (0x63977F54). The hardware "set" path (0x63975B98 -> SetNrOnOff 0x63975A4C) then
 *   publishes enables 00 00 00 00 01 00, as for Sony's own off state.
 *
 * The working copy is a CamShadow buffer: CamShadow keeps a pointer to it at 0x64542568 (pointer
 * table 0x64542360, index 130; id tables 0x64541DF4 / 0x645420A4 give 0x3002E NTSC / 0x300D7 PAL)
 * and copies it BACK into Backup on CamShadowWriteBackup(0x3002E or 0) (adjust command 0x0404/0xE2
 * G_SAVE_CAMSHDOW_TO_BKDATA) and on CamShadowFinalize (av-cam teardown task 8). A save while a
 * block is off would store it in Backup, so it would survive a power cycle.
 * So, while ON, that CamShadow pointer is pointed at the property's own live copy in Backup RAM
 * (VA = PA 0x02E80000 + 0x36448 NTSC / 0x4ADD4 PAL + 0x60000000): a CamShadow save then copies
 * Backup onto itself, and a CamShadow load copies Backup onto itself. The NR code keeps reading the
 * working copy through its GOT slot, so the switches stay off. Both blocks sit in the same
 * property, so the one redirect covers both.
 *
 * ON : checks the CamShadow id/pointer slot and that the working copy equals the Backup live copy
 *      (all 12,544 B, Backup RAM is only read), points the CamShadow slot at the live copy, saves
 *      every word it may write (2 + 26 words), then writes the state the options ask for.
 * Option change while ON: writes the new state from the saved words (no new save).
 * OFF: writes every saved word back, then points the CamShadow slot back at the working copy.
 * Backup RAM is mapped read-only and never written by the mod.
 *
 * Safety: ORIL build header, GOT slot value, every on/off byte of a block must be 0 or 1 before
 * that block is switched off (fail-closed: block 1 refuses ON, block 2 stays stock), read-back of
 * each write, rollback to the saved words on a write error.
 * Log: /tmp_bt/mods/movie_nr.log
 */
#include <stdint.h>

#define NR_STATE_MAGIC      0x524E564Du /* "MVNR" */
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u
#define ORIL_DATA_VA_EXP    0x644D3380u /* 8.2.5.7 av-cam.bin 90d515cf... */
#define ORIL_DATA_SZ_EXP    0x000CEE64u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x045A6B04u /* GOT slot read by NR::CalcOnOff (GOT base + 0x4920) */
#endif
#define NR_WORK_VA          0x64338B70u /* expected slot value */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL) words inside the working copy */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        24u         /* 6 tables x 8 halfwords */
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
#define S2_THR_LT_TABLES    2u          /* the first two are "q < t" gates: off = 0; the rest "q >= t": off = 0xFFFF */

/* CamShadow (av-cam 0x638F0A10..0x638F1C00): index 130 of its id and pointer tables */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x04542568u /* pointer table 0x64542360 + 130*4 */
#endif
#define CS_ID_NTSC_PA       0x04541FFCu /* id table 0x64541DF4 + 130*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x045422ACu /* id table 0x645420A4 + 130*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x0448FBB4u /* byte 0: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (Backup.bin layout) */
#define BK_LIVE_NTSC_OFF    0x00036448u /* live data of 0x3002E */
#define BK_LIVE_PAL_OFF     0x0004ADD4u /* live data of 0x300D7 */

struct nr_bss_state {
    uint32_t magic;
    uint32_t active;
    uint32_t saved0;          /* stock bytes 0..3 */
    uint32_t saved4;          /* stock bytes 4..7 */
    uint32_t apply_count;
    uint32_t last_error_code; /* 0 ok, 1 open, 2 oril_hdr, 3 got, 4 preflight, 5 write (rolled back), 6 write+rollback, 7 nothing saved,
                                 8 cs_tab (CamShadow id/pointer slot), 9 cs_sync (working copy != Backup), 10 cs_pal, 11 cs_ptr (OFF: slot moved) */
    uint32_t cs_live_va;      /* 0 = CamShadow slot not redirected; else the Backup live-copy VA written there */
    uint32_t reserved;
    uint32_t s2_sw0;          /* block 2: stock +0xA60..+0xA63 */
    uint32_t s2_sw4;          /* block 2: stock +0xA64..+0xA67 */
    uint32_t s2_thr[S2_THR_WORDS]; /* block 2: stock gate tables */
    uint32_t s2_pad;
    uint8_t  opt[4];          /* submenu values (offset 140): [0] Movie NR 0 Off / 1 Stock, [1] 2nd NR block 0 Stock / 1 Off */
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define NR_BSS ((struct nr_bss_state *)__smod_bss)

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
    char b[200];
    int  n;
} lbuf_t;

static void lb_ch(lbuf_t *l, char c) {
    if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c;
}

static void lb_str(lbuf_t *l, const char *s) {
    while (*s) lb_ch(l, *s++);
}

static void lb_hex(lbuf_t *l, uint32_t v) {
    for (int sh = 28; sh >= 0; sh -= 4) {
        uint32_t nib = (v >> sh) & 0xfu;
        lb_ch(l, (char)(nib < 10u ? ('0' + nib) : ('a' + nib - 10u)));
    }
}

static void lb_flush(const lbuf_t *l) {
    long fd = sc3(5 /* open */, (long)"/tmp_bt/mods/movie_nr.log", 01 | 0100 | 02000, 0644);
    if (fd >= 0) {
        sc3(4 /* write */, fd, (long)l->b, (long)l->n);
        sc3(6 /* close */, fd, 0, 0);
    }
}

static int phys_read_u32(long mem_fd, uint32_t pa, uint32_t *out) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, mem_fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    *out = *(const volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    sc3(91 /* munmap */, page, 4096, 0);
    return 0;
}

static int phys_write_u32(long mem_fd, uint32_t pa, uint32_t want) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 3, 1, mem_fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    volatile uint32_t *p = (volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    int rc = 0;
    if (*p != want) {
        *p = want;
        __asm__ volatile("dsb sy" ::: "memory");
        if (*p != want) rc = -1;
    }
    sc3(91 /* munmap */, page, 4096, 0);
    return rc;
}

/* 0 when the n bytes at pa_a and pa_b are equal (both word aligned); both mapped read-only, a page at a time */
static int phys_equal(long mem_fd, uint32_t pa_a, uint32_t pa_b, uint32_t n) {
    long pg_a = -1, pg_b = -1;
    uint32_t cur_a = 0xFFFFFFFFu, cur_b = 0xFFFFFFFFu;
    int rc = 0;
    if (((pa_a | pa_b | n) & 3u) != 0u) return -1;
    for (uint32_t i = 0; i < n && rc == 0; i += 4u) {
        uint32_t a = pa_a + i, b = pa_b + i;
        if ((a >> 12) != cur_a) {
            if (pg_a >= 0 || pg_a < -4095) sc3(91 /* munmap */, pg_a, 4096, 0);
            pg_a = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1, mem_fd, (long)(a >> 12));
            if (pg_a < 0 && pg_a > -4096) { rc = -1; pg_a = -1; break; }
            cur_a = a >> 12;
        }
        if ((b >> 12) != cur_b) {
            if (pg_b >= 0 || pg_b < -4095) sc3(91 /* munmap */, pg_b, 4096, 0);
            pg_b = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1, mem_fd, (long)(b >> 12));
            if (pg_b < 0 && pg_b > -4096) { rc = -1; pg_b = -1; break; }
            cur_b = b >> 12;
        }
        if (*(const volatile uint32_t *)((uint32_t)pg_a + (a & 0xfffu)) !=
            *(const volatile uint32_t *)((uint32_t)pg_b + (b & 0xfffu))) rc = 1;
    }
    if (pg_a >= 0 || pg_a < -4095) sc3(91 /* munmap */, pg_a, 4096, 0);
    if (pg_b >= 0 || pg_b < -4095) sc3(91 /* munmap */, pg_b, 4096, 0);
    return rc;
}

/* CamShadow preflight for ON: returns 0 and the Backup live-copy VA, or an error code (8/9/10) */
static uint32_t cs_preflight(long mem_fd, uint32_t *live_va) {
    uint32_t pal = 0, id = 0, ptr = 0;
    if (phys_read_u32(mem_fd, CS_IS_PAL_PA, &pal) != 0 || (pal & 0xFFu) > 1u) return 10u;
    pal &= 0xFFu;
    if (phys_read_u32(mem_fd, pal ? CS_ID_PAL_PA : CS_ID_NTSC_PA, &id) != 0 ||
        id != (pal ? CS_ID_PAL : CS_ID_NTSC)) return 8u;
    if (phys_read_u32(mem_fd, CS_PTR_NR_PA, &ptr) != 0 || ptr != NR_WORK_VA) return 8u;
    uint32_t live_pa = BK_RAM_PA + (pal ? BK_LIVE_PAL_OFF : BK_LIVE_NTSC_OFF);
    if (phys_equal(mem_fd, NR_WORK_VA - VA2PA, live_pa, NR_WORK_LEN) != 0) return 9u;
    *live_va = live_pa + VA2PA;
    return 0u;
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

/* every byte of the six on/off switches is 0 or 1 */
static int flags_ok(uint32_t w0, uint32_t w4) {
    if ((w0 & 0xFEFEFEFEu) != 0u) return 0;
    if ((w4 & 0x0000FEFEu) != 0u) return 0;
    return 1;
}

/* the words the mod may write, in a fixed order: [0..1] block 1, [2..3] block 2 switches, [4..27] gate tables */
#define NW (4u + S2_THR_WORDS)
static uint32_t word_pa(uint32_t work_pa, uint32_t k) {
    if (k < 2u) return work_pa + 4u * k;
    if (k < 4u) return work_pa + S2_SW_OFF + 4u * (k - 2u);
    k -= 4u;
    return work_pa + s2_thr_off[k / 4u] + 4u * (k % 4u);
}

static uint32_t saved_word(const struct nr_bss_state *s, uint32_t k) {
    if (k == 0u) return s->saved0;
    if (k == 1u) return s->saved4;
    if (k == 2u) return s->s2_sw0;
    if (k == 3u) return s->s2_sw4;
    return s->s2_thr[k - 4u];
}

static void save_word(struct nr_bss_state *s, uint32_t k, uint32_t v) {
    if (k == 0u) s->saved0 = v;
    else if (k == 1u) s->saved4 = v;
    else if (k == 2u) s->s2_sw0 = v;
    else if (k == 3u) s->s2_sw4 = v;
    else s->s2_thr[k - 4u] = v;
}

static uint32_t want_word(const struct nr_bss_state *s, uint32_t k, int mov_off, int stl_off) {
    if (k < 2u) {
        if (!mov_off) return saved_word(s, k);
        return k == 0u ? 0u : (s->saved4 & 0xFFFF0000u);
    }
    if (!stl_off) return saved_word(s, k);
    if (k == 2u) return 0u;
    if (k == 3u) return s->s2_sw4 & 0xFFFF0000u;
    return ((k - 4u) / 4u) < S2_THR_LT_TABLES ? 0u : 0xFFFFFFFFu;
}

static void nr_apply(int enable, int reason) {
    struct nr_bss_state *s = NR_BSS;
    if (s->magic != NR_STATE_MAGIC) {
        uint8_t o0 = s->opt[0], o1 = s->opt[1];
        volatile uint32_t *w = (volatile uint32_t *)s;
        for (uint32_t i = 0; i < sizeof(*s) / 4u; i++) w[i] = 0u;
        s->magic = NR_STATE_MAGIC;
        s->opt[0] = o0;
        s->opt[1] = o1;
    }
    int mov_off = s->opt[0] != 1u;   /* 0 = Off (default), 1 = Stock; anything else = Off */
    int stl_off = s->opt[1] == 1u;   /* 0 = Stock (default), 1 = Off; anything else = Stock */
    lbuf_t l;
    l.n = 0;
    lb_str(&l, enable ? "NR_ON rsn=" : "NR_OFF rsn=");
    lb_ch(&l, (char)('0' + (reason & 7)));
    lb_str(&l, " mov=");
    lb_ch(&l, enable && mov_off ? 'o' : 's');
    lb_str(&l, " stl=");

    long fd = sc3(5 /* open */, (long)"/dev/mem", 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        s->last_error_code = 1u;
        lb_str(&l, "- err=open\n");
        lb_flush(&l);
        return;
    }
    uint32_t got = 0, w0 = 0, w4 = 0;
    uint32_t code = 0u;
    const uint32_t work_pa = NR_WORK_VA - VA2PA;
    if (check_oril_identity(fd) != 0) {
        code = 2u;
    } else if (phys_read_u32(fd, NR_GOT_SLOT_PA, &got) != 0 || got != NR_WORK_VA) {
        code = 3u;
    } else if (phys_read_u32(fd, work_pa, &w0) != 0 || phys_read_u32(fd, work_pa + 4u, &w4) != 0 ||
               (!s->active && !flags_ok(w0, w4))) {
        code = 4u;
    }
    if (code) {
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = code;
        lb_str(&l, "- cur=");
        lb_hex(&l, w0);
        lb_ch(&l, '/');
        lb_hex(&l, w4);
        lb_str(&l, code == 2u ? " err=oril_hdr\n" : code == 3u ? " err=got\n" : " err=preflight\n");
        lb_flush(&l);
        return;
    }

    if (enable) {
        if (!s->active) {
            /* Before any write: point CamShadow's slot at the Backup live copy, so that a CamShadow
             * save or load while ON cannot carry a cleared switch into Backup. */
            uint32_t live_va = 0u;
            uint32_t cs = s->cs_live_va ? 0u : cs_preflight(fd, &live_va);
            if (cs) {
                sc3(6 /* close */, fd, 0, 0);
                s->last_error_code = cs;
                lb_str(&l, cs == 8u ? "- err=cs_tab\n" : cs == 9u ? "- err=cs_sync\n" : "- err=cs_pal\n");
                lb_flush(&l);
                return;
            }
            /* save every word the options may write (unit values, not assumed) */
            for (uint32_t k = 0; k < NW; k++) {
                uint32_t v = 0;
                if (phys_read_u32(fd, word_pa(work_pa, k), &v) != 0) {
                    sc3(6 /* close */, fd, 0, 0);
                    s->last_error_code = 4u;
                    lb_str(&l, "- err=save\n");
                    lb_flush(&l);
                    return;
                }
                save_word(s, k, v);
            }
            if (!s->cs_live_va) {
                if (phys_write_u32(fd, CS_PTR_NR_PA, live_va) != 0) {
                    phys_write_u32(fd, CS_PTR_NR_PA, NR_WORK_VA);
                    sc3(6 /* close */, fd, 0, 0);
                    s->last_error_code = 5u;
                    lb_str(&l, "- err=cs_write\n");
                    lb_flush(&l);
                    return;
                }
                s->cs_live_va = live_va;
            }
        }
        /* block 2 is switched off only if its saved switches are plain 0/1 bytes */
        if (stl_off && !flags_ok(s->s2_sw0, s->s2_sw4)) stl_off = -1;
    } else if (!s->active) {
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = 0u;
        lb_str(&l, "- st=ok w=0 (not active)\n");
        lb_flush(&l);
        return;
    }
    lb_ch(&l, !enable ? 's' : stl_off == 1 ? 'o' : stl_off < 0 ? 'x' : 's');
    if (stl_off < 0) stl_off = 0;

    int err = 0;
    uint32_t written = 0;
    for (uint32_t k = 0; k < NW && !err; k++) {
        uint32_t want = enable ? want_word(s, k, mov_off, stl_off) : saved_word(s, k);
        uint32_t cur = 0;
        if (phys_read_u32(fd, word_pa(work_pa, k), &cur) != 0) { err = 1; break; }
        if (cur != want) {
            written++;
            if (phys_write_u32(fd, word_pa(work_pa, k), want) != 0) err = 1;
        }
    }
    int rb_err = 0;
    if (err) {
        for (uint32_t k = 0; k < NW; k++)
            if (phys_write_u32(fd, word_pa(work_pa, k), saved_word(s, k)) != 0) rb_err = 1;
    }
    /* OFF (switches restored), or a failed ON (rolled back): give CamShadow its working copy back */
    uint32_t cs_err = 0u;
    if ((!enable || err) && s->cs_live_va && !rb_err) {
        uint32_t ptr = 0;
        if (phys_read_u32(fd, CS_PTR_NR_PA, &ptr) != 0 || ptr != s->cs_live_va) {
            cs_err = 11u; /* slot no longer ours: leave it */
        } else if (phys_write_u32(fd, CS_PTR_NR_PA, NR_WORK_VA) != 0) {
            cs_err = 5u;
        } else {
            s->cs_live_va = 0u;
        }
    }
    uint32_t n0 = 0, n4 = 0, a0 = 0, a4 = 0;
    phys_read_u32(fd, work_pa, &n0);
    phys_read_u32(fd, work_pa + 4u, &n4);
    phys_read_u32(fd, work_pa + S2_SW_OFF, &a0);
    phys_read_u32(fd, work_pa + S2_SW_OFF + 4u, &a4);
    sc3(6 /* close */, fd, 0, 0);

    s->apply_count++;
    if (!err) {
        s->active = enable ? 1u : 0u;
        s->last_error_code = cs_err;
        lb_str(&l, cs_err == 11u ? " st=ok cs_err=moved" : cs_err ? " st=ok cs_err=write" : " st=ok");
    } else {
        s->active = 0u;
        s->last_error_code = rb_err ? 6u : 5u;
        lb_str(&l, rb_err ? " st=write_err rb=fail" : " st=write_err rb=ok");
    }
    lb_str(&l, " w=");
    lb_hex(&l, written);
    lb_str(&l, " saved=");
    lb_hex(&l, s->saved0);
    lb_ch(&l, '/');
    lb_hex(&l, s->saved4);
    lb_str(&l, " now=");
    lb_hex(&l, n0);
    lb_ch(&l, '/');
    lb_hex(&l, n4);
    lb_str(&l, " a60=");
    lb_hex(&l, a0);
    lb_ch(&l, '/');
    lb_hex(&l, a4);
    lb_str(&l, " cs=");
    lb_hex(&l, s->cs_live_va ? s->cs_live_va : NR_WORK_VA);
    lb_ch(&l, '\n');
    lb_flush(&l);
}

__attribute__((visibility("default"))) void nr_on(int reason) {
    nr_apply(1, reason);
}

__attribute__((visibility("default"))) void nr_off(int reason) {
    nr_apply(0, reason);
}

__attribute__((visibility("default"))) void nr_cfg(int reason) {
    if (NR_BSS->magic == NR_STATE_MAGIC && NR_BSS->active) nr_apply(1, reason);
}
