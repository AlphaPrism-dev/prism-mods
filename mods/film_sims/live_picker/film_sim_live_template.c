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

/* Freestanding helpers needed by GCC 13 (-Os / libgcc _dvmd_lnx.o). */
void *memset(void *dst, int c, unsigned int n) {
    unsigned char *p = (unsigned char *)dst;
    while (n--) *p++ = (unsigned char)c;
    return dst;
}
int raise(int sig) {
    (void)sig;
    return 0;
}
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
#define KEY_S1_PRESS        0x15010022u
#define KEY_S2_PRESS        0x15010032u

#define LIVE_TOUCH_CB_PATH  "/tmp_bt/mods/.live_touch_cb"
#define LIVE_TOUCH_MAGIC    0x4C565443u /* "LVTC" */

/* `armed` carries two meanings in one u32:
 *   LIVE_ARMED (1)                = key capture & ribbon visible;
 *   LIVE_DISARMED_BY_PLAYBACK (2) = disarmed by Playback, waiting for KEY_PLAYBACK_RETURN. */
#define LIVE_ARMED 1u
#define LIVE_DISARMED_BY_PLAYBACK 2u

#define LIVE_PIPE_STD      0u
#define LIVE_PIPE_PP8      1u
#define LIVE_PIPE_OTHER_PP 2u

#define LIVE_PIPE_OVR_AUTO 0u
#define LIVE_PIPE_OVR_STD  1u
#define LIVE_PIPE_OVR_PP8  2u

#define PP_GAMMA_SLOG3       12u
#define PP_COLOR_SGAMUT3CINE 11u
#define CC_MODE_A0           0u
#define CC_MODE_A1           1u
#define CC_MODE_A4           4u
#define CC_MODE_B2           17u
#define CC_MODE_SGAMUT3CINE  23u

#define OSD_W 640u
#define OSD_H 480u
/* Measured HUD-free Live View zone (x=68..568, y=188..286): clears left AF/Drive column
 * (x=0..63), right Metering/WB/DRO/Style column (x=576..639), Movie CH1/CH2 audio meters
 * (x=76..312, y=292..340), REC timer (y=350..418), bottom dials/exposure strip (y=382..479),
 * and top shooting status bar (y=0..84). */
#define RIBBON_X 68u
#define RIBBON_Y 188u
#define RIBBON_W 500u
#define RIBBON_H 98u
/* Bottom-left persistent button (x=6, y=434, h=38):
 *   - Before a look is selected (idx == 0): wider high-contrast forefront button (w=128,
 *     x=6..134) so users immediately spot "[FS] FILM SIM" / "[P8] S-LOG3".
 *   - After a look is selected (idx > 0): contracts to a compact pill (w=68, x=6..74) showing
 *     "<num> <3-letter code>" (e.g. "3 CCH", "6 ETE"), completely uncovering Stills shutter speed
 *     (x=78+) and sitting well below Movie CH1/CH2 (y=292..340) and REC 0:01 (y=350..424). */
#define BADGE_X         6u
#define BADGE_Y         434u
#define BADGE_FULL_W    128u
#define BADGE_COMPACT_W 68u
#define BADGE_H         38u
#define LIVE_INTRO_FRAMES 20u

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
    uint8_t grain_override;     /* 0 = recipe default, 1..5 = Off..Strong Large */
    uint8_t hal_override;       /* 0 = recipe default, 1..4 = Off/35mm/NoRemjet/16mm */
    uint8_t peek_stock;         /* 1 = Hold-to-Compare Stock (Off) preview active */
    uint8_t touch_cb_registered;
    uint8_t menu_hidden;        /* 1 while Sony MENU is open */
    uint8_t pre_playback_armed; /* 1 if ribbon was open before Playback */
    uint32_t idle_ticks;
    uint8_t osd_dirty;          /* bit 0 = osd_a, bit 1 = osd_b */
    uint8_t render_hook_seen;   /* 1 once live_render_hook has run */
    uint16_t _pad3;
    uint8_t active_pipe;        /* LIVE_PIPE_STD / LIVE_PIPE_PP8 / LIVE_PIPE_OTHER_PP */
    uint8_t dirty_std;          /* 1 if Standard tables were modified */
    uint8_t dirty_pp8;          /* 1 if PP8 tables were modified */
    uint8_t movie_cc_stock_valid;
    uint8_t movie_cc_stock_b0;
    uint8_t movie_cc_stock_b2;
    uint8_t std_idx;            /* remembered look slot for PP Off */
    uint8_t pp8_idx;            /* remembered look slot for PP8 S-Log3 */
    uint32_t pipe_poll_div;     /* frame divider for ~1 Hz pipeline poll */
    uint32_t last_render_pa;    /* non-matching record PA observed in live_render_hook */
    uint8_t pipe_override;      /* 0 = Auto (live PP read), 1 = Force STD, 2 = Force PP8 */
    uint8_t _pad4[3];
    uint32_t _ext_pad[2];
};
_Static_assert(sizeof(struct live_state) == 96, "live_state header stays 96 bytes");

#define LIVE_MAX_VIEW_IDS 18u
#define LIVE_MAX_BLOCK_IDS 20u
#define LIVE_MAX_DYN_OSD 4u

struct live_ext {
    uint32_t dyn_osd_pa[LIVE_MAX_DYN_OSD];
    uint32_t dyn_osd_va[LIVE_MAX_DYN_OSD];
    uint32_t view_ids_ready;
    uint32_t n_live_views;
    uint32_t n_block_views;
    int32_t  live_view_ids[LIVE_MAX_VIEW_IDS];
    int32_t  block_view_ids[LIVE_MAX_BLOCK_IDS];
    uint32_t ppf_painted_pa;
    uint32_t ppf_last_src_pa;
    uint16_t intro_frames;
    uint8_t  intro_shrunk;
    uint8_t  tiled_drawn_mask; /* bit0=badge, bit1=wide_tail, bit2=ribbon, bit3=std_chips */
    uint8_t  dyn_osd_need_map;
    uint8_t  ppf_logged_mask;  /* bit0=stills ppf_hit logged, bit1=dyn ppf_hit logged */
    uint8_t  ppf_hook_seen;
    uint8_t  movie_lut_flip;   /* toggles 0x00 <-> 0x80 so Create3DLUT repacks RefAdr[0] on every switch */
};
_Static_assert(sizeof(struct live_state) + sizeof(struct live_ext) <= 320, "state + ext fits 320-byte bss");

extern volatile uint32_t live_p_view_mgr_slot __attribute__((visibility("hidden")));
extern volatile uint32_t live_id_gen_get_slot __attribute__((visibility("hidden")));
extern volatile uint32_t live_pa_to_va_slot __attribute__((visibility("hidden")));

static volatile struct live_ext *live_ext_ptr(volatile struct live_state *s) {
    return (volatile struct live_ext *)((volatile uint8_t *)s + sizeof(struct live_state));
}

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

enum live_nav_key {
    LK_NONE = 0,
    LK_ENTER_PRESS,
    LK_ENTER_REL,
    LK_UP_PRESS,
    LK_UP_REL,
    LK_DOWN_PRESS,
    LK_DOWN_REL,
    LK_RIGHT_PRESS,
    LK_RIGHT_REL,
    LK_LEFT_PRESS,
    LK_LEFT_REL,
    LK_MENU_EVENT,
};

static uint32_t active_oril_b8(const volatile struct live_state *s) {
    if (LP->tgt_magic == LIVE_TARGETS_MAGIC && LP->n_targets > 0u && LP->n_targets <= LIVE_MAX_TARGETS && s->target_idx < LP->n_targets) {
        return LP->targets[s->target_idx].oril_b8;
    }
    return LP->oril_b8;
}

static enum live_nav_key classify_nav_key(uint32_t oril_b8, uint32_t id) {
    if (oril_b8 == 0x64696C80u) { /* ILCE-7M3 FW 4.04 */
        switch (id) {
            case 0x15010062u: return LK_ENTER_PRESS;
            case 0x15010061u: return LK_ENTER_REL;
            case 0x15010072u: return LK_UP_PRESS;
            case 0x15010071u: return LK_UP_REL;
            case 0x15010082u: return LK_DOWN_PRESS;
            case 0x15010081u: return LK_DOWN_REL;
            case 0x15010092u: return LK_RIGHT_PRESS;
            case 0x15010091u: return LK_RIGHT_REL;
            case 0x150100a2u: return LK_LEFT_PRESS;
            case 0x150100a1u: return LK_LEFT_REL;
            case 0x15010112u: return LK_MENU_EVENT;
            default: return LK_NONE;
        }
    }
    if (oril_b8 == 0x64588400u) { /* ILCE-7C FW 2.03 */
        switch (id) {
            case 0x15010042u: return LK_ENTER_PRESS;
            case 0x15010041u: return LK_ENTER_REL;
            case 0x15010052u: return LK_UP_PRESS;
            case 0x15010051u: return LK_UP_REL;
            case 0x15010062u: return LK_DOWN_PRESS;
            case 0x15010061u: return LK_DOWN_REL;
            case 0x15010072u: return LK_RIGHT_PRESS;
            case 0x15010071u: return LK_RIGHT_REL;
            case 0x15010082u: return LK_LEFT_PRESS;
            case 0x15010081u: return LK_LEFT_REL;
            case 0x150100f2u: return LK_MENU_EVENT;
            default: return LK_NONE;
        }
    }
    switch (id) {
        case KEY_ENTER_PRESS: return LK_ENTER_PRESS;
        case KEY_ENTER_REL:   return LK_ENTER_REL;
        case KEY_UP_PRESS:    return LK_UP_PRESS;
        case KEY_UP_REL:      return LK_UP_REL;
        case KEY_DOWN_PRESS:  return LK_DOWN_PRESS;
        case KEY_DOWN_REL:    return LK_DOWN_REL;
        case KEY_RIGHT_PRESS: return LK_RIGHT_PRESS;
        case KEY_RIGHT_REL:   return LK_RIGHT_REL;
        case KEY_LEFT_PRESS:  return LK_LEFT_PRESS;
        case KEY_LEFT_REL:    return LK_LEFT_REL;
        case KEY_MENU_EVENT:  return LK_MENU_EVENT;
        default:              return LK_NONE;
    }
}

static int is_picker_event(const volatile struct live_state *s, uint32_t id) {
    if (classify_nav_key(active_oril_b8(s), id) != LK_NONE) return 1;
    switch (id) {
        case KEY_POWER_OFF:
        case KEY_PLAYBACK:
        case KEY_PLAYBACK_RETURN:
        case KEY_S1_PRESS:
        case KEY_S2_PRESS:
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

static int active_ec_is_u16(const volatile struct live_state *s) {
    if (is_universal_payload()) {
        if (s->target_idx >= LP->n_targets || s->target_idx >= LIVE_MAX_TARGETS) return 0;
        return LP->tgt_ec_is_u16[s->target_idx] != 0u;
    }
    return LP->ec_is_u16 != 0u;
}

static const volatile struct live_movie_target_desc *active_movie_target(
    const volatile struct live_state *s) {
    if (LP->movie_magic != LIVE_MOVIE_MAGIC) return 0;
    if (is_universal_payload()) {
        if (s->target_idx >= LP->n_targets || s->target_idx >= LIVE_MAX_TARGETS) return 0;
        return &LP->movie_targets[s->target_idx];
    }
    return &LP->movie_targets[0];
}

typedef int32_t (*id_gen_fn_t)(const char *);

static void add_view_id(id_gen_fn_t fn, volatile int32_t *arr, volatile uint32_t *cnt,
                        uint32_t cap, const char *name) {
    uint32_t n = *cnt;
    if (n >= cap) return;
    int32_t id = fn(name);
    if (id > 0) {
        arr[n] = id;
        *cnt = n + 1u;
    }
}

static void init_view_ids(volatile struct live_state *s) {
    volatile struct live_ext *ext = live_ext_ptr(s);
    if (ext->view_ids_ready) return;
    uint32_t pvm = live_p_view_mgr_slot;
    uint32_t ig = live_id_gen_get_slot;
    if (pvm < 0x00100000u || (pvm & 3u) != 0u || ig < 0x00100000u || (ig & 1u) == 0u) return;
    id_gen_fn_t fn = (id_gen_fn_t)(uintptr_t)ig;
    ext->n_live_views = 0u;
    ext->n_block_views = 0u;
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STLREC");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_AUTO");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_CLASSIC");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_PNTL");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_SCN");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_SMILE_AUTO");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_SMILE_CLASSIC");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/STL_REC_SMILE_SCN");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/MOVIE_REC_PATCH");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/MOV_REC_PATCH");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/MOVIE_EXP_MODE");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/MOTIONVIDEO");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/INTERVALSHOOT");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/PANORAMA_STL");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/CONT_PRIORITY_EXP_MODE");
    add_view_id(fn, ext->live_view_ids, &ext->n_live_views, LIVE_MAX_VIEW_IDS, "view/IRSHOOTING");

    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/GLOBAL_MENU");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/SETTINGMENUX");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/BASE_MENU");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/_KMENU");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/FNMENU");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/QUICK_NAVI");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/SINGLEPB");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/SINGLEPB_4K");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/INDEX_PLAYBACK");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/MOVIEPB");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/ZOOM_PB");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/OPEN_PLAYBACK");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/PANORAMAPB");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/3DPB");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/PLAYING_MEDIA");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/MODE_DIAL_GUIDE");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/DRIVE_MODE");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/CAMERA_AF_MODE");
    add_view_id(fn, ext->block_view_ids, &ext->n_block_views, LIVE_MAX_BLOCK_IDS, "view/FOCUSMODE");
    ext->view_ids_ready = 1u;
}

static int query_live_view_state(volatile struct live_state *s) {
    volatile struct live_ext *ext = live_ext_ptr(s);
    if (!ext->view_ids_ready || ext->n_live_views == 0u) return -1;
    uint32_t pvm = live_p_view_mgr_slot;
    if (pvm < 0x00100000u || (pvm & 3u) != 0u) return -1;
    uint32_t vm = *(const volatile uint32_t *)(uintptr_t)pvm;
    if (vm < 0x00100000u || (vm & 3u) != 0u) return -1;
    int32_t count = *(const volatile int32_t *)(uintptr_t)vm;
    uint32_t slots = *(const volatile uint32_t *)(uintptr_t)(vm + 0x20u);
    if (count <= 0 || count > 64 || slots < 0x00100000u || (slots & 3u) != 0u) return -1;
    int has_live = 0;
    for (int32_t i = 0; i < count; i++) {
        uint32_t slot = slots + (uint32_t)i * 16u;
        uint32_t view_ptr = *(const volatile uint32_t *)(uintptr_t)(slot + 4u);
        if (!view_ptr) continue;
        int32_t vid = *(const volatile int32_t *)(uintptr_t)(slot + 8u);
        for (uint32_t b = 0; b < ext->n_block_views; b++) {
            if (vid == ext->block_view_ids[b]) return 0;
        }
        for (uint32_t l = 0; l < ext->n_live_views; l++) {
            if (vid == ext->live_view_ids[l]) {
                has_live = 1;
                break;
            }
        }
    }
    return has_live ? 1 : 0;
}

/* The OSD framebuffers are found by their mapping base (for example 0x23a80000), which the
 * target profile carries, plus any dynamic 640x480 RGBA4444 PA observed in render_hook.
 * Scan into locals and commit at the end so concurrent live_render_hook never observes a
 * transient zero VA mid-scan. */
static void find_osd_maps(volatile struct live_state *s) {
    volatile struct live_ext *ext = live_ext_ptr(s);
    uint32_t new_a = 0u;
    uint32_t new_b = 0u;
    uint32_t new_d[LIVE_MAX_DYN_OSD] = { 0u, 0u, 0u, 0u };
    uint32_t dyn[LIVE_MAX_DYN_OSD];
    int any_dyn = 0;
    for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
        dyn[k] = ext->dyn_osd_pa[k];
        if (dyn[k] != 0u) any_dyn = 1;
    }
    uint32_t osd_a_pa = active_osd_a_pa(s);
    uint32_t osd_b_pa = active_osd_b_pa(s);
    if (osd_a_pa == 0u && osd_b_pa == 0u && !any_dyn) {
        s->osd_a = 0u;
        s->osd_b = 0u;
        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) ext->dyn_osd_va[k] = 0u;
        ext->dyn_osd_need_map = 0u;
        return;
    }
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
            if (osd_a_pa != 0u && pgoff == osd_a_pa) new_a = lo;
            if (osd_b_pa != 0u && pgoff == osd_b_pa) new_b = lo;
            for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
                if (dyn[k] != 0u && pgoff == dyn[k]) new_d[k] = lo;
            }
        }
    }
    sc3(6, fd, 0, 0);
    s->osd_a = new_a;
    s->osd_b = new_b;
    for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
        ext->dyn_osd_va[k] = new_d[k];
    }
    ext->dyn_osd_need_map = 0u;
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
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101000, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 1, 1, fd, (long)(ORIL_BASE >> 12));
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
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101000, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 1, 1, fd, (long)(pa >> 12));
    int ok = 0;
    if (!(m < 0 && m > -4096)) {
        *out = *(volatile uint16_t *)(m + (pa & 0xfffu));
        ok = 1;
        sc3(91, m, 4096, 0);
    }
    sc3(6, fd, 0, 0);
    return ok;
}

static int read_u32_fd(int fd, uint32_t pa, uint32_t *out) {
    if (!pa_in_range(pa) || (pa & 3u) != 0u || (pa & 0xfffu) > 0xffcu || pa > PA_MAX - 4u) return 0;
    long m = sc6(192, 0, 4096, 1, 1, fd, (long)(pa >> 12));
    if (m < 0 && m > -4096) return 0;
    *out = *(volatile uint32_t *)(m + (pa & 0xfffu));
    sc3(91, m, 4096, 0);
    return 1;
}

static int read_u8_fd(int fd, uint32_t pa, uint8_t *out) {
    if (!pa_in_range(pa) || pa >= PA_MAX) return 0;
    long m = sc6(192, 0, 4096, 1, 1, fd, (long)(pa >> 12));
    if (m < 0 && m > -4096) return 0;
    *out = *(volatile uint8_t *)(m + (pa & 0xfffu));
    sc3(91, m, 4096, 0);
    return 1;
}

static int read_movie_lutmode(uint32_t pa, volatile uint8_t *b0, volatile uint8_t *b2) {
    if (!pa_in_range(pa) || (pa & 0xfffu) > 0xffdu || pa > PA_MAX - 3u) return 0;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101000, 0);
    if (fd < 0) return 0;
    long m = sc6(192, 0, 4096, 1, 1, fd, (long)(pa >> 12));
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

static void write_movie_lutmode(int fd, uint32_t pa, uint8_t b0, uint8_t b2) {
    if (!pa_in_range(pa) || (pa & 0xfffu) > 0xffdu || pa > PA_MAX - 3u) return;
    long m = sc6(192, 0, 4096, 3, 1, fd, (long)(pa >> 12));
    if (m < 0 && m > -4096) return;
    uint32_t off = pa & 0xfffu;
    *(volatile uint8_t *)(m + off) = b0;
    *(volatile uint8_t *)(m + off + 2u) = b2;
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, m, 4096, 0);
}

static int has_pp8_target(const volatile struct live_state *s) {
    const volatile struct live_movie_target_desc *mt = active_movie_target(s);
    return mt && pa_in_range(mt->record31_ec_pa) && pa_in_range(mt->color_b8_pa) &&
           pa_in_range(mt->movie_cc_pa);
}

static uint8_t read_hw_pipeline(const volatile struct live_state *s, uint32_t *raw_out) {
    if (raw_out) *raw_out = 0xffffffffu;
    const volatile struct live_movie_target_desc *mt = active_movie_target(s);
    if (!mt || !pa_in_range(mt->pp_mode_pa) || !pa_in_range(mt->pp_color_mode_pa) ||
        !pa_in_range(mt->pp_gamma_type_pa) || !pa_in_range(mt->record31_ec_pa) ||
        !pa_in_range(mt->color_b8_pa) || !pa_in_range(mt->movie_cc_pa)) {
        return LIVE_PIPE_STD;
    }
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101000, 0);
    if (fd < 0) return s->active_pipe <= LIVE_PIPE_OTHER_PP ? s->active_pipe : LIVE_PIPE_STD;
    uint32_t pp_mode = 0u, pp_color = 0u;
    uint8_t pp_gamma = 0u;
    int ok = 0;
    uint32_t pg = mt->pp_mode_pa >> 12;
    if ((mt->pp_color_mode_pa >> 12) == pg && (mt->pp_gamma_type_pa >> 12) == pg &&
        (mt->pp_mode_pa & 3u) == 0u && (mt->pp_color_mode_pa & 3u) == 0u) {
        long m = sc6(192, 0, 4096, 1, 1, fd, (long)pg);
        if (!(m < 0 && m > -4096)) {
            pp_mode = *(volatile uint32_t *)(m + (mt->pp_mode_pa & 0xfffu));
            pp_color = *(volatile uint32_t *)(m + (mt->pp_color_mode_pa & 0xfffu));
            pp_gamma = *(volatile uint8_t *)(m + (mt->pp_gamma_type_pa & 0xfffu));
            sc3(91, m, 4096, 0);
            ok = 1;
        }
    } else {
        ok = read_u32_fd(fd, mt->pp_mode_pa, &pp_mode) &&
             read_u32_fd(fd, mt->pp_color_mode_pa, &pp_color) &&
             read_u8_fd(fd, mt->pp_gamma_type_pa, &pp_gamma);
    }
    sc3(6, fd, 0, 0);
    if (!ok) return s->active_pipe <= LIVE_PIPE_OTHER_PP ? s->active_pipe : LIVE_PIPE_STD;
    if (raw_out) {
        *raw_out = ((pp_mode & 0xffffu) << 16) | ((pp_color & 0xffu) << 8) | (uint32_t)pp_gamma;
    }
    if (pp_mode == 0u) return LIVE_PIPE_STD;
    if (pp_gamma == PP_GAMMA_SLOG3 && pp_color == PP_COLOR_SGAMUT3CINE) return LIVE_PIPE_PP8;
    return LIVE_PIPE_OTHER_PP;
}

static uint8_t detect_hw_pipeline(const volatile struct live_state *s) {
    return read_hw_pipeline(s, 0);
}

static uint8_t detect_pipeline(const volatile struct live_state *s) {
    if (s->pipe_override == LIVE_PIPE_OVR_STD) return LIVE_PIPE_STD;
    if (s->pipe_override == LIVE_PIPE_OVR_PP8) return has_pp8_target(s) ? LIVE_PIPE_PP8 : LIVE_PIPE_STD;
    return detect_hw_pipeline(s);
}

static void write_movie_lutmode_active(int fd, volatile struct live_state *s, uint32_t pa) {
    volatile struct live_ext *ext = live_ext_ptr(s);
    uint8_t lm = ext->movie_lut_flip ? 0x80u : 0x00u;
    ext->movie_lut_flip ^= 0x80u;
    write_movie_lutmode(fd, pa, lm, lm);
}

static void write_cc_buf(int fd, uint32_t idx_pa, uint32_t copy2_pa, const volatile int16_t *mat) {
    int16_t strided[18];
    for (int r = 0; r < 3; r++) {
        strided[r * 6 + 0] = mat[r * 3 + 0];
        strided[r * 6 + 1] = mat[r * 3 + 1];
        strided[r * 6 + 2] = mat[r * 3 + 2];
        strided[r * 6 + 3] = 0;
        strided[r * 6 + 4] = 0;
        strided[r * 6 + 5] = 0;
    }
    if (idx_pa >= 0xd4u && pa_in_range(idx_pa - 0xd4u)) {
        write_table(fd, idx_pa - 0xd4u, 18, 2, strided);
    }
    write_table(fd, idx_pa + 0x50u, 9, 2, mat);
    write_table(fd, copy2_pa, 9, 2, mat);
}

static void write_cc_double_buf(int fd, const volatile struct live_movie_target_desc *mt,
                                uint8_t active_buf, const volatile int16_t *mat0,
                                const volatile int16_t *mat1) {
    uint32_t a_idx = active_buf ? mt->cc_out1_idx_pa : mt->cc_out0_idx_pa;
    uint32_t a_cp2 = active_buf ? mt->cc_out1_copy2_pa : mt->cc_out0_copy2_pa;
    uint32_t i_idx = active_buf ? mt->cc_out0_idx_pa : mt->cc_out1_idx_pa;
    uint32_t i_cp2 = active_buf ? mt->cc_out0_copy2_pa : mt->cc_out1_copy2_pa;
    const volatile int16_t *a_mat = active_buf ? mat1 : mat0;
    const volatile int16_t *i_mat = active_buf ? mat0 : mat1;
    /* Race-free double-buffer update: inactive -> active -> inactive. */
    if (i_mat) write_cc_buf(fd, i_idx, i_cp2, i_mat);
    if (a_mat) write_cc_buf(fd, a_idx, a_cp2, a_mat);
    if (i_mat) write_cc_buf(fd, i_idx, i_cp2, i_mat);
}

static uint8_t read_cc_active_buf(int fd, const volatile struct live_movie_target_desc *mt) {
    uint8_t active_buf = 0u;
    if (pa_in_range(mt->cc_buf_idx_pa)) {
        uint8_t b = 0u;
        if (read_u8_fd(fd, mt->cc_buf_idx_pa, &b)) active_buf = b & 1u;
    }
    return active_buf;
}

static int cc_pair_valid(const volatile struct live_movie_target_desc *mt) {
    return mt && pa_in_range(mt->cc_out0_idx_pa) && pa_in_range(mt->cc_out0_copy2_pa) &&
           pa_in_range(mt->cc_out1_idx_pa) && pa_in_range(mt->cc_out1_copy2_pa);
}

static void write_b8_and_live_cc(int fd, const volatile struct live_movie_target_desc *mt,
                                 const volatile int16_t *mat) {
    write_table(fd, mt->color_b8_pa, 9, 2, mat);
    if (mt->color_b8_pa == 0x044DFC6Eu) {
        /* ILCE-7C FW 2.03: the live S-Gamut3.Cine cc_out relaxes toward B-table slot 6
         * (color_b8_pa - 2*18), not slot 8. Drive that slot too; stock restores its original. */
        static const int16_t b6_stock_a7c[9] = {1229, -50, -155, -17, 1060, -19, 35, -209, 1198};
        write_table(fd, mt->color_b8_pa - 36u, 9, 2, mat == LP->b8_stock ? b6_stock_a7c : mat);
    }
    if (!cc_pair_valid(mt)) return;
    uint8_t idx0 = 0xffu, idx1 = 0xffu;
    if (!read_u8_fd(fd, mt->cc_out0_idx_pa, &idx0)) idx0 = 0xffu;
    if (!read_u8_fd(fd, mt->cc_out1_idx_pa, &idx1)) idx1 = 0xffu;
    {
        /* PP8 diagnostic: dump the active buffer's live 3x3 (copy1) before we overwrite it. */
        uint8_t ab = read_cc_active_buf(fd, mt);
        uint32_t a_idx_pa = ab ? mt->cc_out1_idx_pa : mt->cc_out0_idx_pa;
        uint32_t w[5];
        for (uint32_t k = 0u; k < 5u; k++) w[k] = 0xffffffffu;
        for (uint32_t k = 0u; k < 5u; k++) {
            uint32_t pa = a_idx_pa + 0x50u + k * 4u;
            if (pa & 3u) break;
            (void)read_u32_fd(fd, pa, &w[k]);
        }
        log_line("pp8_buf", ((uint32_t)ab << 16) | ((uint32_t)idx1 << 8) | (uint32_t)idx0);
        for (uint32_t k = 0u; k < 5u; k++) log_line("pp8_prev", w[k]);
        uint32_t src_w = 0xffffffffu;
        (void)read_u32_fd(fd, mt->color_b8_pa & ~3u, &src_w);
        log_line("pp8_b8src", src_w);
    }
    const volatile int16_t *m0 = (idx0 == CC_MODE_SGAMUT3CINE) ? mat : 0;
    const volatile int16_t *m1 = (idx1 == CC_MODE_SGAMUT3CINE) ? mat : 0;
    if (!m0 && !m1) {
        log_line("cc_b8_miss", ((uint32_t)read_cc_active_buf(fd, mt) << 16) | ((uint32_t)idx1 << 8) | (uint32_t)idx0);
        return;
    }
    write_cc_double_buf(fd, mt, read_cc_active_buf(fd, mt), m0, m1);
    log_line("cc_b8_live", ((uint32_t)(m1 != 0) << 1) | (uint32_t)(m0 != 0));
}

static const volatile int16_t *std_mat_for_cc_idx(uint8_t idx, const volatile int16_t *a0,
                                                   const volatile int16_t *a1,
                                                   const volatile int16_t *b2) {
    if (idx == CC_MODE_A0 || idx == CC_MODE_A4) return a0;
    if (idx == CC_MODE_A1) return a1;
    if (idx == CC_MODE_B2) return b2;
    return 0;
}

static void write_std_live_cc(int fd, const volatile struct live_movie_target_desc *mt, uint32_t a0_src_pa,
                              const volatile int16_t *a0, const volatile int16_t *a1,
                              const volatile int16_t *b2) {
    if (!cc_pair_valid(mt)) return;
    uint8_t idx0 = 0xffu, idx1 = 0xffu;
    if (!read_u8_fd(fd, mt->cc_out0_idx_pa, &idx0)) idx0 = 0xffu;
    if (!read_u8_fd(fd, mt->cc_out1_idx_pa, &idx1)) idx1 = 0xffu;
    const volatile int16_t *m0 = std_mat_for_cc_idx(idx0, a0, a1, b2);
    const volatile int16_t *m1 = std_mat_for_cc_idx(idx1, a0, a1, b2);
    if (!m0 && !m1) {
        log_line("cc_std_miss", ((uint32_t)read_cc_active_buf(fd, mt) << 16) | ((uint32_t)idx1 << 8) | (uint32_t)idx0);
        return;
    }
    {
        uint8_t ab = read_cc_active_buf(fd, mt);
        uint32_t a_idx_pa = ab ? mt->cc_out1_idx_pa : mt->cc_out0_idx_pa;
        uint32_t prev = 0u;
        (void)read_u32_fd(fd, a_idx_pa + 0x50u, &prev);
        const volatile int16_t *wm = ab ? m1 : m0;
        log_line("cc_prev", ((prev & 0xffffu) << 16) | (wm ? ((uint32_t)(uint16_t)wm[0]) : 0xffffu));
    }
    write_cc_double_buf(fd, mt, read_cc_active_buf(fd, mt), m0, m1);
    /* Movie Standard (cc idx 4) is derived from A-table slot 4: update the source slot too. */
    if (m0 && idx0 == CC_MODE_A4 && a0_src_pa) write_table(fd, a0_src_pa + 4u * 18u, 9, 2, m0);
    log_line("cc_std_live", ((uint32_t)idx1 << 8) | (uint32_t)idx0);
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

static void publish_state(volatile struct live_state *s, uint32_t slot) {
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
    if (s->hal_override > 0u && s->hal_override <= 4u) {
        static const uint8_t hal_map[5] = { 4u, 4u, 0u, 1u, 2u };
        cfg[0] = hal_map[s->hal_override];
    }
    if (s->grain_override > 0u && s->grain_override <= 5u) {
        cfg[2] = (uint8_t)(s->grain_override - 1u);
    }
    if (frs_publish(FRS_DEFAULT_PATH, slot, cfg) == 0) {
        log_line("frs_pub", slot);
    }
#else
    (void)s;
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

static void write_owner_marker(char owner) {
    int ofd = (int)sc3(5, (long)"/tmp_bt/mods/refadr_owner.bin", 0x241, 0644);
    if (ofd >= 0) {
        sc3(4, ofd, (long)&owner, 1);
        sc3(6, ofd, 0, 0);
    }
}

static void write_ec_table(int fd, uint32_t pa, int is_u16, const volatile uint32_t *src) {
    if (!is_u16) {
        write_table(fd, pa, 96, 4, src);
        return;
    }
    uint16_t tmp[96];
    for (int i = 0; i < 96; i++) {
        uint32_t v = src[i];
        if (v > 0xffffu) {
            write_fail(pa);
            return;
        }
        tmp[i] = (uint16_t)v;
    }
    write_table(fd, pa, 96, 2, tmp);
}

static void restore_std_tables(int fd, volatile struct live_state *s) {
    if (!s->dirty_std) return;
    const volatile struct live_target_desc *tgt = active_target(s);
    const volatile struct live_sensor_bank *eb = active_ext_bank(s);
    uint32_t ec_pa = tgt ? tgt->ec_gamma_pa : LP->ec_gamma_pa;
    uint32_t fc_pa = tgt ? tgt->fc_gamma_pa : LP->fc_gamma_pa;
    uint32_t a0_pa = tgt ? tgt->color_a0_pa : LP->color_a0_pa;
    uint32_t a1_pa = tgt ? tgt->color_a1_pa : LP->color_a1_pa;
    uint32_t b2_pa = tgt ? tgt->color_b2_pa : LP->color_b2_pa;
    uint32_t cc_pa = tgt ? tgt->cc_tuning_pa : LP->cc_tuning_pa;
    uint32_t ref_pa = tgt ? tgt->refadr0_pa : LP->refadr0_pa;
    uint16_t cc_off = s->cc_stock_valid ? s->cc_stock : 0xffffu;
    const volatile int16_t *a0_st = eb ? eb->a0_stock : LP->a0_stock;
    const volatile int16_t *a1_st = eb ? eb->a1_stock : LP->a1_stock;
    const volatile int16_t *b2_st = eb ? eb->b2_stock : LP->b2_stock;
    write_ec_table(fd, ec_pa, active_ec_is_u16(s), eb ? eb->ec_stock : LP->ec_stock);
    write_table(fd, fc_pa, 96, 2, eb ? eb->fc_stock : LP->fc_stock);
    write_table(fd, a0_pa, 9, 2, a0_st);
    write_table(fd, a1_pa, 9, 2, a1_st);
    write_table(fd, b2_pa, 9, 2, b2_st);
    write_refadr(fd, ref_pa, cc_pa, 0, 0, cc_off);
    const volatile struct live_movie_target_desc *mt = active_movie_target(s);
    write_std_live_cc(fd, mt, a0_pa, a0_st, a1_st, b2_st);
    if (mt && pa_in_range(mt->movie_cc_pa) && s->movie_cc_stock_valid) {
        write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
    }
    s->dirty_std = 0u;
}

static void restore_pp8_tables(int fd, volatile struct live_state *s) {
    if (!s->dirty_pp8) return;
    const volatile struct live_target_desc *tgt = active_target(s);
    const volatile struct live_movie_target_desc *mt = active_movie_target(s);
    uint32_t ref_pa = tgt ? tgt->refadr0_pa : LP->refadr0_pa;
    if (mt && pa_in_range(mt->record31_ec_pa) && pa_in_range(mt->color_b8_pa) &&
        pa_in_range(mt->movie_cc_pa)) {
        if (s->movie_cc_stock_valid) {
            write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
        }
        write_table(fd, ref_pa, 1215, 1, 0);
        write_ec_table(fd, mt->record31_ec_pa, active_ec_is_u16(s), LP->slog3_ec_stock);
        write_b8_and_live_cc(fd, mt, LP->b8_stock);
    }
    s->dirty_pp8 = 0u;
}

static void restore_all_stock(volatile struct live_state *s) {
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) return;
    const volatile struct live_target_desc *tgt = active_target(s);
    if (is_universal_payload() && !tgt) return;
    const volatile struct live_sensor_bank *eb = active_ext_bank(s);
    if (s->bank_idx != 0u && !eb) return;
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return;
    update_status(s, 0u);
    publish_state(s, 0u);
    s->dirty_std = 1u; /* force clean Standard table + RefAdr[0] restore on Stock / Power Off */
    restore_std_tables(fd, s);
    restore_pp8_tables(fd, s);
    sc3(6, fd, 0, 0);
}

static void apply_preset(uint32_t idx) {
    /* Slot 0 is "Stock (Off)": fewer than two entries means there is nothing to cycle, and more
     * than the arrays hold would read past the payload. */
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) return;
    if (idx >= LP->n_presets) return;
    volatile struct live_state *s = LIVE_STATE;
    const volatile struct live_target_desc *tgt = active_target(s);
    if (is_universal_payload() && !tgt) return;
    const volatile struct live_sensor_bank *eb = active_ext_bank(s);
    if (s->bank_idx != 0u && !eb) return;

    if (s->active_pipe == LIVE_PIPE_OTHER_PP) {
        if (s->dirty_std || s->dirty_pp8) {
            int rfd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
            if (rfd >= 0) {
                restore_std_tables(rfd, s);
                restore_pp8_tables(rfd, s);
                sc3(6, rfd, 0, 0);
            }
        }
        update_status(s, 0u);
        return;
    }

    uint32_t ref_pa = tgt ? tgt->refadr0_pa : LP->refadr0_pa;
    if (s->active_pipe == LIVE_PIPE_PP8) {
        const volatile struct live_movie_target_desc *mt = active_movie_target(s);
        if (!mt || !pa_in_range(mt->record31_ec_pa) || !pa_in_range(mt->color_b8_pa) ||
            !pa_in_range(mt->movie_cc_pa)) {
            return;
        }
        if (!s->peek_stock) s->pp8_idx = (uint8_t)idx;
        update_status(s, idx);
        if (idx == 0u && !s->dirty_pp8 && !s->dirty_std) {
            return;
        }
        int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
        if (fd < 0) return;
        restore_std_tables(fd, s);
        write_owner_marker('M');
        if (idx == 0u) {
            if (s->movie_cc_stock_valid) {
                write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
            }
            write_table(fd, ref_pa, 1215, 1, 0);
            write_ec_table(fd, mt->record31_ec_pa, active_ec_is_u16(s), LP->slog3_ec_stock);
            write_b8_and_live_cc(fd, mt, LP->b8_stock);
            s->dirty_pp8 = 0u;
        } else {
            uint32_t p = idx - 1u;
            write_ec_table(fd, mt->record31_ec_pa, active_ec_is_u16(s), LP->slog3_ec[p]);
            write_b8_and_live_cc(fd, mt, LP->b8[p]);
            if (LP->slog3_lut_enabled[p]) {
                write_table(fd, ref_pa, 1215, 1, LP->slog3_refadr[p]);
                write_movie_lutmode_active(fd, s, mt->movie_cc_pa);
            } else {
                if (s->movie_cc_stock_valid) {
                    write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
                }
                write_table(fd, ref_pa, 1215, 1, 0);
            }
            s->dirty_pp8 = 1u;
        }
        sc3(6, fd, 0, 0);
        return;
    }

    /* LIVE_PIPE_STD: Photo (PP Off) and Movie Standard (PP Off). */
    uint16_t cc_off = s->cc_stock_valid ? s->cc_stock : 0xffffu;
    uint16_t cc_want = cc_off;
    if (!s->peek_stock) s->std_idx = (uint8_t)idx;
    update_status(s, idx);
    /* M4: atomically publish this slot's packed `film_post_cfg` for Follow-mode consumers. */
    publish_state(s, idx);
    if (idx == 0u && !s->dirty_std && !s->dirty_pp8) {
        return;
    }
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (fd < 0) return;
    restore_pp8_tables(fd, s);
    write_owner_marker('P');

    uint32_t ec_pa = tgt ? tgt->ec_gamma_pa : LP->ec_gamma_pa;
    uint32_t fc_pa = tgt ? tgt->fc_gamma_pa : LP->fc_gamma_pa;
    uint32_t a0_pa = tgt ? tgt->color_a0_pa : LP->color_a0_pa;
    uint32_t a1_pa = tgt ? tgt->color_a1_pa : LP->color_a1_pa;
    uint32_t b2_pa = tgt ? tgt->color_b2_pa : LP->color_b2_pa;
    uint32_t cc_pa = tgt ? tgt->cc_tuning_pa : LP->cc_tuning_pa;
    const volatile struct live_movie_target_desc *mt = active_movie_target(s);
    if (idx == 0u) {
        const volatile int16_t *a0_st = eb ? eb->a0_stock : LP->a0_stock;
        const volatile int16_t *a1_st = eb ? eb->a1_stock : LP->a1_stock;
        const volatile int16_t *b2_st = eb ? eb->b2_stock : LP->b2_stock;
        write_ec_table(fd, ec_pa, active_ec_is_u16(s), eb ? eb->ec_stock : LP->ec_stock);
        write_table(fd, fc_pa, 96, 2, eb ? eb->fc_stock : LP->fc_stock);
        write_table(fd, a0_pa, 9, 2, a0_st);
        write_table(fd, a1_pa, 9, 2, a1_st);
        write_table(fd, b2_pa, 9, 2, b2_st);
        write_refadr(fd, ref_pa, cc_pa, 0, 0, cc_off);
        write_std_live_cc(fd, mt, a0_pa, a0_st, a1_st, b2_st);
        if (mt && pa_in_range(mt->movie_cc_pa) && s->movie_cc_stock_valid) {
            write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
        }
        s->dirty_std = 0u;
    } else {
        uint32_t p = idx - 1u;
        const volatile int16_t *a0_sim = eb ? eb->a0[p] : LP->a0[p];
        const volatile int16_t *a1_sim = eb ? eb->a1[p] : LP->a1[p];
        const volatile int16_t *b2_sim = eb ? eb->b2[p] : LP->b2[p];
        write_ec_table(fd, ec_pa, active_ec_is_u16(s), eb ? eb->ec[p] : LP->ec[p]);
        write_table(fd, fc_pa, 96, 2, eb ? eb->fc[p] : LP->fc[p]);
        write_table(fd, a0_pa, 9, 2, a0_sim);
        write_table(fd, a1_pa, 9, 2, a1_sim);
        write_table(fd, b2_pa, 9, 2, b2_sim);
        write_std_live_cc(fd, mt, a0_pa, a0_sim, a1_sim, b2_sim);
        int8_t li = LP->lut_idx[idx];
        int refadr_on = (li >= 0 && (uint32_t)li < (uint32_t)LIVE_MAX_LOOKS) ? 1 : 0;
        const volatile uint8_t *lut_ptr = refadr_on ? (eb ? eb->refadr[li] : LP->refadr[li]) : 0;
        write_refadr(fd, ref_pa, cc_pa, refadr_on, lut_ptr, cc_off);
        if (mt && pa_in_range(mt->movie_cc_pa)) {
            if (refadr_on) {
                write_movie_lutmode_active(fd, s, mt->movie_cc_pa);
            } else if (s->movie_cc_stock_valid) {
                write_movie_lutmode(fd, mt->movie_cc_pa, s->movie_cc_stock_b0, s->movie_cc_stock_b2);
            }
        }
        cc_want = refadr_on ? 0u : cc_off;
        s->dirty_std = 1u;
    }
    sc3(6, fd, 0, 0);
    verify_cc_write(s, cc_want);
}

static int sync_pipeline(volatile struct live_state *s, int apply_on_change) {
    uint8_t np = detect_pipeline(s);
    if (np == s->active_pipe) return 0;
    if (s->active_pipe == LIVE_PIPE_STD && s->idx < LP->n_presets) {
        s->std_idx = (uint8_t)s->idx;
    } else if (s->active_pipe == LIVE_PIPE_PP8 && s->idx < LP->n_presets) {
        s->pp8_idx = (uint8_t)s->idx;
    }
    if (s->dirty_std || s->dirty_pp8) {
        int fd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
        if (fd >= 0) {
            restore_std_tables(fd, s);
            restore_pp8_tables(fd, s);
            sc3(6, fd, 0, 0);
        }
    }
    s->active_pipe = np;
    s->peek_stock = 0u;
    if (np == LIVE_PIPE_STD) {
        s->idx = (s->std_idx < LP->n_presets) ? s->std_idx : 0u;
    } else if (np == LIVE_PIPE_PP8) {
        s->idx = (s->pp8_idx < LP->n_presets) ? s->pp8_idx : 0u;
    }
    log_line("pipe_switch", ((uint32_t)np << 16) | s->idx);
    if (apply_on_change && np != LIVE_PIPE_OTHER_PP &&
        (s->idx != 0u || s->dirty_std || s->dirty_pp8)) {
        apply_preset(s->idx);
    } else if (np == LIVE_PIPE_OTHER_PP || s->idx == 0u) {
        update_status(s, s->idx);
    }
    return 1;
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

struct osd_canvas {
    volatile uint16_t *fb16;
    volatile uint32_t *fb32;
    uint8_t tiled;
    uint8_t flip;
    uint8_t fmt32;
};

static inline void osd_put_px(const struct osd_canvas *cv, uint32_t x, uint32_t y, uint16_t col) {
    if (!cv->tiled) {
        cv->fb16[y * OSD_W + x] = col;
        return;
    }
    uint32_t sy = cv->flip ? (OSD_H - 1u - y) : y;
    uint32_t lx = x & 7u;
    uint32_t ly = sy & 7u;
    uint32_t m = (lx & 1u) | ((ly & 1u) << 1)
               | ((lx & 2u) << 1) | ((ly & 2u) << 2)
               | ((lx & 4u) << 2) | ((ly & 4u) << 3);
    uint32_t idx = (((sy >> 3) * (OSD_W >> 3) + (x >> 3)) << 6) | m;
    if (cv->fmt32) {
        uint32_t r = ((col >> 12) & 0xfu) * 0x11u;
        uint32_t g = ((col >>  8) & 0xfu) * 0x11u;
        uint32_t b = ((col >>  4) & 0xfu) * 0x11u;
        uint32_t a = ( col        & 0xfu) * 0x11u;
        cv->fb32[idx] = (r << 24) | (g << 16) | (b << 8) | a;
    } else {
        cv->fb16[idx] = col;
    }
}

static void osd_clear_rect(const struct osd_canvas *cv, uint32_t x0, uint32_t y0,
                           uint32_t w, uint32_t h) {
    if (w == 0u || h == 0u) return;
    if (!cv->tiled && (x0 & 1u) == 0u && (w & 1u) == 0u) {
        for (uint32_t y = y0; y < y0 + h; y++) {
            volatile uint32_t *row32 = (volatile uint32_t *)(cv->fb16 + y * OSD_W + x0);
            for (uint32_t i = 0u; i < (w >> 1); i++) {
                row32[i] = 0u;
            }
        }
        return;
    }
    if (!cv->tiled) {
        for (uint32_t y = y0; y < y0 + h; y++) {
            for (uint32_t x = x0; x < x0 + w; x++) {
                cv->fb16[y * OSD_W + x] = 0u;
            }
        }
        return;
    }
    uint32_t x1 = x0 + w;
    uint32_t y1 = y0 + h;
    uint32_t sy0 = cv->flip ? (OSD_H - y1) : y0;
    uint32_t sy1 = cv->flip ? (OSD_H - y0) : y1;
    uint32_t ty0 = sy0 >> 3;
    uint32_t ty1 = (sy1 - 1u) >> 3;
    uint32_t tx0 = x0 >> 3;
    uint32_t tx1 = (x1 - 1u) >> 3;
    for (uint32_t ty = ty0; ty <= ty1; ty++) {
        uint32_t by0 = ty << 3;
        for (uint32_t tx = tx0; tx <= tx1; tx++) {
            uint32_t bx0 = tx << 3;
            uint32_t tile_base = (ty * (OSD_W >> 3) + tx) << 6;
            if (bx0 >= x0 && bx0 + 8u <= x1 && by0 >= sy0 && by0 + 8u <= sy1) {
                uint32_t words = cv->fmt32 ? 64u : 32u;
                volatile uint32_t *dst = cv->fmt32
                    ? (cv->fb32 + tile_base)
                    : (volatile uint32_t *)(cv->fb16 + tile_base);
                for (uint32_t i = 0u; i < words; i++) dst[i] = 0u;
            } else {
                uint32_t lx0 = (x0 > bx0) ? (x0 - bx0) : 0u;
                uint32_t lx1 = (x1 < bx0 + 8u) ? (x1 - bx0) : 8u;
                uint32_t ly0 = (sy0 > by0) ? (sy0 - by0) : 0u;
                uint32_t ly1 = (sy1 < by0 + 8u) ? (sy1 - by0) : 8u;
                for (uint32_t ly = ly0; ly < ly1; ly++) {
                    uint32_t my = ((ly & 1u) << 1) | ((ly & 2u) << 2) | ((ly & 4u) << 3);
                    for (uint32_t lx = lx0; lx < lx1; lx++) {
                        uint32_t mx = (lx & 1u) | ((lx & 2u) << 1) | ((lx & 4u) << 2);
                        uint32_t idx = tile_base | mx | my;
                        if (cv->fmt32) cv->fb32[idx] = 0u;
                        else cv->fb16[idx] = 0u;
                    }
                }
            }
        }
    }
}

/* 16:9-compensated typography: the 640x480 (4:3) OSD plane stretches 1.333x horizontally on the
 * widescreen rear LCD. `draw_char_tall` renders 5x14 (7px advance) with a 1px dark drop-shadow;
 * `draw_char_hero` renders 8x21 (column widths [2,1,2,1,2] x 3px rows, 10px advance) so vertical
 * and horizontal strokes match in physical thickness on the 16:9 panel. */
static void draw_char_tall(const struct osd_canvas *cv, uint32_t x, uint32_t y, char c, uint16_t col) {
    const uint8_t *g = glyph5x7(c);
    for (uint32_t cx = 0; cx < 5u; cx++) {
        uint8_t bits = g[cx];
        for (uint32_t ry = 0; ry < 7u; ry++) {
            if (!((bits >> ry) & 1u)) continue;
            uint32_t px = x + cx;
            uint32_t py = y + ry * 2u;
            osd_put_px(cv, px + 1u, py + 1u, 0x000Du);
            osd_put_px(cv, px + 1u, py + 2u, 0x000Du);
        }
    }
    for (uint32_t cx = 0; cx < 5u; cx++) {
        uint8_t bits = g[cx];
        for (uint32_t ry = 0; ry < 7u; ry++) {
            if (!((bits >> ry) & 1u)) continue;
            uint32_t px = x + cx;
            uint32_t py = y + ry * 2u;
            osd_put_px(cv, px, py, col);
            osd_put_px(cv, px, py + 1u, col);
        }
    }
}

static void draw_char_hero(const struct osd_canvas *cv, uint32_t x, uint32_t y, char c, uint16_t col) {
    const uint8_t *g = glyph5x7(c);
    for (uint32_t cx = 0; cx < 5u; cx++) {
        uint8_t bits = g[cx];
        uint32_t ox = cx + ((cx + 1u) >> 1);
        uint32_t cw = (cx & 1u) ? 1u : 2u;
        for (uint32_t ry = 0; ry < 7u; ry++) {
            if (!((bits >> ry) & 1u)) continue;
            uint32_t py = y + ry * 3u;
            for (uint32_t dy = 0; dy < 3u; dy++) {
                for (uint32_t dx = 0; dx < cw; dx++) {
                    osd_put_px(cv, x + ox + dx + 1u, py + dy + 1u, 0x000Eu);
                }
            }
        }
    }
    for (uint32_t cx = 0; cx < 5u; cx++) {
        uint8_t bits = g[cx];
        uint32_t ox = cx + ((cx + 1u) >> 1);
        uint32_t cw = (cx & 1u) ? 1u : 2u;
        for (uint32_t ry = 0; ry < 7u; ry++) {
            if (!((bits >> ry) & 1u)) continue;
            uint32_t py = y + ry * 3u;
            for (uint32_t dy = 0; dy < 3u; dy++) {
                for (uint32_t dx = 0; dx < cw; dx++) {
                    osd_put_px(cv, x + ox + dx, py + dy, col);
                }
            }
        }
    }
}

static void draw_text_tall(const struct osd_canvas *cv, uint32_t x, uint32_t y, uint32_t max_w,
                           const char *text, uint16_t col) {
    for (uint32_t i = 0; text[i] && i * 7u + 6u <= max_w; i++) {
        draw_char_tall(cv, x + i * 7u, y, text[i], col);
    }
}

static void draw_text_hero_clip(const struct osd_canvas *cv, uint32_t x, uint32_t y, uint32_t max_w,
                                const char *text, uint16_t col) {
    for (uint32_t i = 0; text[i] && i * 10u + 9u <= max_w; i++) {
        draw_char_hero(cv, x + i * 10u, y, text[i], col);
    }
}

static uint32_t str_len_max(const char *s, uint32_t cap) {
    uint32_t n = 0u;
    while (n < cap && s[n]) n++;
    return n;
}

static void draw_text_tall_center(const struct osd_canvas *cv, uint32_t x0, uint32_t w, uint32_t y,
                                  const char *text, uint16_t col) {
    uint32_t max_chars = (w > 8u) ? ((w - 8u) / 7u) : 1u;
    uint32_t len = str_len_max(text, max_chars);
    uint32_t tw = len ? (len * 7u - 1u) : 0u;
    uint32_t tx = x0 + (w > tw ? (w - tw) / 2u : 4u);
    draw_text_tall(cv, tx, y, w - 6u, text, col);
}

/* 5 category RGBA4444 themes (0xRGBA): [0]=fill, [1]=border, [2]=top_accent, [3]=text. */
static void cat_palette(uint32_t cat, uint16_t out[4]) {
    if (cat == 1u) {        /* B&W / Monochrome */
        out[0] = 0x111Eu; out[1] = 0xFFFFu; out[2] = 0xEEEFu; out[3] = 0xFFFFu;
    } else if (cat == 2u) { /* Fuji Classic (warm amber/gold) */
        out[0] = 0x321Eu; out[1] = 0xFA2Fu; out[2] = 0xFC4Fu; out[3] = 0xFFFFu;
    } else if (cat == 3u) { /* Fuji Modern / Cinema (cool teal/cyan) */
        out[0] = 0x123Eu; out[1] = 0x3CDFu; out[2] = 0x6EFFu; out[3] = 0xFFFFu;
    } else if (cat == 4u) { /* Analog Film (copper/terracotta) */
        out[0] = 0x311Eu; out[1] = 0xF73Fu; out[2] = 0xF95Fu; out[3] = 0xFFFFu;
    } else {                /* Stock (Off) */
        out[0] = 0x222Du; out[1] = 0xAAAFu; out[2] = 0xCCCFu; out[3] = 0xFFFFu;
    }
}

static uint32_t slot_cat(uint32_t idx) {
    if (idx == 0u || idx >= (uint32_t)LIVE_MAX_SLOTS) return 0u;
    uint8_t c = LP->categories[idx];
    return c <= 4u ? (uint32_t)c : 2u;
}

static void draw_chamfer_box(const struct osd_canvas *cv, uint32_t x0, uint32_t y0,
                             uint32_t w, uint32_t h, uint16_t fill,
                             uint16_t border, uint16_t accent, int top_bar) {
    if (w < 6u || h < 4u) return;
    for (uint32_t dy = 0; dy < h; dy++) {
        uint32_t y = y0 + dy;
        if (dy == 0u || dy + 1u == h) {
            for (uint32_t dx = 2u; dx + 2u < w; dx++) osd_put_px(cv, x0 + dx, y, border);
        } else if (dy == 1u || dy + 2u == h) {
            uint16_t ic = (top_bar && dy == 1u) ? accent : fill;
            osd_put_px(cv, x0 + 1u, y, border);
            for (uint32_t dx = 2u; dx + 2u < w; dx++) osd_put_px(cv, x0 + dx, y, ic);
            osd_put_px(cv, x0 + w - 2u, y, border);
        } else {
            uint16_t ic = (top_bar && dy <= 3u) ? accent : fill;
            osd_put_px(cv, x0, y, border);
            for (uint32_t dx = 1u; dx + 1u < w; dx++) osd_put_px(cv, x0 + dx, y, ic);
            osd_put_px(cv, x0 + w - 1u, y, border);
        }
    }
}

static void copy_slot_name(uint32_t idx, char *buf, uint32_t cap) {
    const volatile char *src = (idx == 0u) ? (const volatile char *)"STOCK (OFF)" : LP->names[idx];
    uint32_t i = 0u;
    for (; i + 1u < cap && src[i]; i++) buf[i] = src[i];
    buf[i] = '\0';
}

static void clear_ribbon_region(const struct osd_canvas *cv) {
    osd_clear_rect(cv, RIBBON_X, RIBBON_Y, RIBBON_W, RIBBON_H);
    osd_clear_rect(cv, BADGE_X, BADGE_Y, BADGE_FULL_W, BADGE_H);
}

static void clear_badge_tail(volatile uint16_t *fb) {
    if (!fb) return;
    struct osd_canvas cv = { fb, (volatile uint32_t *)fb, 0u, 0u, 0u };
    osd_clear_rect(&cv, BADGE_X + BADGE_COMPACT_W, BADGE_Y,
                   BADGE_FULL_W - BADGE_COMPACT_W, BADGE_H);
}

static char upper_ch(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
}

/* Build a 3-char uppercase abbreviation from a preset name:
 *   - 3+ words ("Eterna Bleach Bypass") -> initials ("EBB")
 *   - 2 words  ("Classic Chrome", "Gold 200") -> w1[0] + w2[0..1] ("CCH", "G20")
 *   - 1 word   ("Acros", "ETERNA") -> w1[0..2] ("ACR", "ETE") */
static void make_short_code(const volatile char *src, char out[4]) {
    char w[3][8];
    uint32_t wlen[3] = {0u, 0u, 0u};
    uint32_t nw = 0u;
    int in_w = 0;
    for (uint32_t i = 0u; i < 16u && src[i]; i++) {
        char c = src[i];
        if (c == ' ' || c == '-' || c == '_') {
            in_w = 0;
            continue;
        }
        if (!in_w) {
            if (nw >= 3u) break;
            in_w = 1;
            nw++;
        }
        uint32_t wi = nw - 1u;
        if (wlen[wi] < 7u) w[wi][wlen[wi]++] = upper_ch(c);
    }
    uint32_t n = 0u;
    if (nw >= 3u) {
        out[n++] = w[0][0];
        out[n++] = w[1][0];
        out[n++] = w[2][0];
    } else if (nw == 2u) {
        out[n++] = w[0][0];
        if (wlen[1] >= 1u) out[n++] = w[1][0];
        if (wlen[1] >= 2u) out[n++] = w[1][1];
        else if (wlen[0] >= 2u) out[n++] = w[0][1];
    } else if (nw == 1u) {
        for (uint32_t j = 0u; j < wlen[0] && n < 3u; j++) out[n++] = w[0][j];
    }
    if (n == 0u) {
        out[0] = 'F'; out[1] = 'S'; out[2] = '\0';
    } else {
        out[n] = '\0';
    }
}

static void draw_corner_pill(const struct osd_canvas *cv, uint32_t idx, uint8_t pipe, uint16_t intro_frames) {
    uint16_t pal[4];
    cat_palette(slot_cat(idx), pal);
    /* Force full opacity (alpha 0xF) on the bottom-left pill so it always sits cleanly
     * in the forefront of the GUI without underlying HUD elements bleeding through. */
    uint16_t fill = (uint16_t)((pal[0] & 0xFFF0u) | 0x000Fu);

    if (pipe == LIVE_PIPE_OTHER_PP) {
        draw_chamfer_box(cv, BADGE_X, BADGE_Y, BADGE_COMPACT_W, BADGE_H,
                         0x210Fu, 0xFA2Fu, 0xFC4Fu, 1);
        draw_text_tall_center(cv, BADGE_X, BADGE_COMPACT_W, BADGE_Y + 13u, "PP BYP", 0xFFFFu);
        return;
    }

    if (idx == 0u && intro_frames < LIVE_INTRO_FRAMES) {
        /* Prominent forefront button during initial intro window before selecting a profile:
         * wide, bright high-contrast border + filled tag chip, auto-shrinking to compact 68x38
         * after LIVE_INTRO_FRAMES frames. */
        uint16_t bdr = (pipe == LIVE_PIPE_PP8) ? 0x3CDFu : 0xFC4Fu;
        uint16_t acc = (pipe == LIVE_PIPE_PP8) ? 0x6EFFu : 0xFE6Fu;
        uint16_t tag_fill = (pipe == LIVE_PIPE_PP8) ? 0x3CDFu : 0xFA2Fu;
        uint16_t tag_txt = 0x000Fu;
        const char *tag = (pipe == LIVE_PIPE_PP8) ? "P8" : "FS";
        const char *msg = (pipe == LIVE_PIPE_PP8) ? "S-LOG3" : "FILM SIM";
        draw_chamfer_box(cv, BADGE_X, BADGE_Y, BADGE_FULL_W, BADGE_H,
                         0x112Fu, bdr, acc, 1);
        draw_chamfer_box(cv, BADGE_X + 5u, BADGE_Y + 7u, 28u, 25u,
                         tag_fill, acc, acc, 0);
        draw_text_tall_center(cv, BADGE_X + 5u, 28u, BADGE_Y + 13u, tag, tag_txt);
        draw_text_tall(cv, BADGE_X + 39u, BADGE_Y + 13u, BADGE_FULL_W - 44u, msg, 0xFFFFu);
        return;
    }

    /* Compact contracted pill: "<idx> <3-letter abbr>" or "0 FS"/"0 P8" inside 68x38. */
    uint16_t bdr = (pipe == LIVE_PIPE_PP8) ? 0x3CDFu : pal[1];
    uint16_t acc = (pipe == LIVE_PIPE_PP8) ? 0x6EFFu : pal[2];
    if (pipe == LIVE_PIPE_PP8) fill = 0x123Fu;
    char lbl[10];
    if (idx == 0u) {
        const char *tag = (pipe == LIVE_PIPE_PP8) ? "0 P8" : "0 FS";
        uint32_t i = 0u;
        for (; tag[i] && i < 8u; i++) lbl[i] = tag[i];
        lbl[i] = '\0';
    } else {
        char code[4];
        make_short_code(LP->names[idx], code);
        uint32_t pos = 0u;
        if (idx >= 10u) {
            lbl[pos++] = (char)('0' + (idx / 10u));
            lbl[pos++] = (char)('0' + (idx % 10u));
        } else {
            lbl[pos++] = (char)('0' + idx);
        }
        lbl[pos++] = ' ';
        for (uint32_t i = 0u; code[i] && pos < 8u; i++) lbl[pos++] = code[i];
        lbl[pos] = '\0';
    }
    draw_chamfer_box(cv, BADGE_X, BADGE_Y, BADGE_COMPACT_W, BADGE_H,
                     fill, bdr, acc, 1);
    draw_text_tall_center(cv, BADGE_X, BADGE_COMPACT_W, BADGE_Y + 13u, lbl, 0xFFFFu);
}

static void draw_pipe_chip(const struct osd_canvas *cv, const volatile struct live_state *s,
                           uint8_t pipe, uint8_t ovr) {
    if (!has_pp8_target(s)) return;
    uint16_t fill, border, accent;
    const char *lbl;
    if (pipe == LIVE_PIPE_PP8) {
        fill = 0x124Eu;
        border = ovr ? 0xFFFFu : 0x3CDFu;
        accent = 0x6EFFu;
        lbl = (ovr == LIVE_PIPE_OVR_PP8) ? "M:PP8" : "A:PP8";
    } else if (pipe == LIVE_PIPE_OTHER_PP) {
        fill = 0x210Eu;
        border = 0xFA2Fu;
        accent = 0xFC4Fu;
        lbl = "A:BYP";
    } else {
        fill = ovr ? 0x234Eu : 0x112Du;
        border = ovr ? 0xFFFFu : 0xAAAFu;
        accent = 0xCCCFu;
        lbl = (ovr == LIVE_PIPE_OVR_STD) ? "M:STD" : "A:STD";
    }
    draw_chamfer_box(cv, 76u, 193u, 68u, 24u, fill, border, accent, 0);
    draw_text_tall_center(cv, 76u, 68u, 198u, lbl, 0xFFFFu);
}

static void render_ribbon_to_canvas(const struct osd_canvas *cv, volatile struct live_state *s, int mode) {
    /* mode: 0 = full ribbon, 1 = clear all, 2 = clear ribbon + draw corner pill, 3 = corner pill only */
    if (!cv->fb16) return;
    uint32_t n = LP->n_presets;
    if (n < 2u || n > (uint32_t)LIVE_MAX_SLOTS) return;
    uint32_t idx = s->idx;
    if (idx >= n) return;
    uint8_t pipe = s->active_pipe;
    uint8_t ovr = s->pipe_override;
    uint8_t peek = s->peek_stock;
    uint8_t go = s->grain_override < 6u ? s->grain_override : 0u;
    uint8_t ho = s->hal_override < 5u ? s->hal_override : 0u;
    uint16_t intro_frames = live_ext_ptr(s)->intro_frames;
    if (mode == 3) {
        draw_corner_pill(cv, idx, pipe, intro_frames);
        return;
    }
    if (mode == 1 || mode == 2 || pipe == LIVE_PIPE_OTHER_PP) {
        clear_ribbon_region(cv);
    }
    if (mode == 1) return;

    if (mode == 2) {
        draw_corner_pill(cv, idx, pipe, intro_frames);
        return;
    }

    if (pipe == LIVE_PIPE_OTHER_PP) {
        draw_pipe_chip(cv, s, pipe, ovr);
        draw_chamfer_box(cv, 200u, 222u, 236u, 44u, 0x210Eu, 0xFA2Fu, 0xFC4Fu, 1);
        draw_text_tall_center(cv, 200u, 236u, 229u, "PP BYPASS (OTHER PP)", 0xFFFFu);
        draw_text_tall_center(cv, 200u, 236u, 247u, "TAP A:BYP FOR S-LOG3", 0xFD8Fu);
        return;
    }

    uint32_t cur = peek ? 0u : idx;
    uint32_t prev = (idx == 0u) ? (n - 1u) : (idx - 1u);
    uint32_t next = (idx + 1u >= n) ? 0u : (idx + 1u);

    /* Row 2: Left & right neighbor cards (y=226..262), center active hero card (y=222..266) */
    uint16_t pal_l[4], pal_c[4], pal_r[4];
    cat_palette(slot_cat(prev), pal_l);
    cat_palette(slot_cat(cur), pal_c);
    cat_palette(slot_cat(next), pal_r);

    char name_l[18], name_c[18], name_r[18];
    copy_slot_name(prev, name_l, sizeof(name_l));
    copy_slot_name(cur, name_c, sizeof(name_c));
    copy_slot_name(next, name_r, sizeof(name_r));

    draw_chamfer_box(cv, 76u, 226u, 118u, 36u, 0x112Du, pal_l[1], pal_l[2], 1);
    draw_text_tall_center(cv, 76u, 118u, 238u, name_l, 0xDDDFu);

    draw_chamfer_box(cv, 200u, 222u, 236u, 44u, pal_c[0], pal_c[1], pal_c[2], 1);
    uint32_t clen = str_len_max(name_c, 16u);
    uint32_t tw = clen ? (clen * 10u - 2u) : 0u;
    uint32_t cx = 200u + (236u > tw ? (236u - tw) / 2u : 6u);
    draw_text_hero_clip(cv, cx, 235u, 224u, name_c, pal_c[3]);

    draw_chamfer_box(cv, 442u, 226u, 118u, 36u, 0x112Du, pal_r[1], pal_r[2], 1);
    draw_text_tall_center(cv, 442u, 118u, 238u, name_r, 0xDDDFu);

    /* Row 1: Top Quick-Chip Bar (y=193..217) */
    draw_pipe_chip(cv, s, pipe, ovr);
    if (pipe == LIVE_PIPE_PP8) {
        draw_chamfer_box(cv, 152u, 193u, 112u, 24u, 0x123Eu, 0x3CDFu, 0x6EFFu, 0);
        draw_text_tall_center(cv, 152u, 112u, 198u, "PP8 S-LOG3", 0xFFFFu);
    } else {
        static const char g_lbl[6][8] = { "GRN:REC", "GRN:OFF", "GRN:W-S", "GRN:W-L", "GRN:S-S", "GRN:S-L" };
        static const char h_lbl[5][8] = { "HAL:REC", "HAL:OFF", "HAL:35M", "HAL:REM", "HAL:16M" };
        draw_chamfer_box(cv, 152u, 193u, 84u, 24u, go ? 0x234Eu : 0x112Du, pal_c[1], pal_c[2], 0);
        draw_text_tall_center(cv, 152u, 84u, 198u, g_lbl[go], 0xFFFFu);
        draw_chamfer_box(cv, 244u, 193u, 84u, 24u, ho ? 0x234Eu : 0x112Du, pal_c[1], pal_c[2], 0);
        draw_text_tall_center(cv, 244u, 84u, 198u, h_lbl[ho], 0xFFFFu);
    }
    draw_chamfer_box(cv, 496u, 193u, 64u, 24u, peek ? 0xFA2Fu : 0x112Du,
                     peek ? 0xFFFFu : 0xEEEFu, 0xFFFFu, 0);
    draw_text_tall_center(cv, 496u, 64u, 198u, peek ? "STK" : "A/B", peek ? 0x000Fu : 0xFFFFu);

    /* Row 3: 5-Category Segmented Jump Bar at y=271..281 (x=242, 274, 306, 338, 370; w=24) */
    uint32_t active_cat = slot_cat(cur);
    for (uint32_t c = 0; c < 5u; c++) {
        uint16_t dpal[4];
        cat_palette(c, dpal);
        uint32_t dx0 = 242u + c * 32u;
        uint16_t dfill = (c == active_cat) ? dpal[2] : 0x223Cu;
        uint16_t dbdr = (c == active_cat) ? 0xFFFFu : dpal[1];
        draw_chamfer_box(cv, dx0, 271u, 24u, 10u, dfill, dbdr, dpal[2], 0);
    }
}

static void render_ribbon_to(uint32_t addr, volatile struct live_state *s, int mode) {
    if (!addr) return;
    struct osd_canvas cv = {
        (volatile uint16_t *)(uintptr_t)addr,
        (volatile uint32_t *)(uintptr_t)addr,
        0u, 0u, 0u,
    };
    render_ribbon_to_canvas(&cv, s, mode);
}

static void render_all_targets(volatile struct live_state *s, int mode) {
    /* Refresh /proc/self/maps before writing from event/touch handlers so mode transitions
     * that unmap Stills OSD A/B or Video dynamic planes can never dereference a stale VA. */
    find_osd_maps(s);
    volatile struct live_ext *ext = live_ext_ptr(s);
    if (s->osd_a) render_ribbon_to(s->osd_a, s, mode);
    if (s->osd_b) render_ribbon_to(s->osd_b, s, mode);
    for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
        uint32_t va = ext->dyn_osd_va[k];
        if (!va || va == s->osd_a || va == s->osd_b) continue;
        int dup = 0;
        for (uint32_t j = 0u; j < k; j++) {
            if (ext->dyn_osd_va[j] == va) {
                dup = 1;
                break;
            }
        }
        if (!dup) render_ribbon_to(va, s, mode);
    }
    s->osd_dirty = 0u;
}

static void draw_banner(volatile struct live_state *s) {
    render_all_targets(s, 0);
}

static void draw_corner_badge(volatile struct live_state *s) {
    render_all_targets(s, 2);
}

static void clear_banner(volatile struct live_state *s) {
    render_all_targets(s, 1);
}

extern void live_original_render_end(void *cmd, const void *records, int count)
    __attribute__((visibility("hidden")));
extern uint32_t live_original_ppf_submit(void *job)
    __attribute__((visibility("hidden")));

__attribute__((section(".text.arri_life"), used))
uint32_t live_ppf_hook(void *job) {
    volatile struct live_state *s = LIVE_STATE;
    if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) != LIVE_MAGIC ||
        (uintptr_t)job < 0x00100000u || (((uintptr_t)job & 3u) != 0u)) {
        return live_original_ppf_submit(job);
    }
    uint32_t pa_to_va_fn = live_pa_to_va_slot;
    if (pa_to_va_fn < 0x00100000u || (pa_to_va_fn & 1u) == 0u) {
        return live_original_ppf_submit(job);
    }
    const volatile uint32_t *j = (const volatile uint32_t *)job;
    uint32_t src_pa = j[0];
    uint32_t dst_pa = j[1];
    uint32_t flags  = j[5];
    uint32_t in_w   = j[6];
    uint32_t in_h   = j[7];
    uint32_t out_w  = j[8];
    uint32_t out_h  = j[9];
    uint32_t ifmt   = (flags >> 8) & 7u;
    uint32_t ofmt   = (flags >> 12) & 7u;
    if ((flags & 0x0Au) != 0u || in_w != OSD_W || in_h != OSD_H ||
        out_w != OSD_W || out_h != OSD_H || src_pa == 0u || dst_pa == 0u ||
        ofmt != 4u || (ifmt != 4u && ifmt != 0u)) {
        return live_original_ppf_submit(job);
    }
    volatile struct live_ext *ext = live_ext_ptr(s);
    uint32_t pa_a = active_osd_a_pa(s);
    uint32_t pa_b = active_osd_b_pa(s);
    int is_stills = (dst_pa == pa_a || dst_pa == pa_b);
    int is_dyn = 0;
    if (!is_stills) {
        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
            if (ext->dyn_osd_pa[k] == dst_pa) {
                is_dyn = 1;
                break;
            }
        }
    }
    if (!is_stills && !is_dyn) {
        return live_original_ppf_submit(job);
    }
    int lv = query_live_view_state(s);
    uint32_t armed = s->armed;
    int allow = (armed != LIVE_DISARMED_BY_PLAYBACK) &&
                ((lv == 1) || (lv < 0 && !s->menu_hidden));
    uint32_t n_presets = LP->n_presets;
    if (!allow || n_presets < 2u || n_presets > (uint32_t)LIVE_MAX_SLOTS || s->idx >= n_presets) {
        ext->tiled_drawn_mask = 0u;
        return live_original_ppf_submit(job);
    }
    uint32_t src_va = ((uint32_t (*)(uint32_t))(uintptr_t)pa_to_va_fn)(src_pa);
    if (src_va < 0x00100000u || (src_va & 3u) != 0u) {
        return live_original_ppf_submit(job);
    }
    struct osd_canvas cv = {
        (volatile uint16_t *)(uintptr_t)src_va,
        (volatile uint32_t *)(uintptr_t)src_va,
        1u,
        (uint8_t)(flags & 1u),
        (uint8_t)(ifmt == 0u),
    };
    if (src_pa != ext->ppf_last_src_pa) {
        ext->ppf_last_src_pa = src_pa;
        ext->tiled_drawn_mask = 0u;
    }
    if (armed == 0u && !s->menu_hidden && s->idx == 0u && ext->intro_frames < LIVE_INTRO_FRAMES) {
        ext->intro_frames++;
    }
    int mode = (armed == LIVE_ARMED) ? 0 : 3;
    int wide_badge = (mode == 3 && s->idx == 0u && ext->intro_frames < LIVE_INTRO_FRAMES &&
                      s->active_pipe != LIVE_PIPE_OTHER_PP);
    if ((ext->tiled_drawn_mask & 4u) && mode != 0) {
        osd_clear_rect(&cv, RIBBON_X, RIBBON_Y, RIBBON_W, RIBBON_H);
        ext->tiled_drawn_mask &= (uint8_t)~0x0Cu;
    }
    if (mode == 0 && s->active_pipe == LIVE_PIPE_PP8 && (ext->tiled_drawn_mask & 8u)) {
        osd_clear_rect(&cv, 264u, 193u, 64u, 24u);
        ext->tiled_drawn_mask &= (uint8_t)~0x08u;
    }
    if ((ext->tiled_drawn_mask & 2u) && !wide_badge) {
        osd_clear_rect(&cv, BADGE_X + BADGE_COMPACT_W, BADGE_Y,
                       BADGE_FULL_W - BADGE_COMPACT_W, BADGE_H);
        ext->tiled_drawn_mask &= (uint8_t)~0x02u;
    }
    if (mode == 0 && (ext->tiled_drawn_mask & 1u)) {
        osd_clear_rect(&cv, BADGE_X, BADGE_Y, BADGE_FULL_W, BADGE_H);
        ext->tiled_drawn_mask &= (uint8_t)~0x03u;
    }
    render_ribbon_to_canvas(&cv, s, mode);
    if (mode == 0) {
        ext->tiled_drawn_mask = (uint8_t)(4u | (s->active_pipe == LIVE_PIPE_STD ? 8u : 0u));
    } else {
        ext->tiled_drawn_mask = (uint8_t)(1u | (wide_badge ? 2u : 0u));
    }
    __asm__ volatile("dsb" ::: "memory");
    ext->ppf_painted_pa = dst_pa;
    ext->ppf_hook_seen = 1u;
    uint8_t lbit = is_stills ? 1u : 2u;
    if ((ext->ppf_logged_mask & lbit) == 0u) {
        ext->ppf_logged_mask |= lbit;
        log_line("ppf_hit", dst_pa);
    }
    return live_original_ppf_submit(job);
}

__attribute__((section(".text.arri_life"), used))
void live_render_hook(void *cmd, const void *records, int count) {
    volatile struct live_state *s = LIVE_STATE;
    uint32_t pas[4];
    int n_pas = 0;
    if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) == LIVE_MAGIC) {
        s->render_hook_seen = 1u;
        if ((uintptr_t)records >= 0x00100000u && (((uintptr_t)records & 3u) == 0u) && count > 0) {
            int lim = count > 8 ? 8 : count;
            for (int i = 0; i < lim && n_pas < 4; i++) {
                uintptr_t rec = (uintptr_t)records + (uint32_t)i * 32u;
                /* SetData_Image_SizeV (+8) and SetData_Image_SizeH (+10) carry the source
                 * OSD surface dimensions (640x480); +4/+6 are the scaled display target box,
                 * which shrinks to a 16:9 letterbox in Video mode. */
                uint16_t src_h = *(const volatile uint16_t *)(rec + 8u);
                uint16_t src_w = *(const volatile uint16_t *)(rec + 10u);
                int16_t  rec_fmt = *(const volatile int16_t *)(rec + 12u);
                uint32_t pa = *(const volatile uint32_t *)(rec + 20u);
                if (rec_fmt == 2 && src_w == (uint16_t)OSD_W && src_h == (uint16_t)OSD_H && pa != 0u) {
                    pas[n_pas++] = pa;
                }
            }
        }
        /* Paint BEFORE live_original_render_end so our overlay + dsb are committed in RAM
         * before Sony submits the buffer to osd_pin / VPH display scanout. */
        if (n_pas > 0) {
            int lv = query_live_view_state(s);
            uint32_t armed = s->armed;
            int allow = (armed != LIVE_DISARMED_BY_PLAYBACK) &&
                        ((lv == 1) || (lv < 0 && !s->menu_hidden));
            uint32_t n_presets = LP->n_presets;
            if (allow && n_presets >= 2u && n_presets <= (uint32_t)LIVE_MAX_SLOTS && s->idx < n_presets) {
                volatile struct live_ext *ext = live_ext_ptr(s);
                uint32_t pa_a = active_osd_a_pa(s);
                uint32_t pa_b = active_osd_b_pa(s);
                uint32_t va_a = s->osd_a;
                uint32_t va_b = s->osd_b;
                int mode = (armed == LIVE_ARMED) ? 0 : 3;
                int did_linear = 0;
                int intro_counted = 0;
                for (int i = 0; i < n_pas; i++) {
                    uint32_t pa = pas[i];
                    uint32_t target_va = 0u;
                    uint8_t buf_bit = 0u;
                    if (pa == pa_a || pa == pa_b) {
                        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
                            ext->dyn_osd_pa[k] = 0u;
                            ext->dyn_osd_va[k] = 0u;
                        }
                        ext->dyn_osd_need_map = 0u;
                        target_va = (pa == pa_a) ? va_a : va_b;
                        buf_bit = (pa == pa_a) ? 1u : 2u;
                    } else {
                        int found = -1;
                        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
                            if (ext->dyn_osd_pa[k] == pa) {
                                found = (int)k;
                                break;
                            }
                        }
                        if (found >= 0 && ext->dyn_osd_va[found]) {
                            if (s->osd_a || s->osd_b) {
                                s->osd_a = 0u;
                                s->osd_b = 0u;
                            }
                            target_va = ext->dyn_osd_va[found];
                            buf_bit = (uint8_t)(4u << (uint32_t)found);
                        } else {
                            /* Dynamic Video/EVF plane observed: invalidate stale Stills VAs immediately
                             * so no concurrent path touches unmapped /dev/stream buffers. */
                            s->osd_a = 0u;
                            s->osd_b = 0u;
                            if (found < 0) {
                                uint32_t slot = 0u;
                                while (slot < LIVE_MAX_DYN_OSD && ext->dyn_osd_pa[slot] != 0u) slot++;
                                if (slot >= LIVE_MAX_DYN_OSD) slot = 0u;
                                ext->dyn_osd_pa[slot] = pa;
                                ext->dyn_osd_va[slot] = 0u;
                            }
                            ext->dyn_osd_need_map = 1u;
                            s->last_render_pa = pa;
                        }
                    }
                    if (ext->ppf_painted_pa == pa) {
                        ext->ppf_painted_pa = 0u;
                        continue;
                    }
                    if (target_va) {
                        if (!intro_counted) {
                            if (armed == 0u && !s->menu_hidden && s->idx == 0u &&
                                ext->intro_frames < LIVE_INTRO_FRAMES) {
                                ext->intro_frames++;
                            }
                            intro_counted = 1;
                        }
                        int intro_done = (armed == 0u && !s->menu_hidden && s->idx == 0u &&
                                          ext->intro_frames >= LIVE_INTRO_FRAMES);
                        if (intro_done && (ext->intro_shrunk & buf_bit) == 0u) {
                            clear_badge_tail((volatile uint16_t *)target_va);
                            ext->intro_shrunk |= buf_bit;
                        }
                        render_ribbon_to(target_va, s, mode);
                        did_linear = 1;
                    }
                }
                if (did_linear) {
                    __asm__ volatile("dsb" ::: "memory");
                }
            }
        }
    }
    live_original_render_end(cmd, records, count);
}

static void jump_to_category(volatile struct live_state *s, uint32_t cat) {
    if (LP->n_presets < 2u || LP->n_presets > (uint32_t)LIVE_MAX_SLOTS) return;
    if (cat == 0u) {
        s->idx = 0u;
        return;
    }
    for (uint32_t i = 1u; i < LP->n_presets; i++) {
        if (slot_cat(i) == cat) {
            s->idx = i;
            return;
        }
    }
}

static void jump_category_dir(volatile struct live_state *s, int dir) {
    uint32_t cur_cat = slot_cat(s->idx);
    for (uint32_t step = 1u; step <= 5u; step++) {
        uint32_t next_cat = (dir >= 0) ? ((cur_cat + step) % 5u) : ((cur_cat + 5u - step) % 5u);
        if (next_cat == 0u) {
            s->idx = 0u;
            return;
        }
        for (uint32_t i = 1u; i < LP->n_presets; i++) {
            if (slot_cat(i) == next_cat) {
                s->idx = i;
                return;
            }
        }
    }
}

static void publish_touch_cb(int enable);
uint32_t live_touch_dispatch(uint32_t kind, int32_t px, int32_t py, int32_t rx, int32_t ry);

__attribute__((section(".text.arri_life"), used)) uint32_t live_event_push(void *mgr, void *ev, uint32_t notify) {
    volatile struct live_state *s = LIVE_STATE;
    if (ev && __atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) == LIVE_MAGIC) {
        uint32_t id = *(const volatile uint32_t *)((uintptr_t)ev + 4u);
        enum live_nav_key nav = classify_nav_key(active_oril_b8(s), id);
        if (!is_picker_event(s, id)) {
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
            if (s->armed != 0u || s->idx != 0u || s->dirty_std || s->dirty_pp8) {
                uint32_t prev_idx = s->idx;
                s->armed = 0u;
                s->menu_hidden = 0u;
                s->pre_playback_armed = 0u;
                s->idx = 0u;
                s->peek_stock = 0u;
                s->pipe_override = LIVE_PIPE_OVR_AUTO;
                clear_banner(s);
                publish_touch_cb(0);
                restore_all_stock(s);
                log_line("power_off_disarm", prev_idx);
            }
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        volatile struct live_ext *ext = live_ext_ptr(s);
        int lv = query_live_view_state(s);
        if (lv == 0) {
            if (s->armed == LIVE_ARMED) {
                s->armed = 0u;
                if (s->peek_stock) {
                    s->peek_stock = 0u;
                    if (s->idx != 0u || s->dirty_std || s->dirty_pp8) apply_preset(s->idx);
                }
            }
            if (!s->menu_hidden) {
                s->menu_hidden = 1u;
                clear_banner(s);
                log_line("vm_hide", s->idx);
            }
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (lv == 1) {
            if (s->menu_hidden) {
                s->menu_hidden = 0u;
                find_osd_maps(s);
                if (s->armed == LIVE_ARMED) {
                    draw_banner(s);
                } else if (s->armed == 0u) {
                    draw_corner_badge(s);
                }
                log_line("vm_show", s->idx);
            } else if (ext->dyn_osd_need_map) {
                find_osd_maps(s);
            }
        }
        if (s->armed != LIVE_DISARMED_BY_PLAYBACK && !s->menu_hidden &&
            (id == 0x15070300u || id == 0x15070190u)) {
            int any_va = (s->osd_a || s->osd_b);
            for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD && !any_va; k++) {
                if (ext->dyn_osd_va[k]) any_va = 1;
            }
            if (!any_va || ext->dyn_osd_need_map || s->last_render_pa != 0u) {
                find_osd_maps(s);
            }
        }
        if (s->armed != LIVE_ARMED) {
            /* BM-7.4 Playback half (E9276): only a Playback disarm leaves the marker (bit 1 of
             * `armed`), and only Sony's dedicated KEY_PLAYBACK_RETURN event re-arms it so a
             * stale `lv == 1` transition frame right after KEY_PLAYBACK cannot re-arm prematurely. */
            if (s->armed == LIVE_DISARMED_BY_PLAYBACK && id == KEY_PLAYBACK_RETURN) {
                s->armed = s->pre_playback_armed ? LIVE_ARMED : 0u;
                s->menu_hidden = 0u;
                s->skip_first_menu = 0u;
                s->peek_stock = 0u;
                find_osd_maps(s);
                sync_pipeline(s, 0);
                if (s->idx != 0u || s->dirty_std || s->dirty_pp8) apply_preset(s->idx);
                if (s->armed == LIVE_ARMED) {
                    draw_banner(s);
                } else {
                    draw_corner_badge(s);
                }
                log_line("playback_rearm", s->idx);
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            if (s->armed == 0u && s->menu_hidden &&
                (nav == LK_MENU_EVENT || id == KEY_S1_PRESS || id == KEY_S2_PRESS || id == KEY_PLAYBACK_RETURN)) {
                s->menu_hidden = 0u;
                find_osd_maps(s);
                if (sync_pipeline(s, s->idx != 0u ? 1 : 0)) {
                    log_line("menu_pipe", s->active_pipe);
                }
                draw_corner_badge(s);
                log_line("menu_return", s->idx);
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            if (s->armed == 0u && !s->menu_hidden && nav == LK_MENU_EVENT) {
                s->menu_hidden = 1u;
                clear_banner(s);
                log_line("menu_disarm", s->idx);
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            if (s->armed == 0u && !s->menu_hidden && id == KEY_PLAYBACK) {
                s->pre_playback_armed = 0u;
                s->armed = LIVE_DISARMED_BY_PLAYBACK;
                clear_banner(s);
                log_line("playback_disarm", s->idx);
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            if (s->armed == 0u && !s->menu_hidden &&
                (id == 0x15070300u || id == 0x15070190u)) {
                s->pipe_poll_div++;
                if (s->pipe_poll_div >= 4u) {
                    s->pipe_poll_div = 0u;
                    if (sync_pipeline(s, 1)) {
                        find_osd_maps(s);
                        draw_corner_badge(s);
                    }
                }
                if (s->last_render_pa) {
                    log_line("osd_other_pa", s->last_render_pa);
                    s->last_render_pa = 0u;
                }
                if (s->idx == 0u && !ext->ppf_hook_seen) {
                    if (ext->intro_frames < LIVE_INTRO_FRAMES) ext->intro_frames++;
                    if (ext->intro_frames >= LIVE_INTRO_FRAMES && ext->intro_shrunk != 0x0Fu) {
                        ext->intro_shrunk = 0x0Fu;
                        find_osd_maps(s);
                        if (s->osd_a) clear_badge_tail((volatile uint16_t *)s->osd_a);
                        if (s->osd_b) clear_badge_tail((volatile uint16_t *)s->osd_b);
                        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
                            if (ext->dyn_osd_va[k]) clear_badge_tail((volatile uint16_t *)ext->dyn_osd_va[k]);
                        }
                        render_all_targets(s, 3);
                    }
                }
                if (!s->render_hook_seen) {
                    render_all_targets(s, 3);
                }
            }
            if (s->swallow_enter_rel && nav == LK_ENTER_REL) {
                s->swallow_enter_rel = 0u;
                live_unlock(s);
                return 0u;
            }
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_S1_PRESS || id == KEY_S2_PRESS) {
            s->armed = 0u;
            s->menu_hidden = 0u;
            if (s->peek_stock) {
                s->peek_stock = 0u;
                apply_preset(s->idx);
            }
            draw_corner_badge(s);
            log_line("s2_hide", s->idx);
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (nav == LK_MENU_EVENT) {
            if (s->skip_first_menu) {
                s->skip_first_menu = 0u;
                live_unlock(s);
                return live_original_event_push(mgr, ev, notify);
            }
            s->armed = 0u;
            s->menu_hidden = 1u;
            if (s->peek_stock) {
                s->peek_stock = 0u;
                apply_preset(s->idx);
            }
            clear_banner(s);
            log_line("menu_disarm", s->idx);
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_PLAYBACK) {
            s->pre_playback_armed = 1u;
            s->armed = LIVE_DISARMED_BY_PLAYBACK;
            if (s->peek_stock) {
                s->peek_stock = 0u;
                apply_preset(s->idx);
            }
            clear_banner(s);
            log_line("playback_disarm", s->idx);
            live_unlock(s);
            return live_original_event_push(mgr, ev, notify);
        }
        if (nav == LK_LEFT_PRESS || nav == LK_RIGHT_PRESS) {
            if (s->active_pipe != LIVE_PIPE_OTHER_PP &&
                LP->n_presets >= 2u && LP->n_presets <= (uint32_t)LIVE_MAX_SLOTS) {
                s->skip_first_menu = 0u;
                s->peek_stock = 0u;
                s->idx = (nav == LK_LEFT_PRESS)
                    ? ((s->idx == 0u) ? (LP->n_presets - 1u) : (s->idx - 1u))
                    : ((s->idx + 1u >= LP->n_presets) ? 0u : (s->idx + 1u));
                apply_preset(s->idx);
                draw_banner(s);
                log_line("preset", s->idx);
            }
            live_unlock(s);
            return 0u;
        }
        if (nav == LK_UP_PRESS || nav == LK_DOWN_PRESS) {
            if (s->active_pipe != LIVE_PIPE_OTHER_PP &&
                LP->n_presets >= 2u && LP->n_presets <= (uint32_t)LIVE_MAX_SLOTS) {
                s->skip_first_menu = 0u;
                s->peek_stock = 0u;
                jump_category_dir(s, nav == LK_DOWN_PRESS ? 1 : -1);
                apply_preset(s->idx);
                draw_banner(s);
                log_line("preset_cat", s->idx);
            }
            live_unlock(s);
            return 0u;
        }
        if (nav == LK_LEFT_REL || nav == LK_RIGHT_REL ||
            nav == LK_UP_REL || nav == LK_DOWN_REL) {
            live_unlock(s);
            return 0u;
        }
        if (nav == LK_ENTER_PRESS) {
            s->armed = 0u;
            s->swallow_enter_rel = 1u;
            if (s->peek_stock) {
                s->peek_stock = 0u;
                apply_preset(s->idx);
            }
            draw_corner_badge(s);
            log_line("lock", s->idx);
            live_unlock(s);
            return 0u;
        }
        if (id == 0x15070300u || id == 0x15070190u) {
            s->pipe_poll_div++;
            if (s->pipe_poll_div >= 4u) {
                s->pipe_poll_div = 0u;
                if (sync_pipeline(s, 1)) {
                    find_osd_maps(s);
                    draw_banner(s);
                }
            }
            if (s->last_render_pa) {
                log_line("osd_other_pa", s->last_render_pa);
                s->last_render_pa = 0u;
            }
            if (!s->render_hook_seen) {
                draw_banner(s);
            }
        }
        live_unlock(s);
    }
    return live_original_event_push(mgr, ev, notify);
}

__attribute__((section(".text.arri_life"), used)) void live_life(int on) {
    volatile struct live_state *s = LIVE_STATE;
    volatile struct live_ext *ext = live_ext_ptr(s);
    live_lock(s);
    if (!on) {
        if (s->magic == LIVE_MAGIC) {
            __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
            s->armed = 0u;
            s->idx = 0u;
            s->std_idx = 0u;
            s->pp8_idx = 0u;
            s->peek_stock = 0u;
            s->pipe_override = LIVE_PIPE_OVR_AUTO;
            ext->intro_frames = 0u;
            ext->intro_shrunk = 0u;
            ext->ppf_painted_pa = 0u;
            ext->ppf_last_src_pa = 0u;
            ext->tiled_drawn_mask = 0u;
            ext->dyn_osd_need_map = 0u;
            ext->ppf_logged_mask = 0u;
            ext->ppf_hook_seen = 0u;
            for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
                ext->dyn_osd_pa[k] = 0u;
                ext->dyn_osd_va[k] = 0u;
            }
            clear_banner(s);
            publish_touch_cb(0);
            restore_all_stock(s);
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
    if (s->magic != LIVE_MAGIC) {
        if (read_cc_tuning(s, &s->cc_stock)) {
            s->cc_stock_valid = 1u;
        } else {
            s->cc_stock = 0xffffu;
            s->cc_stock_valid = 0u;
            log_line("cc_stock_unread", 0u);
        }
        const volatile struct live_movie_target_desc *mt = active_movie_target(s);
        if (mt && pa_in_range(mt->movie_cc_pa)) {
            if (read_movie_lutmode(mt->movie_cc_pa, &s->movie_cc_stock_b0, &s->movie_cc_stock_b2)) {
                s->movie_cc_stock_valid = 1u;
            } else {
                s->movie_cc_stock_b0 = 0xffu;
                s->movie_cc_stock_b2 = 0xffu;
                s->movie_cc_stock_valid = 0u;
            }
        }
        s->std_idx = (on == 2) ? 0u : 1u;
        s->pp8_idx = (on == 2) ? 0u : 1u;
        s->dirty_std = 0u;
        s->dirty_pp8 = 0u;
        s->pipe_override = LIVE_PIPE_OVR_AUTO;
    }
    uint8_t np = detect_pipeline(s);
    init_view_ids(s);
    if (on == 2) {
        __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
        s->armed = 0u;
        s->active_pipe = np;
        s->pipe_poll_div = 0u;
        s->last_render_pa = 0u;
        s->menu_hidden = 1u;
        s->pre_playback_armed = 0u;
        s->osd_dirty = 0u;
        s->render_hook_seen = 0u;
        s->skip_first_menu = 0u;
        s->swallow_enter_rel = 0u;
        s->peek_stock = 0u;
        s->idx = 0u;
        ext->intro_frames = 0u;
        ext->intro_shrunk = 0u;
        ext->ppf_painted_pa = 0u;
        ext->ppf_last_src_pa = 0u;
        ext->tiled_drawn_mask = 0u;
        ext->dyn_osd_need_map = 0u;
        ext->ppf_logged_mask = 0u;
        ext->ppf_hook_seen = 0u;
        for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
            ext->dyn_osd_pa[k] = 0u;
            ext->dyn_osd_va[k] = 0u;
        }
        update_status(s, 0u);
        find_osd_maps(s);
        publish_touch_cb(1);
        __atomic_store_n(&s->magic, LIVE_MAGIC, __ATOMIC_RELEASE);
        log_line("live_auto", ((uint32_t)np << 24));
        live_unlock(s);
        return;
    }
    uint32_t init_idx = (np == LIVE_PIPE_PP8) ? s->pp8_idx : s->std_idx;
    if (init_idx == 0u || init_idx >= LP->n_presets) init_idx = 1u;
    __atomic_store_n(&s->magic, 0u, __ATOMIC_RELEASE);
    s->armed = LIVE_ARMED;
    s->active_pipe = np;
    s->pipe_poll_div = 0u;
    s->last_render_pa = 0u;
    s->menu_hidden = 0u;
    s->pre_playback_armed = 0u;
    s->osd_dirty = 3u;
    s->render_hook_seen = 0u;
    s->skip_first_menu = 1u;
    s->swallow_enter_rel = 0u;
    s->peek_stock = 0u;
    s->idx = init_idx;
    ext->intro_frames = 0u;
    ext->intro_shrunk = 0u;
    ext->ppf_painted_pa = 0u;
    ext->ppf_last_src_pa = 0u;
    ext->tiled_drawn_mask = 0u;
    ext->dyn_osd_need_map = 0u;
    ext->ppf_logged_mask = 0u;
    ext->ppf_hook_seen = 0u;
    for (uint32_t k = 0u; k < LIVE_MAX_DYN_OSD; k++) {
        ext->dyn_osd_pa[k] = 0u;
        ext->dyn_osd_va[k] = 0u;
    }
    find_osd_maps(s);
    apply_preset(s->idx);
    draw_banner(s);
    publish_touch_cb(1);
    __atomic_store_n(&s->magic, LIVE_MAGIC, __ATOMIC_RELEASE);
    log_line("live_on", ((uint32_t)np << 24) | (s->idx << 16) |
             (uint32_t)(LP->lut_idx[s->idx] >= 0 && LP->lut_idx[s->idx] < LIVE_MAX_LOOKS ? 1u : 0u));
    live_unlock(s);
}

/* Clean ON/OFF lifecycle entry for universal FilmSimulations.mod (FLAG_AUTO_ON | FLAG_TARGETS):
 * both AUTO_ON and manual MENU -> Mods ON start in silent collapsed-badge mode (live_life(2),
 * Stock idx=0, zero ISP writes until the user picks a look); OFF runs live_life(0) to clear the
 * HUD badge/ribbon, unlink .live_touch_cb, and restore all Photo + Movie ISP tables. */
__attribute__((section(".text.arri_life"), used)) void live_mod_toggle(int on) {
    live_life(on ? 2 : 0);
}

__attribute__((section(".text.arri_life"), used))
uint32_t live_touch_dispatch(uint32_t kind, int32_t px, int32_t py, int32_t rx, int32_t ry) {
    volatile struct live_state *s = LIVE_STATE;
    if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) != LIVE_MAGIC) return 0u;
    if (s->armed == LIVE_DISARMED_BY_PLAYBACK) return 0u;
    int lv = query_live_view_state(s);
    if (lv == 0) return 0u;

    volatile struct live_ext *ext = live_ext_ptr(s);
    int32_t badge_hit_x = (s->idx == 0u && ext->intro_frames < LIVE_INTRO_FRAMES && s->active_pipe != LIVE_PIPE_OTHER_PP) ? 140 : 84;
    if (kind == 0u) {
        if (s->armed == LIVE_ARMED) {
            return (px >= 64 && px <= 572 && py >= 184 && py <= 290) ? 1u : 0u;
        }
        if (px >= 0 && px <= badge_hit_x && py >= 426 && py <= 479) return 1u;
        if (py >= 420 && py <= 479) return 1u;
        return 0u;
    }

    live_lock(s);
    if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) != LIVE_MAGIC ||
        s->armed == LIVE_DISARMED_BY_PLAYBACK || query_live_view_state(s) == 0) {
        live_unlock(s);
        return 0u;
    }
    if (s->menu_hidden) {
        s->menu_hidden = 0u;
        find_osd_maps(s);
    }

    int32_t dx = rx - px;
    int32_t dy = ry - py;
    if (s->armed == 0u) {
        if ((px >= 0 && px <= badge_hit_x && py >= 426 && py <= 479) ||
            (py >= 420 && dy <= -32)) {
            s->armed = LIVE_ARMED;
            s->menu_hidden = 0u;
            s->skip_first_menu = 0u;
            s->peek_stock = 0u;
            find_osd_maps(s);
            sync_pipeline(s, 1);
            draw_banner(s);
            {
                uint32_t pp_raw = 0xffffffffu;
                (void)read_hw_pipeline(s, &pp_raw);
                log_line("pp_raw", pp_raw);
            }
            log_line("touch_summon", s->idx);
            live_unlock(s);
            return 1u;
        }
        live_unlock(s);
        return 0u;
    }

    if (sync_pipeline(s, 1)) {
        draw_banner(s);
        live_unlock(s);
        return 1u;
    }

    uint32_t n = LP->n_presets;
    if (n < 2u || n > (uint32_t)LIVE_MAX_SLOTS) {
        live_unlock(s);
        return 0u;
    }
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    if (ady >= 28 && ady > adx && dy > 0) {
        s->armed = 0u;
        if (s->peek_stock) {
            s->peek_stock = 0u;
            apply_preset(s->idx);
        }
        draw_corner_badge(s);
        log_line("touch_hide", s->idx);
        live_unlock(s);
        return 1u;
    }
    if (has_pp8_target(s) && adx < 24 && ry >= 188 && ry <= 220 && rx >= 72 && rx <= 148) {
        uint8_t hw = detect_hw_pipeline(s);
        if (s->active_pipe == LIVE_PIPE_PP8) {
            s->pipe_override = (hw == LIVE_PIPE_STD) ? LIVE_PIPE_OVR_AUTO : LIVE_PIPE_OVR_STD;
        } else {
            s->pipe_override = (hw == LIVE_PIPE_PP8) ? LIVE_PIPE_OVR_AUTO : LIVE_PIPE_OVR_PP8;
        }
        sync_pipeline(s, 1);
        draw_banner(s);
        log_line("touch_pipe", ((uint32_t)s->pipe_override << 8) | s->active_pipe);
        live_unlock(s);
        return 1u;
    }
    if (s->active_pipe == LIVE_PIPE_OTHER_PP) {
        if (ry >= 221 && ry <= 268 && rx >= 200 && rx <= 436) {
            s->armed = 0u;
            draw_corner_badge(s);
            log_line("touch_lock", s->idx);
        }
        live_unlock(s);
        return 1u;
    }
    if (adx >= 24 && adx >= ady) {
        s->peek_stock = 0u;
        s->idx = (dx < 0) ? ((s->idx + 1u >= n) ? 0u : (s->idx + 1u))
                          : ((s->idx == 0u) ? (n - 1u) : (s->idx - 1u));
        apply_preset(s->idx);
        draw_banner(s);
        log_line("touch_swipe", s->idx);
        live_unlock(s);
        return 1u;
    }

    if (ry >= 188 && ry <= 220) {
        if (s->active_pipe == LIVE_PIPE_STD && rx >= 150 && rx <= 238) {
            s->grain_override = (uint8_t)((s->grain_override + 1u) % 6u);
            publish_state(s, s->idx);
            draw_banner(s);
            log_line("touch_grain", s->grain_override);
        } else if (s->active_pipe == LIVE_PIPE_STD && rx >= 242 && rx <= 330) {
            s->hal_override = (uint8_t)((s->hal_override + 1u) % 5u);
            publish_state(s, s->idx);
            draw_banner(s);
            log_line("touch_hal", s->hal_override);
        } else if (rx >= 492 && rx <= 564) {
            s->peek_stock = s->peek_stock ? 0u : 1u;
            apply_preset(s->peek_stock ? 0u : s->idx);
            draw_banner(s);
            log_line("touch_peek", s->peek_stock);
        }
    } else if (ry >= 221 && ry <= 268) {
        if (rx >= 72 && rx <= 196) {
            s->peek_stock = 0u;
            s->idx = (s->idx == 0u) ? (n - 1u) : (s->idx - 1u);
            apply_preset(s->idx);
            draw_banner(s);
            log_line("touch_prev", s->idx);
        } else if (rx >= 440 && rx <= 564) {
            s->peek_stock = 0u;
            s->idx = (s->idx + 1u >= n) ? 0u : (s->idx + 1u);
            apply_preset(s->idx);
            draw_banner(s);
            log_line("touch_next", s->idx);
        } else if (rx >= 200 && rx <= 436) {
            s->armed = 0u;
            if (s->peek_stock) {
                s->peek_stock = 0u;
                apply_preset(s->idx);
            }
            draw_corner_badge(s);
            log_line("touch_lock", s->idx);
        }
    } else if (ry >= 269 && ry <= 286) {
        for (uint32_t c = 0; c < 5u; c++) {
            int32_t dx0 = (int32_t)(238u + c * 32u);
            if (rx >= dx0 && rx <= dx0 + 30) {
                s->peek_stock = 0u;
                jump_to_category(s, c);
                apply_preset(s->idx);
                draw_banner(s);
                log_line("touch_cat", (c << 16) | s->idx);
                break;
            }
        }
    }
    live_unlock(s);
    return 1u;
}

static void publish_touch_cb(int enable) {
    if (!enable) {
        sc3(10, (long)LIVE_TOUCH_CB_PATH, 0, 0); /* unlink */
        return;
    }
    uint32_t rec[3];
    rec[0] = LIVE_TOUCH_MAGIC;
    rec[1] = (uint32_t)(uintptr_t)&live_touch_dispatch;
    uint32_t h = 2166136261u;
    const uint8_t *b = (const uint8_t *)rec;
    for (uint32_t i = 0; i < 8u; i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    rec[2] = h;
    int fd = (int)sc3(5, (long)LIVE_TOUCH_CB_PATH, 0x241, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)rec, 12);
        sc3(6, fd, 0, 0);
    }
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
