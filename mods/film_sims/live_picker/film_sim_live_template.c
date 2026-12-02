/* Live Picker SMOD v2 template: Live-View Film Simulation cycler for ILCE-6400 and ILCE-6100.
 *
 * Same behaviour as film_sim_live.c, but the body's physical addresses, the look names and every
 * table live in one `struct live_payload` in `.rodata.live_payload`. The host packer
 * (`bionz-preset::smod_v2::emit_live_smod_v2`) clones the compiled `.mod` skeleton and writes the
 * payload, so the portable app emits `FilmSimulations.mod` with no compiler involved.
 *
 * Activated from MENU -> Mods -> FilmSimulations:
 * - hooks `event_push`, closes MENU and stays armed in Live View;
 * - Left/Up and Right/Down cycle Stock + up to 20 looks live in ISP RAM
 *   (EC, FC, A0, A1, B2, RefAdr[0] 3D LUT and CC_TUNING_PA);
 * - draws a compact translucent pill banner on OSD_A and OSD_B;
 * - Center (ENTER) locks the chosen look and disarms key capture;
 * - MENU and the power lever disarm; the lever also restores Stock (Off) before the guest's own
 *   shutdown handling runs (E9256);
 * - Playback disarms and clears the banner without restoring Stock (the look persists across
 *   playback) and re-arms with the look re-applied on the shooting return (E9276).
 *
 * The payload is read through `const volatile` pointers: it is `const`, so without the qualifier GCC
 * folds this template's zero initializer and every address becomes 0.
 */
#include <stdint.h>
#include "film_sim_live_payload.h"
#include "../include/fuji_recipe_state.h"

/* This file carries two containers built from the same shared source:
 *   - the photo Live Picker (`film_sim_live_payload.h` + `bionz-preset`'s payload rewriter),
 *     packed as `FilmSimulations.mod`;
 *   - the movie movie-CC container (`movie_payload_generated.h`, emitted by
 *     `bionz-cli pack --mode movie`), packed as `MovieFilmSims.mod` with a hook record on the
 *     av-cam CC dispatcher (BM-3.5).
 * A `-DLIVE_MOVIE` build compiles only the branch at the end of this file; the photo build ignores
 * it, so the committed photo skeleton stays byte-for-byte reproducible. */
#ifndef LIVE_MOVIE

#define LIVE_MAGIC 0x46534c31u /* "FSL1" */

#define KEY_ENTER_PRESS 0x15010052u
#define KEY_ENTER_REL   0x15010051u
#define KEY_UP_PRESS    0x15010062u
#define KEY_UP_REL      0x15010061u
#define KEY_DOWN_PRESS  0x15010072u
#define KEY_DOWN_REL    0x15010071u
#define KEY_RIGHT_PRESS 0x15010082u
#define KEY_RIGHT_REL   0x15010081u
#define KEY_LEFT_PRESS  0x15010092u
#define KEY_LEFT_REL    0x15010091u
#define KEY_MENU_EVENT  0x15010102u
/* E9256: in the E0785 media boot the power lever pushed 0x15010012, the only `EventManager::push`
 * id exclusive to the lever window across 2,525 pushes; no release id followed it (the lever
 * latches). */
#define KEY_POWER_OFF   0x15010012u
/* E9276: the front Playback key pushed 0x150100E2 (press) / 0x150100E1 (release) in all 12
 * transition windows of 3 media boots, and the shooting return pushed 0x150702A2, the only
 * app-level (`0x15xxxxxx`) id exclusive to the exit window. Playback entry must keep the look
 * applied, so it disarms without a stock restore; the return re-applies the look. The Mode Dial
 * has no emulator input surface (E9276), so no id exists for it. */
#define KEY_PLAYBACK        0x150100E2u
#define KEY_PLAYBACK_REL    0x150100E1u
#define KEY_PLAYBACK_RETURN 0x150702A2u

/* `armed` carries two meanings in one u32 so the state stays at 48 bytes (`--bss 48`):
 *   LIVE_ARMED (1)                = key capture on;
 *   LIVE_DISARMED_BY_PLAYBACK (2) = disarmed by Playback, waiting for KEY_PLAYBACK_RETURN.
 * MENU, the ENTER lock and the power lever write 0, and `live_life` writes LIVE_ARMED, so bit 0
 * remains the plain capture flag and only the unarmed path's `== 2` test marks the playback
 * origin. Keeping it in `armed` avoids growing the loader-reserved bss. */
#define LIVE_ARMED 1u
#define LIVE_DISARMED_BY_PLAYBACK 2u

#define OSD_W 640u
#define OSD_H 480u
#define BANNER_X 120u
#define BANNER_Y 42u
#define BANNER_W 400u
#define BANNER_H 26u

/* Every /dev/mem write goes through one 4 KiB mapping. The addresses the payload carries are the
 * LIRO/ISP RAM image the bundled `av-cam.bin` maps at PA 0x035C6000, so a write outside
 * [0x035C6000, 0x05000000) can only be an unset or mis-packed address: physical page 0 and
 * device/SRAM pages abort, and Sony's exception monitor turns that abort into a warm reboot
 * (E0647). Refuse instead. */
#define PA_MIN 0x035C6000u
#define PA_MAX 0x05000000u
#define ORIL_BASE 0x035C6000u
#define ORIL_OFF_B8 0xB8u
#define ORIL_OFF_BC 0xBCu

static int pa_in_range(uint32_t pa) {
    return pa >= PA_MIN && pa < PA_MAX;
}

struct live_state {
    uint32_t magic;
    char status[16];
    uint32_t armed;
    uint32_t skip_first_menu;
    uint32_t swallow_enter_rel;
    uint32_t idx;
    uint32_t osd_a;
    uint32_t osd_b;
    /* BM-7.3: the CC_TUNING word exactly as it read on the first arm, restored verbatim on
     * Stock (Off) instead of a hardcoded 0xFFFF bypass. Captured once: a re-arm with a look
     * still applied would otherwise save the look's own CC word as "stock". These two fields
     * end the struct at 48 bytes, the size the loader reserves (`--bss 48`). */
    uint16_t cc_stock;
    uint16_t cc_stock_valid;
    /* LVT1 multi-target index written by MLV2 TGT1 into __smod_bss + 48 before on() runs. */
    uint32_t target_idx;
    uint8_t bank_idx;
    uint8_t lock;
    uint16_t _pad;
};
_Static_assert(sizeof(struct live_state) == 56, "the loader reserves 56 bytes of bss");

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
__attribute__((section(".rodata.live_payload"), used, aligned(4)))
static const struct live_payload live_payload = { LIVE_PAYLOAD_MAGIC };
#pragma GCC diagnostic pop

#define LP ((const volatile struct live_payload *)&live_payload)

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));

static volatile struct live_state *live_state_ptr(void) {
    uint32_t off = LP->bss_rel_off;
    if (off != 0u && (off & 3u) == 0u &&
        off >= (uint32_t)sizeof(struct live_payload) && off <= 1024u * 1024u) {
        return (volatile struct live_state *)((const volatile uint8_t *)LP + off);
    }
    return (volatile struct live_state *)__smod_bss;
}
#define LIVE_STATE (live_state_ptr())

static void live_lock(volatile struct live_state *s) {
    while (__atomic_exchange_n(&s->lock, 1u, __ATOMIC_ACQ_REL) != 0u) {
        /* Yield CPU (ARM EABI SYS_sched_yield = 158) to prevent RT priority-inversion livelock
         * when a higher-priority event thread contends while /dev/mem or OSD writes run. */
        register long r7 __asm__("r7") = 158;
        __asm__ volatile("svc #0" : : "r"(r7) : "r0", "memory");
    }
}

static void live_unlock(volatile struct live_state *s) {
    __atomic_store_n(&s->lock, 0u, __ATOMIC_RELEASE);
}

static int is_picker_event(uint32_t id) {
    switch (id) {
        case KEY_POWER_OFF:
        case KEY_PLAYBACK:
        case KEY_PLAYBACK_RETURN:
        case KEY_MENU_EVENT:
        case KEY_LEFT_PRESS:
        case KEY_LEFT_REL:
        case KEY_RIGHT_PRESS:
        case KEY_RIGHT_REL:
        case KEY_UP_PRESS:
        case KEY_UP_REL:
        case KEY_DOWN_PRESS:
        case KEY_DOWN_REL:
        case KEY_ENTER_PRESS:
        case KEY_ENTER_REL:
        case 0x15070300u:
        case 0x15070190u:
            return 1;
        default:
            return 0;
    }
}

extern uint32_t live_original_event_push(void *mgr, void *ev, uint32_t notify)
    __attribute__((visibility("hidden")));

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

static int append_str(char *dst, int pos, const volatile char *s) {
    while (*s && pos < 24) dst[pos++] = *s++;
    return pos;
}

static void log_line(const char *tag, uint32_t v) {
    char buf[48];
    int n = append_str(buf, 0, (const volatile char *)tag);
    buf[n++] = ' ';
    for (int s = 28; s >= 0; s -= 4) {
        unsigned d = (v >> s) & 0xfu;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    buf[n++] = '\n';
    int fd = (int)sc3(5, (long)LP->log_path, 0x441, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)buf, n);
        sc3(6, fd, 0, 0);
    }
}

static uint32_t parse_hex(const char *p, int *len) {
    uint32_t v = 0;
    int i = 0;
    for (;;) {
        char c = p[i];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
        i++;
    }
    *len = i;
    return v;
}

static int is_universal_payload(void) {
    return LP->tgt_magic == LIVE_TARGETS_MAGIC && LP->n_targets > 0u;
}

static const volatile struct live_target_desc *active_target(const volatile struct live_state *s) {
    if (!is_universal_payload()) return 0;
    if (s->target_idx >= LP->n_targets || s->target_idx >= LIVE_MAX_TARGETS) return 0;
    return &LP->targets[s->target_idx];
}

static const volatile struct live_sensor_bank *active_ext_bank(const volatile struct live_state *s) {
    if (!is_universal_payload()) return 0;
    if (s->bank_idx == 0u || s->bank_idx >= LP->n_banks || s->bank_idx >= LIVE_MAX_BANKS) return 0;
    uint32_t off = LP->bank_off[s->bank_idx];
    uint32_t bank_sz = (uint32_t)sizeof(struct live_sensor_bank);
    if (!off || (off & 3u) != 0u || off < (uint32_t)sizeof(struct live_payload)) return 0;
    if (off > 1024u * 1024u - bank_sz) return 0;
    if (LP->bss_rel_off != 0u && off + bank_sz > LP->bss_rel_off) return 0;
    return (const volatile struct live_sensor_bank *)((const volatile uint8_t *)LP + off);
}

static uint32_t active_osd_a_pa(const volatile struct live_state *s) {
    const volatile struct live_target_desc *t = active_target(s);
    return t ? t->osd_a_pa : LP->osd_a_pa;
}

static uint32_t active_osd_b_pa(const volatile struct live_state *s) {
    const volatile struct live_target_desc *t = active_target(s);
    return t ? t->osd_b_pa : LP->osd_b_pa;
}

static uint32_t active_cc_tuning_pa(const volatile struct live_state *s) {
    const volatile struct live_target_desc *t = active_target(s);
    return t ? t->cc_tuning_pa : LP->cc_tuning_pa;
}

/* The OSD framebuffers are found by their mapping base (for example 0x23a80000), which the
 * target profile carries. A payload without them disables the banner instead of guessing. */
static void find_osd_maps(volatile struct live_state *s) {
    s->osd_a = 0u;
    s->osd_b = 0u;
    uint32_t osd_a_pa = active_osd_a_pa(s);
    uint32_t osd_b_pa = active_osd_b_pa(s);
    if (osd_a_pa == 0u && osd_b_pa == 0u) return;
    int fd = (int)sc3(5, (long)"/proc/self/maps", 0, 0);
    if (fd < 0) return;
    char rbuf[512];
    char line[192];
    int llen = 0;
    const uint32_t min_osd_bytes = OSD_W * OSD_H * 2u;
    for (;;) {
        int r = (int)sc3(3, fd, (long)rbuf, (long)sizeof(rbuf));
        if (r <= 0) break;
        for (int i = 0; i < r; i++) {
            char ch = rbuf[i];
            if (ch != '\n') {
                if (llen < (int)sizeof(line) - 1) line[llen++] = ch;
                continue;
            }
            line[llen] = '\0';
            llen = 0;
            int n1 = 0, n2 = 0, n3 = 0;
            uint32_t lo = parse_hex(line, &n1);
            if (n1 <= 0 || line[n1] != '-') continue;
            uint32_t hi = parse_hex(line + n1 + 1, &n2);
            if (n2 <= 0 || line[n1 + 1 + n2] != ' ' || hi <= lo || (hi - lo) < min_osd_bytes) continue;
            int p = n1 + 1 + n2;
            while (line[p] == ' ') p++;
            const char *perms = line + p;
            int plen = 0;
            while (perms[plen] && perms[plen] != ' ') plen++;
            if (plen < 2 || perms[1] != 'w') continue;
            p += plen;
            while (line[p] == ' ') p++;
            uint32_t pgoff = parse_hex(line + p, &n3);
            if (n3 <= 0 || (line[p + n3] != ' ' && line[p + n3] != '\t' && line[p + n3] != '\0')) continue;
            if (osd_a_pa != 0u && pgoff == osd_a_pa) s->osd_a = lo;
            if (osd_b_pa != 0u && pgoff == osd_b_pa) s->osd_b = lo;
        }
    }
    sc3(6, fd, 0, 0);
}

/* ---------------- Single-page /dev/mem ISP writers ---------------- */

/* Write `n` elements of `sz` bytes at `pa`. Start and end must both lie inside the ISP image, and
 * every page the range touches is mapped before the first byte is stored, so a failed second
 * mmap2 leaves the table untouched instead of torn. A table is far smaller than one page, so a
 * range spans at most two pages; anything wider is a mis-packed address and is refused. */
/* A refused write logs one `write_fail <pa>` line and stores nothing (the callers keep running so
 * the other tables still apply). */
static void write_fail(uint32_t pa) {
    log_line("write_fail", pa);
}

static void write_table(int fd, uint32_t pa, int n, int sz, const volatile void *src) {
    if (!pa_in_range(pa) || n <= 0 || sz <= 0) {
        write_fail(pa);
        return;
    }
    uint32_t total = (uint32_t)n * (uint32_t)sz;
    if (total > PA_MAX - pa) {
        write_fail(pa);
        return;
    }
    uint32_t page0 = pa >> 12;
    if (((pa + total - 1u) >> 12) - page0 > 1u) {
        write_fail(pa);
        return;
    }
    uint32_t first = 4096u - (pa & 0xfffu);
    if (first > total) first = total;
    long m0 = sc6(192, 0, 4096, 3, 1, fd, (long)page0);
    if (m0 < 0 && m0 > -4096) {
        write_fail(pa);
        return;
    }
    long m1 = 0;
    if (first < total) {
        m1 = sc6(192, 0, 4096, 3, 1, fd, (long)(page0 + 1u));
        if (m1 < 0 && m1 > -4096) {
            sc3(91, m0, 4096, 0);
            write_fail(pa);
            return;
        }
    }
    uint32_t off0 = pa & 0xfffu;
    if (sz == 4 && (pa & 3u) == 0u) {
        const volatile uint32_t *from32 = (const volatile uint32_t *)src;
        volatile uint32_t *dst0 = (volatile uint32_t *)(m0 + off0);
        uint32_t n0 = first >> 2;
        uint32_t nt = total >> 2;
        for (uint32_t i = 0; i < n0; i++) dst0[i] = from32 ? from32[i] : 0u;
        if (first < total) {
            volatile uint32_t *dst1 = (volatile uint32_t *)m1;
            for (uint32_t i = n0; i < nt; i++) dst1[i - n0] = from32 ? from32[i] : 0u;
        }
    } else if (sz == 2 && (pa & 1u) == 0u) {
        const volatile uint16_t *from16 = (const volatile uint16_t *)src;
        volatile uint16_t *dst0 = (volatile uint16_t *)(m0 + off0);
        uint32_t n0 = first >> 1;
        uint32_t nt = total >> 1;
        for (uint32_t i = 0; i < n0; i++) dst0[i] = from16 ? from16[i] : 0u;
        if (first < total) {
            volatile uint16_t *dst1 = (volatile uint16_t *)m1;
            for (uint32_t i = n0; i < nt; i++) dst1[i - n0] = from16 ? from16[i] : 0u;
        }
    } else {
        const volatile uint8_t *from = (const volatile uint8_t *)src;
        volatile uint8_t *dst0 = (volatile uint8_t *)(m0 + off0);
        for (uint32_t i = 0; i < first; i++) dst0[i] = from ? from[i] : 0u;
        if (first < total) {
            volatile uint8_t *dst1 = (volatile uint8_t *)m1;
            for (uint32_t i = first; i < total; i++) dst1[i - first] = from ? from[i] : 0u;
        }
    }
    if (first < total) {
        __asm__ volatile("dsb" ::: "memory");
        sc3(91, m1, 4096, 0);
    }
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, m0, 4096, 0);
}

/* Mandatory ORIL header preflight: the payload carries the two header words of the target
 * `av-cam.bin` (PA 0x035C6000 + 0xB8/0xBC). A mismatch means the running LIRO image is not the
 * one the packer compiled the addresses for, so no table write is safe. A payload that carries
 * neither word predates the preflight fields; it is accepted so older skeletons keep working. */
static int oril_header_ok(const volatile struct live_state *s) {
    uint32_t want_b8 = LP->oril_b8;
    uint32_t want_bc = LP->oril_bc;
    if (is_universal_payload()) {
        const volatile struct live_target_desc *t = active_target(s);
        if (!t || (t->oril_b8 == 0u && t->oril_bc == 0u)) return 0;
        want_b8 = t->oril_b8;
        want_bc = t->oril_bc;
    } else if (want_b8 == 0u && want_bc == 0u) {
        /* A skeleton packed before the ORIL fields existed: say so instead of passing silently. */
        log_line("oril_skip", 0u);
        return 1;
    }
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

/* BM-7.3: read the live CC_TUNING word once, before any Fuji look is applied, so Stock (Off)
 * can restore the value the camera itself had instead of a hardcoded bypass. Returns 1 and
 * stores the word on success; a failed map or a mis-packed address leaves it unread (0). */
static int read_cc_tuning(const volatile struct live_state *s, volatile uint16_t *out) {
    uint32_t pa = active_cc_tuning_pa(s);
    if (!pa_in_range(pa) || (pa & 0xfffu) > 0xffeu || pa > PA_MAX - 2u) return 0;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 3, 1, fd, (long)(pa >> 12));
    int ok = 0;
    if (!(m < 0 && m > -4096)) {
        *out = *(volatile uint16_t *)(m + (pa & 0xfffu));
        ok = 1;
        sc3(91, m, 4096, 0);
    }
    sc3(6, fd, 0, 0);
    return ok;
}

/* BM-7.2 host-side CC recompute check. The evidence (E0505:1551, dossier 06 BM-7.2) does not
 * define an explicit ISP recompute strobe, so none is invented. Instead every preset application
 * re-reads the CC_TUNING word it just wrote: `cc_verify_ok` means the write landed in the mapped
 * ISP page, `cc_recompute_stale` means it did not (the live view would still show the old word).
 * Whether the live-view pipeline consumes the tables per frame or only after an ISP-side
 * recompute stays unverified until a QEMU `pmemsave` capture decides it (recorded boundary). */
static void verify_cc_write(const volatile struct live_state *s, uint16_t want) {
    uint16_t got = 0u;
    if (!read_cc_tuning(s, &got)) {
        log_line("cc_verify_fail", active_cc_tuning_pa(s));
        return;
    }
    if (got == want) {
        log_line("cc_verify_ok", (uint32_t)want);
    } else {
        log_line("cc_recompute_stale", ((uint32_t)got << 16) | (uint32_t)want);
    }
}

/* IPC producer (M4): publishes `LP->film_post_cfg[slot]` to `/tmp_bt/mods/fuji_recipe_state.bin`
 * (falling back to `frs_default_cfg` `{4,0,0,0}` when all four bytes are zero) on every
 * `apply_preset`. Packed from `[film_post]` in `intent/recipe.toml` by `bionz-preset::smod_v2`.
 *
 * Failure stays silent and fail-closed: the preset still applies in ISP RAM and FilmPost keeps its
 * manual SMNU configuration (its consumer defaults to Manual, `film_post_mod.c`). */
#define LIVE_PUBLISH_FILM_POST_CFG 1

static void publish_state(uint32_t slot) {
#if LIVE_PUBLISH_FILM_POST_CFG
    if (slot >= LIVE_MAX_SLOTS) return;
    uint8_t cfg[4];
    cfg[0] = LP->film_post_cfg[slot][0];
    cfg[1] = LP->film_post_cfg[slot][1];
    cfg[2] = LP->film_post_cfg[slot][2];
    cfg[3] = LP->film_post_cfg[slot][3];
    if ((cfg[0] | cfg[1] | cfg[2] | cfg[3]) == 0u) {
        frs_default_cfg(cfg);
    }
    if (frs_publish(FRS_DEFAULT_PATH, slot, cfg) == 0) {
        log_line("frs_pub", slot);
    }
#else
    (void)slot;
#endif
}

static void write_refadr(int fd, uint32_t refadr0_pa, uint32_t cc_tuning_pa,
                         int on, const volatile uint8_t *lut, uint16_t cc_off) {
    static const uint16_t cc_enable = 0x0000u;
    if (on && lut) {
        write_table(fd, refadr0_pa, 1215, 1, lut);
        write_table(fd, cc_tuning_pa, 1, 2, &cc_enable);
    } else {
        write_table(fd, cc_tuning_pa, 1, 2, &cc_off);
        write_table(fd, refadr0_pa, 1215, 1, 0);
    }
}

static void update_status(volatile struct live_state *s, uint32_t idx) {
    const volatile char *src = (idx == 0u) ? (const volatile char *)"Off" : LP->names[idx];
    int i = 0;
    for (; src[i] && i < 15; i++) s->status[i] = src[i];
    s->status[i] = '\0';
}

static void apply_preset(uint32_t idx) {
    /* Slot 0 is "Stock (Off)": fewer than two entries means there is nothing to cycle, and more
     * than the arrays hold would read past the payload. */
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) return;
    if (idx >= LP->n_presets) return;
    volatile struct live_state *s = LIVE_STATE;
    /* BM-7.3: the CC word restored with a look switched off is the live value captured on the
     * first arm, not a fixed bypass. A state that never captured one keeps the legacy 0xFFFF
     * and `live_life` logged `cc_stock_unread` once. */
    uint16_t cc_off = s->cc_stock_valid ? s->cc_stock : 0xffffu;
    uint16_t cc_want = cc_off;
    const volatile struct live_target_desc *tgt = active_target(s);
    if (is_universal_payload() && !tgt) return;
    const volatile struct live_sensor_bank *eb = active_ext_bank(s);
    if (s->bank_idx != 0u && !eb) return;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return;
    update_status(s, idx);
    /* M4: atomically publish this slot's packed `film_post_cfg` for Follow-mode consumers. */
    publish_state(idx);
    uint32_t ec_pa = tgt ? tgt->ec_gamma_pa : LP->ec_gamma_pa;
    uint32_t fc_pa = tgt ? tgt->fc_gamma_pa : LP->fc_gamma_pa;
    uint32_t a0_pa = tgt ? tgt->color_a0_pa : LP->color_a0_pa;
    uint32_t a1_pa = tgt ? tgt->color_a1_pa : LP->color_a1_pa;
    uint32_t b2_pa = tgt ? tgt->color_b2_pa : LP->color_b2_pa;
    uint32_t cc_pa = tgt ? tgt->cc_tuning_pa : LP->cc_tuning_pa;
    uint32_t ref_pa = tgt ? tgt->refadr0_pa : LP->refadr0_pa;
    if (idx == 0u) {
        write_table(fd, ec_pa, 96, 4, eb ? eb->ec_stock : LP->ec_stock);
        write_table(fd, fc_pa, 96, 2, eb ? eb->fc_stock : LP->fc_stock);
        write_table(fd, a0_pa, 9, 2, eb ? eb->a0_stock : LP->a0_stock);
        write_table(fd, a1_pa, 9, 2, eb ? eb->a1_stock : LP->a1_stock);
        write_table(fd, b2_pa, 9, 2, eb ? eb->b2_stock : LP->b2_stock);
        write_refadr(fd, ref_pa, cc_pa, 0, 0, cc_off);
    } else {
        uint32_t p = idx - 1u;
        write_table(fd, ec_pa, 96, 4, eb ? eb->ec[p] : LP->ec[p]);
        write_table(fd, fc_pa, 96, 2, eb ? eb->fc[p] : LP->fc[p]);
        write_table(fd, a0_pa, 9, 2, eb ? eb->a0[p] : LP->a0[p]);
        write_table(fd, a1_pa, 9, 2, eb ? eb->a1[p] : LP->a1[p]);
        write_table(fd, b2_pa, 9, 2, eb ? eb->b2[p] : LP->b2[p]);
        int8_t li = LP->lut_idx[idx];
        int refadr_on = (li >= 0 && (uint32_t)li < (uint32_t)LIVE_MAX_LOOKS) ? 1 : 0;
        const volatile uint8_t *lut_ptr = refadr_on ? (eb ? eb->refadr[li] : LP->refadr[li]) : 0;
        write_refadr(fd, ref_pa, cc_pa, refadr_on, lut_ptr, cc_off);
        cc_want = refadr_on ? 0u : cc_off;
    }
    sc3(6, fd, 0, 0);
    verify_cc_write(s, cc_want);
}

/* ---------------- Compact 5x7 uppercase/symbol font & OSD banner ---------------- */

/* 26 letters, 10 digits, then space, &, (, ), /, :, <, >, +, -, . (47 rows). One named object so
 * the packer can exclude it from the RLC1 relocation scan: the glyph bytes are data, and a run of
 * them can otherwise look like a library address (four of them did before this was named). */
__attribute__((section(".rodata.live_font"), used, aligned(4)))
static const uint8_t live_font[47][5] = {
    /* A-Z */
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    /* 0-9 */
    {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4b,0x31},
    {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3c,0x4a,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1e},
    /* space, &, (, ), /, :, <, >, +, -, . */
    {0x00,0x00,0x00,0x00,0x00}, {0x36,0x49,0x55,0x22,0x50},
    {0x00,0x1c,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1c,0x00},
    {0x20,0x10,0x08,0x04,0x02}, {0x00,0x36,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00}, {0x41,0x22,0x14,0x08,0x00},
    /* '+' is a 5-wide bar at row 3 crossed by a 5-tall bar at column 2; '-' is row 3 only;
     * '.' is the bottom-centre pixel at (column 2, row 6). */
    {0x08,0x08,0x3e,0x08,0x08}, {0x08,0x08,0x08,0x08,0x08},
    {0x00,0x00,0x40,0x00,0x00},
};

/* ASCII -> font row for the punctuation glyphs, with 0 meaning "not punctuation". A data table
 * instead of a switch: clang otherwise turns the if-chain into a pointer switch table whose
 * R_ARM_ABS32 entries the SMOD v2 reloc checker rejects (the font bytes are data, not code). */
__attribute__((section(".rodata.live_font_index"), used, aligned(4)))
static const uint8_t glyph_punct[128] = {
    ['&'] = 37, ['('] = 38, [')'] = 39, ['/'] = 40, [':'] = 41,
    ['<'] = 42, ['>'] = 43, ['+'] = 44, ['-'] = 45, ['.'] = 46,
};

static const uint8_t *glyph5x7(char c) {
    uint32_t idx = 36u; /* space */
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') {
        idx = (uint32_t)(c - 'A');
    } else if (c >= '0' && c <= '9') {
        idx = 26u + (uint32_t)(c - '0');
    } else {
        uint32_t u = (uint8_t)c;
        if (u < 128u && glyph_punct[u] != 0u) idx = glyph_punct[u];
    }
    return live_font[idx];
}

static void draw_char_2x(volatile uint16_t *fb, uint32_t x, uint32_t y, char c, uint16_t col) {
    const uint8_t *g = glyph5x7(c);
    for (uint32_t cx = 0; cx < 5u; cx++) {
        uint8_t bits = g[cx];
        for (uint32_t ry = 0; ry < 7u; ry++) {
            if (!((bits >> ry) & 1u)) continue;
            uint32_t px = x + cx * 2u;
            uint32_t py = y + ry * 2u;
            fb[py * OSD_W + px] = col;
            fb[py * OSD_W + px + 1u] = col;
            fb[(py + 1u) * OSD_W + px] = col;
            fb[(py + 1u) * OSD_W + px + 1u] = col;
        }
    }
}

static void render_banner_to(uint32_t addr, const char *text, int clear) {
    if (!addr) return;
    volatile uint16_t *fb = (volatile uint16_t *)addr;
    for (uint32_t y = BANNER_Y; y < BANNER_Y + BANNER_H; y++) {
        for (uint32_t x = BANNER_X; x < BANNER_X + BANNER_W; x++) {
            uint16_t c = 0x0000u;
            if (!clear) {
                int border = (y == BANNER_Y || y == BANNER_Y + BANNER_H - 1u ||
                              x == BANNER_X || x == BANNER_X + BANNER_W - 1u);
                c = border ? 0xfc2fu : 0x112bu;
            }
            fb[y * OSD_W + x] = c;
        }
    }
    if (clear) return;
    uint32_t len = 0;
    while (text[len]) len++;
    uint32_t tw = len * 12u;
    uint32_t sx = BANNER_X + (BANNER_W > tw ? (BANNER_W - tw) / 2u : 4u);
    uint32_t sy = BANNER_Y + 6u;
    for (uint32_t i = 0; i < len && sx + 10u < BANNER_X + BANNER_W; i++, sx += 12u) {
        draw_char_2x(fb, sx, sy, text[i], (text[i] == '<' || text[i] == '>') ? 0xfc2fu : 0xffffu);
    }
}

static int append_uint(char *buf, int n, uint32_t v) {
    char tmp[10];
    int k = 0;
    do {
        uint32_t q = 0;
        while (v >= 10u) { v -= 10u; q++; }
        tmp[k++] = (char)('0' + (int)v);
        v = q;
    } while (v && k < 10);
    while (k > 0) buf[n++] = tmp[--k];
    return n;
}

static void draw_banner(volatile struct live_state *s) {
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) return;
    if (s->idx >= LP->n_presets) return;
    char msg[36];
    int n = 0;
    msg[n++] = '<'; msg[n++] = ' ';
    const volatile char *name = LP->names[s->idx];
    for (int i = 0; i < 15 && name[i] && n < 22; i++) msg[n++] = name[i];
    msg[n++] = ' '; msg[n++] = '(';
    n = append_uint(msg, n, s->idx);
    msg[n++] = '/';
    n = append_uint(msg, n, LP->n_presets - 1u);
    msg[n++] = ')'; msg[n++] = ' '; msg[n++] = '>';
    msg[n] = '\0';
    render_banner_to(s->osd_a, msg, 0);
    render_banner_to(s->osd_b, msg, 0);
}

static void clear_banner(volatile struct live_state *s) {
    render_banner_to(s->osd_a, "", 1);
    render_banner_to(s->osd_b, "", 1);
}

__attribute__((section(".text.arri_life"), used)) uint32_t live_event_push(void *mgr, void *ev, uint32_t notify) {
    volatile struct live_state *s = LIVE_STATE;
    if (ev && __atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) == LIVE_MAGIC) {
        uint32_t id = *(const volatile uint32_t *)((uintptr_t)ev + 4u);
        if (!is_picker_event(id)) {
            return live_original_event_push(mgr, ev, notify);
        }
        live_lock(s);
        if (s->magic != LIVE_MAGIC) {
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        /* BM-7.4 power-off half (E9256, H01): restore stock even when locked/MENU-exited/playback
         * if a non-stock look is still applied in ISP RAM. */
        if (id == KEY_POWER_OFF) {
            if (s->armed != 0u || s->idx != 0u) {
                uint32_t prev_idx = s->idx;
                s->armed = 0u;
                s->idx = 0u;
                clear_banner(s);
                apply_preset(0u);
                log_line("power_off_disarm", prev_idx);
            }
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (s->armed != LIVE_ARMED) {
            /* BM-7.4 Playback half (E9276): only a Playback disarm leaves the marker (bit 1 of
             * `armed`), so a return id arriving after MENU/lock/power-off never re-arms. The
             * look survives playback in ISP RAM, so the return re-applies it and redraws the
             * banner; the event is forwarded like the other transition ids. */
            if (s->armed == LIVE_DISARMED_BY_PLAYBACK && id == KEY_PLAYBACK_RETURN) {
                s->armed = LIVE_ARMED;
                s->skip_first_menu = 0u;
                find_osd_maps(s);
                apply_preset(s->idx);
                draw_banner(s);
                log_line("playback_rearm", s->idx);
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            if (s->swallow_enter_rel && id == KEY_ENTER_REL) {
                s->swallow_enter_rel = 0u;
                live_unlock(s);
                return 0u;
            }
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_MENU_EVENT) {
            if (s->skip_first_menu) {
                s->skip_first_menu = 0u;
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            s->armed = 0u;
            clear_banner(s);
            log_line("menu_disarm", s->idx);
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        /* BM-7.4 Playback half (E9276): entering Playback must NOT restore stock - the look stays
         * in ISP RAM across playback and is re-applied on the shooting return - so this disarms
         * into the playback-marked value, clears the banner and forwards the key. Unlike the
         * lever branch above there is no apply_preset(0) call. */
        if (id == KEY_PLAYBACK) {
            s->armed = LIVE_DISARMED_BY_PLAYBACK;
            clear_banner(s);
            log_line("playback_disarm", s->idx);
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_LEFT_PRESS || id == KEY_UP_PRESS) {
            if (LP->n_presets >= 2u && LP->n_presets <= (uint32_t)LIVE_MAX_SLOTS) {
                s->skip_first_menu = 0u;
                s->idx = (s->idx == 0u) ? (LP->n_presets - 1u) : (s->idx - 1u);
                apply_preset(s->idx);
                draw_banner(s);
                log_line("preset", s->idx);
            }
            live_unlock(s);
            return 0u;
        }
        if (id == KEY_RIGHT_PRESS || id == KEY_DOWN_PRESS) {
            if (LP->n_presets >= 2u && LP->n_presets <= (uint32_t)LIVE_MAX_SLOTS) {
                s->skip_first_menu = 0u;
                s->idx = (s->idx + 1u >= LP->n_presets) ? 0u : (s->idx + 1u);
                apply_preset(s->idx);
                draw_banner(s);
                log_line("preset", s->idx);
            }
            live_unlock(s);
            return 0u;
        }
        if (id == KEY_LEFT_REL || id == KEY_RIGHT_REL ||
            id == KEY_UP_REL || id == KEY_DOWN_REL) {
            live_unlock(s);
            return 0u;
        }
        if (id == KEY_ENTER_PRESS) {
            s->armed = 0u;
            s->swallow_enter_rel = 1u;
            clear_banner(s);
            log_line("lock", s->idx);
            live_unlock(s);
            return 0u;
        }
        if (id == 0x15070300u || id == 0x15070190u) {
            draw_banner(s);
        }
        live_unlock(s);
    }
    return live_original_event_push(mgr, ev, notify);
}

__attribute__((section(".text.arri_life"), used)) void live_life(int on) {
    volatile struct live_state *s = LIVE_STATE;
    live_lock(s);
    if (!on) {
        if (s->magic == LIVE_MAGIC) {
            s->armed = 0u;
            s->idx = 0u;
            clear_banner(s);
            apply_preset(0u);
            log_line("live_off", 0u);
        }
        live_unlock(s);
        return;
    }
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) {
        __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
        log_line("n_presets", LP->n_presets);
        live_unlock(s);
        return;
    }
    if (is_universal_payload()) {
        const volatile struct live_target_desc *t = active_target(s);
        if (!t || t->bank_idx >= LP->n_banks || t->bank_idx >= LIVE_MAX_BANKS ||
            (t->bank_idx != 0u && LP->bank_off[t->bank_idx] == 0u)) {
            __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
            log_line("tgt_bad", s->target_idx);
            live_unlock(s);
            return;
        }
        s->bank_idx = (uint8_t)t->bank_idx;
    } else {
        s->bank_idx = 0u;
    }
    if (!oril_header_ok(s)) {
        __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
        log_line("oril_mismatch", 0u);
        live_unlock(s);
        return;
    }
    /* BM-7.3: capture the camera's own CC_TUNING word on the first arm since boot. A re-arm
     * (playback/menu reopened while the mod kept running) keeps the first capture: by then the
     * live word may already belong to a look, and saving it would restore that look as "stock". */
    if (s->magic != LIVE_MAGIC) {
        if (read_cc_tuning(s, &s->cc_stock)) {
            s->cc_stock_valid = 1u;
        } else {
            s->cc_stock = 0xffffu;
            s->cc_stock_valid = 0u;
            log_line("cc_stock_unread", 0u);
        }
    }
    uint32_t init_idx = (s->magic == LIVE_MAGIC && s->idx < LP->n_presets) ? s->idx : 1u;
    __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
    s->armed = LIVE_ARMED;
    s->skip_first_menu = 1u;
    s->swallow_enter_rel = 0u;
    s->idx = init_idx;
    find_osd_maps(s);
    apply_preset(s->idx);
    draw_banner(s);
    __atomic_store_n(&s->magic, LIVE_MAGIC, __ATOMIC_RELEASE);
    log_line("live_on", (s->idx << 16) | (uint32_t)(LP->lut_idx[s->idx] >= 0 && LP->lut_idx[s->idx] < LIVE_MAX_LOOKS ? 1u : 0u));
    live_unlock(s);
}

#endif /* !LIVE_MOVIE */

#ifdef LIVE_MOVIE
/* ---------------- Movie container (BM-3.5) ----------------
 *
 * `movie_payload_generated.h` is written by `bionz-cli pack --target a6400_8257 --mode movie`
 * and is the whole payload contract:
 *   MOVIE_EC_PA / MOVIE_CC_PA / COLOR_B8_PA       physical writes (the dispatcher hands the
 *                                                 color record to its handlers, E9252)
 *   MOVIE_CC_DISPATCH_VA / MOVIE_CC_HOOK_ORIG     the 12-byte patch site and its stock bytes
 *   MOVIE_CC_HOOK_RESUME                          +12, an instruction boundary (E9275)
 *   MOVIE_CC_CTX_OFF                              r1 + 0x0c is the active `cc_out` (E9256)
 *   MOVIE_NAMES / MOVIE_EC / COLOR_B8             per-look tables (BM-3.2 consumes them)
 *
 * This container only installs a pass-through probe: it forwards the dispatcher's first handler
 * by absolute address (the stock `bl` at +6 is PC-relative, so replaying it from the mod would
 * call the wrong target, E9256/E9275), resumes at +12, and records the first MOVIE_NOTE_LIMIT
 * dispatches with the context and the resolved `cc_out`. It does not apply the look tables yet;
 * their write timing is BM-3.2 work. An unknown or out-of-range look count fails closed: the
 * lifecycle leaves the state magic at zero and the hook forwards without logging.
 *
 * The hook is installed by the loader only after the dispatcher still holds
 * MOVIE_CC_HOOK_ORIG (the core's `targets_original` check), so the prologue identity is verified
 * before any byte is patched. */
#include "movie_payload_generated.h"

#define MOVIE_STATE_MAGIC 0x4D564C31u /* "MVC1" */
#define MOVIE_NOTE_LIMIT 8u
#define MOVIE_LOG_PATH "/tmp_bt/mods/movie_film_sims.log"

struct movie_state {
    uint32_t magic;
    uint32_t dispatches;
};
_Static_assert(sizeof(struct movie_state) == 8, "the loader reserves 8 bytes of bss");

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define MV_STATE ((volatile struct movie_state *)__smod_bss)

/* Replay of the dispatcher prologue: the first `bl` is called at its absolute address. */
extern uint32_t movie_original_cc(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
    __attribute__((visibility("hidden")));

static long movie_sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static void movie_log(const char *tag, uint32_t v) {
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
    int fd = (int)movie_sc3(5, (long)MOVIE_LOG_PATH, 0x441, 0644);
    if (fd >= 0) {
        movie_sc3(4, fd, (long)buf, n);
        movie_sc3(6, fd, 0, 0);
    }
}

/* Lifecycle: validate the payload shape, arm the dispatch probe. */
__attribute__((section(".text.arri_life"), used)) void movie_life(int on) {
    volatile struct movie_state *s = MV_STATE;
    if (!on) {
        s->magic = 0u;
        return;
    }
    uint32_t n = MOVIE_N_LOOKS;
    if (n < 1u || n > (uint32_t)MOVIE_LOOK_CAP) {
        s->magic = 0u;
        movie_log("n_looks", n);
        return;
    }
    s->magic = MOVIE_STATE_MAGIC;
    /* Keep the emitted per-look tables in the container (BM-3.2 consumes them). The empty asm
     * makes the addresses live without executing anything; without it the unused const arrays are
     * dropped and the container would ship no payload. */
    __asm__ volatile("" : : "r"(MOVIE_EC), "r"(COLOR_B8), "r"(MOVIE_EC_STOCK),
                     "r"(COLOR_B8_STOCK), "r"(MOVIE_NAMES), "r"(MOVIE_LUT_IDX));
    movie_log("movie_on", (n << 16) | (uint32_t)MOVIE_N_SLOTS);
}

/* Dispatcher entry hook: reproduce the frame setup, call the stock handler absolutely, resume at
 * +12, and log the first few calls. `a1` is the dispatcher context (`r1`); `r1 + MOVIE_CC_CTX_OFF`
 * is the active output record (E9256). The returned value is the stock function's own return. */
__attribute__((section(".text.arri_life"), used))
uint32_t movie_cc_hook(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    volatile struct movie_state *s = MV_STATE;
    uint32_t n = s->dispatches;
    if (s->magic == MOVIE_STATE_MAGIC && n < MOVIE_NOTE_LIMIT &&
        a1 >= 0x00100000u && (a1 & 3u) == 0u && a1 <= 0xffffffffu - (uint32_t)MOVIE_CC_CTX_OFF) {
        uint32_t ctx = a1;
        uint32_t cc = *(const volatile uint32_t *)(uintptr_t)(ctx + (uint32_t)MOVIE_CC_CTX_OFF);
        movie_log("ccdispatch", ctx);
        movie_log("ccout", cc);
        s->dispatches = n + 1u;
    }
    return movie_original_cc(a0, a1, a2, a3);
}

#endif /* LIVE_MOVIE */
