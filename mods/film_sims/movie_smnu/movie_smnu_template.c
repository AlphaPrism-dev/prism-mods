/* Hookless SMNU dual-mode MovieFilmSims SMOD v2 template for ILCE-6400 (8.2.5.7).
 *
 * Runs purely from MENU -> Mods -> MovieFilmSims > (SMOD_V2_FLAG_SUBMENU, 0 hooks, 0 relocs):
 *   - Row 1 (loader): Enable: ON / OFF
 *   - Submenu rows (sub_vals[0..3] at __smod_bss + 0):
 *       [0] Mode         : S-Log3 (PP8) / Standard (PP Off)
 *       [1] Fuji Classic : Classic Chrome / Classic Neg / Velvia / Astia / Pro Negative
 *       [2] Fuji Modern  : --- / ETERNA / Eterna Bleach / Reala Ace / Nostalgic Neg
 *       [3] Film & B&W   : --- / Acros / Portra 400 / Gold 200 / Vision3 800T
 *
 * Mode 0 (S-Log3 PP8, default) restores Standard tables if dirty and writes Record-31 EC,
 * composed B8, RefAdr[0], and MOV/MON LutMode. Mode 1 (Standard PP Off) restores S-Log3 tables
 * if dirty and writes EC_REC28, FC, A0/A1/B2, RefAdr[0], and MOV/MON LutMode.
 * Switching modes or turning OFF cleanly restores outgoing tables.
 */
#include <stdint.h>
#include "movie_smnu_payload.h"

#define PA_MIN      0x035C6000u
#define PA_MAX      0x05000000u
#define ORIL_BASE   0x035C6000u
#define ORIL_OFF_B8 0xB8u
#define ORIL_OFF_BC 0xBCu

struct movie_smnu_state {
    uint8_t sub_vals[4];       /* Written by MLV2 sync_sub_config() at __smod_bss + 0 */
    uint8_t prev_vals[4];      /* Last seen sub_vals to detect which look row was tapped */
    uint8_t active_look;       /* Currently applied look index (0..n_looks-1) */
    uint8_t active_mode;       /* 0 = S-Log3 (PP8), 1 = Standard (PP Off) */
    uint8_t active_group;      /* Last selected group (0..2), preserved when Mode toggles */
    uint8_t armed;             /* 1 while ON and tables are applied */
    uint8_t dirty_std;         /* 1 if Standard tables were modified */
    uint8_t dirty_slog3;       /* 1 if S-Log3 tables were modified */
    uint8_t cc_stock_b0;       /* Captured live MOV/MON LutMode byte at +0x150 */
    uint8_t cc_stock_b2;       /* Captured live MOV/MON LutMode byte at +0x152 */
    uint8_t cc_stock_valid;
    uint8_t _pad[15];
};
_Static_assert(sizeof(struct movie_smnu_state) == 32, "loader reserves 32 bytes of bss");

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
__attribute__((section(".rodata.movie_payload"), used, aligned(4)))
static const struct movie_smnu_payload movie_payload = { MOVIE_SMNU_PAYLOAD_MAGIC };
#pragma GCC diagnostic pop

#define MP ((const volatile struct movie_smnu_payload *)&movie_payload)

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define MS ((volatile struct movie_smnu_state *)__smod_bss)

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

static int pa_in_range(uint32_t pa) {
    return pa >= PA_MIN && pa < PA_MAX;
}

static void log_line(const char *tag, uint32_t v) {
    char path[64];
    int pi = 0;
    for (; pi < 63 && MP->log_path[pi]; pi++) path[pi] = MP->log_path[pi];
    path[pi] = '\0';
    if (!path[0]) return;
    char buf[48];
    int n = 0;
    while (tag[n] && n < 24) {
        buf[n] = tag[n];
        n++;
    }
    buf[n++] = ' ';
    for (int s = 28; s >= 0; s -= 4) {
        unsigned d = (v >> s) & 0xfu;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    buf[n++] = '\n';
    int fd = (int)sc3(5, (long)path, 0x441, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)buf, n);
        sc3(6, fd, 0, 0);
    }
}

static void write_table(int fd, uint32_t pa, int count, int elem, const volatile void *src) {
    uint32_t total = (uint32_t)count * (uint32_t)elem;
    if (!total || !pa_in_range(pa) || total > PA_MAX - pa) return;
    uint32_t off = pa & 0xfffu;
    uint32_t first = 4096u - off;
    if (first > total) first = total;
    long m0 = sc6(192, 0, 4096, 3, 1, fd, (long)(pa >> 12));
    if (m0 < 0 && m0 > -4096) return;
    long m1 = 0;
    if (first < total) {
        m1 = sc6(192, 0, 4096, 3, 1, fd, (long)((pa >> 12) + 1u));
        if (m1 < 0 && m1 > -4096) {
            sc3(91, m0, 4096, 0);
            return;
        }
    }
    if (elem == 4 && (off & 3u) == 0u && (first & 3u) == 0u) {
        const volatile uint32_t *s32 = (const volatile uint32_t *)src;
        volatile uint32_t *d0 = (volatile uint32_t *)(m0 + off);
        uint32_t n0 = first >> 2;
        for (uint32_t i = 0; i < n0; i++) d0[i] = s32 ? s32[i] : 0u;
        if (first < total) {
            volatile uint32_t *d1 = (volatile uint32_t *)m1;
            uint32_t nt = total >> 2;
            for (uint32_t i = n0; i < nt; i++) d1[i - n0] = s32 ? s32[i] : 0u;
        }
    } else if (elem == 2 && (off & 1u) == 0u && (first & 1u) == 0u) {
        const volatile uint16_t *s16 = (const volatile uint16_t *)src;
        volatile uint16_t *d0 = (volatile uint16_t *)(m0 + off);
        uint32_t n0 = first >> 1;
        for (uint32_t i = 0; i < n0; i++) d0[i] = s16 ? s16[i] : 0u;
        if (first < total) {
            volatile uint16_t *d1 = (volatile uint16_t *)m1;
            uint32_t nt = total >> 1;
            for (uint32_t i = n0; i < nt; i++) d1[i - n0] = s16 ? s16[i] : 0u;
        }
    } else {
        const volatile uint8_t *s8 = (const volatile uint8_t *)src;
        volatile uint8_t *d0 = (volatile uint8_t *)(m0 + off);
        for (uint32_t i = 0; i < first; i++) d0[i] = s8 ? s8[i] : 0u;
        if (first < total) {
            volatile uint8_t *d1 = (volatile uint8_t *)m1;
            for (uint32_t i = first; i < total; i++) d1[i - first] = s8 ? s8[i] : 0u;
        }
    }
    if (first < total) {
        __asm__ volatile("dsb" ::: "memory");
        sc3(91, m1, 4096, 0);
    }
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, m0, 4096, 0);
}

static int oril_header_ok(void) {
    uint32_t want_b8 = MP->oril_b8;
    uint32_t want_bc = MP->oril_bc;
    if (want_b8 == 0u && want_bc == 0u) return 0;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 3, 1, fd, (long)(ORIL_BASE >> 12));
    int ok = 0;
    if (!(m < 0 && m > -4096)) {
        uint32_t b8 = *(volatile uint32_t *)(m + ORIL_OFF_B8);
        uint32_t bc = *(volatile uint32_t *)(m + ORIL_OFF_BC);
        ok = (b8 == want_b8) && (bc == want_bc);
        sc3(91, m, 4096, 0);
    }
    sc3(6, fd, 0, 0);
    return ok;
}

static int read_lutmode(uint32_t pa, volatile uint8_t *b0, volatile uint8_t *b2) {
    if (!pa_in_range(pa) || (pa & 0xfffu) > 0xffdu || pa > PA_MAX - 3u) return 0;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 3, 1, fd, (long)(pa >> 12));
    int ok = 0;
    if (!(m < 0 && m > -4096)) {
        uint32_t off = pa & 0xfffu;
        *b0 = *(volatile uint8_t *)(m + off);
        *b2 = *(volatile uint8_t *)(m + off + 2u);
        ok = 1;
        sc3(91, m, 4096, 0);
    }
    sc3(6, fd, 0, 0);
    return ok;
}

static void write_lutmode(int fd, uint32_t pa, uint8_t b0, uint8_t b2) {
    if (!pa_in_range(pa) || (pa & 0xfffu) > 0xffdu || pa > PA_MAX - 3u) return;
    long m = sc6(192, 0, 4096, 3, 1, fd, (long)(pa >> 12));
    if (m < 0 && m > -4096) return;
    uint32_t off = pa & 0xfffu;
    *(volatile uint8_t *)(m + off) = b0;
    *(volatile uint8_t *)(m + off + 2u) = b2;
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, m, 4096, 0);
}

static void restore_std_tables(int fd) {
    write_table(fd, MP->std_ec_pa, 96, 4, MP->std_ec_stock);
    write_table(fd, MP->std_fc_pa, 96, 2, MP->std_fc_stock);
    write_table(fd, MP->color_a0_pa, 9, 2, MP->a0_stock);
    write_table(fd, MP->color_a1_pa, 9, 2, MP->a1_stock);
    write_table(fd, MP->color_b2_pa, 9, 2, MP->b2_stock);
}

static void restore_slog3_tables(int fd) {
    write_table(fd, MP->record31_ec_pa, 96, 4, MP->slog3_ec_stock);
    write_table(fd, MP->color_b8_pa, 9, 2, MP->b8_stock);
}

static void apply_look(uint32_t mode, uint32_t look_idx) {
    if (MP->n_looks == 0u || MP->n_looks > MOVIE_SMNU_MAX_LOOKS) return;
    if (look_idx >= MP->n_looks) return;
    volatile struct movie_smnu_state *s = MS;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return;

    int lut_on;
    const volatile uint8_t *lut_ptr;
    if (mode == 0u) {
        if (s->dirty_std) {
            restore_std_tables(fd);
            s->dirty_std = 0u;
        }
        write_table(fd, MP->record31_ec_pa, 96, 4, MP->slog3_ec[look_idx]);
        write_table(fd, MP->color_b8_pa, 9, 2, MP->b8[look_idx]);
        s->dirty_slog3 = 1u;
        lut_on = MP->slog3_lut_enabled[look_idx] != 0;
        lut_ptr = MP->slog3_refadr[look_idx];
    } else {
        if (s->dirty_slog3) {
            restore_slog3_tables(fd);
            s->dirty_slog3 = 0u;
        }
        write_table(fd, MP->std_ec_pa, 96, 4, MP->std_ec[look_idx]);
        write_table(fd, MP->std_fc_pa, 96, 2, MP->std_fc[look_idx]);
        write_table(fd, MP->color_a0_pa, 9, 2, MP->a0[look_idx]);
        write_table(fd, MP->color_a1_pa, 9, 2, MP->a1[look_idx]);
        write_table(fd, MP->color_b2_pa, 9, 2, MP->b2[look_idx]);
        s->dirty_std = 1u;
        lut_on = MP->std_lut_enabled[look_idx] != 0;
        lut_ptr = MP->std_refadr[look_idx];
    }

    if (lut_on) {
        write_table(fd, MP->refadr0_pa, 1215, 1, lut_ptr);
        write_lutmode(fd, MP->movie_cc_pa, 0x00u, 0x00u);
    } else {
        uint8_t b0 = s->cc_stock_valid ? s->cc_stock_b0 : 0xffu;
        uint8_t b2 = s->cc_stock_valid ? s->cc_stock_b2 : 0xffu;
        write_lutmode(fd, MP->movie_cc_pa, b0, b2);
        write_table(fd, MP->refadr0_pa, 1215, 1, 0);
    }
    sc3(6, fd, 0, 0);
    s->active_mode = (uint8_t)(mode ? 1u : 0u);
    s->active_look = (uint8_t)look_idx;
}

static void restore_stock(void) {
    volatile struct movie_smnu_state *s = MS;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return;
    uint8_t b0 = s->cc_stock_valid ? s->cc_stock_b0 : 0xffu;
    uint8_t b2 = s->cc_stock_valid ? s->cc_stock_b2 : 0xffu;
    write_lutmode(fd, MP->movie_cc_pa, b0, b2);
    write_table(fd, MP->refadr0_pa, 1215, 1, 0);
    if (s->dirty_std) {
        restore_std_tables(fd);
        s->dirty_std = 0u;
    }
    if (s->dirty_slog3) {
        restore_slog3_tables(fd);
        s->dirty_slog3 = 0u;
    }
    sc3(6, fd, 0, 0);
}

static int32_t try_resolve_look(uint32_t group, uint32_t opt) {
    if (group >= MOVIE_SMNU_GROUPS || opt >= MOVIE_SMNU_MAX_PER_GROUP) return -1;
    int8_t idx = MP->group_map[group][opt];
    if (idx < 0 || (uint32_t)idx >= MP->n_looks) return -1;
    return (int32_t)idx;
}

static uint32_t pick_active_group(const volatile struct movie_smnu_state *s) {
    for (int r = (int)MOVIE_SMNU_GROUPS - 1; r >= 0; r--) {
        if (try_resolve_look((uint32_t)r, s->sub_vals[1 + r]) >= 0) {
            return (uint32_t)r;
        }
    }
    return 0u;
}

__attribute__((section(".text.arri_life"), used)) void movie_smnu_life(int cmd) {
    volatile struct movie_smnu_state *s = MS;
    if (cmd == 0) {
        if (s->armed) {
            restore_stock();
            s->armed = 0u;
            log_line("movie_off", 0u);
        }
        return;
    }
    if (MP->magic != MOVIE_SMNU_PAYLOAD_MAGIC ||
        MP->n_looks == 0u || MP->n_looks > MOVIE_SMNU_MAX_LOOKS) {
        log_line("bad_payload", MP->n_looks);
        return;
    }
    if (cmd == 1) {
        if (!oril_header_ok()) {
            s->armed = 0u;
            log_line("oril_mismatch", 0u);
            return;
        }
        if (!s->cc_stock_valid) {
            if (read_lutmode(MP->movie_cc_pa, &s->cc_stock_b0, &s->cc_stock_b2)) {
                s->cc_stock_valid = 1u;
            } else {
                s->cc_stock_b0 = 0xffu;
                s->cc_stock_b2 = 0xffu;
                log_line("cc_stock_unread", 0u);
            }
        }
        for (int i = 0; i < 4; i++) s->prev_vals[i] = s->sub_vals[i];
        uint32_t mode = s->sub_vals[0] ? 1u : 0u;
        uint32_t g = pick_active_group(s);
        int32_t idx = try_resolve_look(g, s->sub_vals[1u + g]);
        uint32_t look = idx >= 0 ? (uint32_t)idx : 0u;
        s->active_group = (uint8_t)g;
        s->armed = 1u;
        apply_look(mode, look);
        log_line("movie_on", (mode << 24) | (g << 16) | look);
        return;
    }
    if (cmd == 2) {
        if (!s->armed) return;
        uint32_t mode = s->sub_vals[0] ? 1u : 0u;
        uint32_t g = s->active_group < MOVIE_SMNU_GROUPS ? s->active_group : 0u;
        uint32_t look = s->active_look < MP->n_looks ? s->active_look : 0u;
        for (uint32_t r = 0; r < MOVIE_SMNU_GROUPS; r++) {
            if (s->sub_vals[1u + r] != s->prev_vals[1u + r]) {
                int32_t idx = try_resolve_look(r, s->sub_vals[1u + r]);
                if (idx >= 0) {
                    g = r;
                    look = (uint32_t)idx;
                } else {
                    g = pick_active_group(s);
                    int32_t fb = try_resolve_look(g, s->sub_vals[1u + g]);
                    look = fb >= 0 ? (uint32_t)fb : 0u;
                }
                break;
            }
        }
        s->active_group = (uint8_t)g;
        for (int i = 0; i < 4; i++) s->prev_vals[i] = s->sub_vals[i];
        apply_look(mode, look);
        log_line("movie_look", (mode << 24) | (g << 16) | look);
    }
}
