/* Arrivederci Live v3: Universal OSD & Fail-Safe Live-View Preset Selector (SMOD v2 + ACTION)
 * for Sony ILCE-6400 (FW 2.00, av-cam.bin dd8f8d0c...).
 *
 * Activated from MENU -> Mods -> Arrivederci Live:
 *   - core.c posts synthetic MENU to close the Mods menu; our Hook 1 rewrites it in-place
 *     to KEY_S1_PRESS + KEY_S1_REL so Gallery/Playback ALWAYS exits straight into Live View,
 *     then after ~800 ms enters STATE_ARMED.
 *   - Active OSD Discovery queries the live RenderTargetOGL -> EGLSurface -> dmpNative::Window
 *     BMP[0..1] pointer chain directly (supporting DRAM, ESRAM /dev/mem, gl_common, LCD & EVF),
 *     with /proc/self/maps fallback across /dev/stream and /dev/mem (0x96000, 0x78000, 0x6B000,
 *     and 0x81000).
 *   - Strict Fail-Safe: GraphicsEngine::renderFrame is NEVER suppressed unless a valid mapped
 *     OSD surface is confirmed (osd_a != 0 && fb_w >= 320 && fb_h >= 240 && fb_stride >= fb_w*2).
 *   - Responsive Cinema Dock renders centered at the bottom of the live (fb_w x fb_h) surface
 *     with strict bounds checks and fb_stride row stepping on both OSD_A and OSD_B.
 *   - LEFT/UP/WHEEL_CCW/DIAL_CCW and RIGHT/DOWN/WHEEL_CW/DIAL_CW cycle live through
 *     Stock (OFF) + 7 3-stage ISP looks:
 *       1: NEUTRAL G4   (Phantom A7sIII G4)
 *       2: ICEBLUE G4   (Phantom A7sIII G4)
 *       3: JAMAICA G4   (Phantom A7sIII G4)
 *       4: TUNGSTEN G4  (Phantom A7sIII G4)
 *       5: UTOPIA G4    (Phantom A7sIII G4)
 *       6: ARRI CLASSIC (camera-verified v5 baseline)
 *       7: S-CINETONE   (3-stage Rec.709 S-Cinetone model)
 *   - ENTER (Center OK) locks the preset, wipes the dock, clears hud_suppressed=0,
 *     and triggers invalidateAll(gfxeng+0x94) so Sony's stock HUD returns immediately.
 *   - Real S1 / MENU / REC / PLAY disarm cleanly, restore stock HUD, and pass through.
 *
 * Guarded ISP writes: every target page (EC gamma, B8 color matrix, RefAdr[0] 3D LUT,
 * CC_TUNING_PA) is verified before writing (fail-closed on foreign values).
 * Log: /tmp_bt/mods/arrivederci_live.log
 */
#include <stdint.h>
#include "arrivederci_live_data.h"

#define LIVE_MAGIC      0x41524c38u /* "ARL8" */

/* Lifecycle states */
#define STATE_IDLE          0u
#define STATE_ENTERING_LV   1u
#define STATE_ARMED         2u

/* ILCE-6400 2.00 verified physical addresses (E0505, E0555, E0556) */
#ifdef TARGET_ILCE6400A
#define GAMMA_PA        0x03e560c4u
#define COLOR_PA        0x0444fdc8u
#define CC_TUNING_PA    0x0444ed96u
#define REFADR0_PA      0x044b191bu
#else
#define GAMMA_PA          0x03e5363cu
#define COLOR_PA          0x0444b1d4u
#define CC_TUNING_PA      0x0442d8b8u
#define REFADR0_PA        0x04490025u
/* Live CC output object (0x643cc384 -> PA 0x043cc384, NOT saved to /setting/Backup.bin,
 * E0505/E0555) and CamCore 3D LUT stage block (0x64426af8 -> PA 0x04426af8, E0505). */
#define CC_LIVE_COMMIT    1
#define CC_OUT_PA         0x043cc384u
#define CC_LIVE_COPY1_PA  0x043cc4b0u /* CC + 0x12c: live 3x3 Q10 matrix copy 1 */
#define CC_LIVE_COPY2_PA  0x043cca0au /* CC + 0x686: live 3x3 Q10 matrix copy 2 */
#define CC_LUT_BANK_PA    0x043cc430u /* CC + 0xac : uint32_t eSRAM 1620-B bank VA */
#define CC_LUT_REQ_PA     0x043cc434u /* CC + 0xb0 : uint8_t CamCore 3D LUT upload req */
#define LUT_STAGE_BANK_PA 0x04426b0cu /* 0x64426af8 + 0x14: stage bank VA */
#define LUT_STAGE_REQ_PA  0x04426b10u /* 0x64426af8 + 0x18: stage upload req */
#define AV_ORIL_VA_LO     0x635c6000u
#define AV_ORIL_VA_HI     0x645ff000u
#define AV_ORIL_VA_OFF    0x60000000u
#endif

/* libObj.so offsets from live mapping base (ref base 0x05D18000, ILCE-6400 FW 2.00).
 * Stored as offsets rather than ref VAs so pack_mod_v2 never double-relocates them. */
#define LIBOBJ_OFF_EVMGR_SLOT 0x01371984u /* 0x07089984 - 0x05D18000 */
#define LIBOBJ_OFF_GFX_CTX    0x013f0118u /* g_gfx_ctx -> RenderTargetOGL (+0x10) */
#define LIBOBJ_OFF_OP_NEW     0x000fd974u /* 0x05E15974 - 0x05D18000 */
#define LIBOBJ_OFF_EV_CTOR    0x000fce20u /* 0x05E14E20 - 0x05D18000 */
#define LIBOBJ_OFF_EVMGR_PUSH 0x00100d5du /* 0x05E18D5D - 0x05D18000 (Thumb) */
#define LIBOBJ_OFF_INVALIDATE 0x007b1603u /* 0x064C9603 - 0x05D18000 (Thumb) */

/* EventManager::push event IDs (verified on ILCE-6400 2.00) */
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
#define KEY_MOVIE_PRESS 0x15010042u
#define KEY_PLAY_PRESS  0x150100e2u
#define KEY_PLAY_REL    0x150100e1u
#define KEY_S1_PRESS    0x15010022u /* S1 Half-Shutter press (0x15010020 + 2) */
#define KEY_S1_REL      0x15010021u /* S1 Half-Shutter release (0x15010020 + 1) */
#define KEY_S2_PRESS    0x15010032u /* S2 Full-Shutter press (0x15010030 + 2) */
#define KEY_USB_CONN    0x15040012u /* USB Connect (disarm cleanly if USB attached) */
#define KEY_USB_DISC    0x15040011u
#define KEY_WHEEL_CW    0x1507004au
#define KEY_WHEEL_CCW   0x1507004bu
#define KEY_DIAL_CW     0x1507003au
#define KEY_DIAL_CCW    0x1507003bu

/* OSD framebuffer geometry constants & known /dev/stream / ESRAM sizes */
#define OSD_96K_BYTES   0x00096000u /* 640x480 RGBA4444 (stride 1280) */
#define OSD_78K_BYTES   0x00078000u /* 640x384 RGBA4444 (stride 1280) */
#define OSD_6A4_BYTES   0x0006a400u /* 532x400 RGBA4444 (alloc_w 544, stride 1088) */
#define OSD_6B0_BYTES   0x0006b000u /* 532x400 page-rounded mmap size */
#define OSD_81K_BYTES   0x00081000u /* 528,384 B Live View /dev/stream pair */
#define OSD_A_PA        0x23a80000u
#define OSD_B_PA        0x23b16000u
#define OSD_LV_A_PA     0x23c30000u
#define OSD_LV_B_PA     0x23cb0000u
#define DOCK_H          94u

/* Modern Sony Alpha Pro RGBA4444 palette: (R<<12)|(G<<8)|(B<<4)|A */
#define COL_TRANSP      0x0000u
#define COL_DOCK_BG     0x112Cu /* dark translucent graphite */
#define COL_DOCK_BDR    0x445Eu /* crisp subtle slate border */
#define COL_CARD_BG     0x123Du /* ghost chip fill */
#define COL_CARD_BDR    0x334Eu /* ghost chip border */
#define COL_ACT_BG      0x223Fu /* elevated active pill fill */
#define COL_ORANGE      0xE62Fu /* Sony Alpha Pro orange */
#define COL_ORANGE_DIM  0x842Fu /* muted orange */
#define COL_WHITE       0xFFFFu /* crisp pure white */
#define COL_SILVER      0xBBDFu /* bright secondary text */
#define COL_MUTED       0x779Fu /* subtle hint / ghost text */
#define COL_DOT_OFF     0x556Eu /* inactive carousel dot */

struct arri_live_state {
    uint32_t magic;              /* +0  */
    char     status[16];         /* +4  : read by mlv2 core.c for Mods tab row */
    uint32_t state;              /* +20 : STATE_IDLE / STATE_ENTERING_LV / STATE_ARMED */
    uint32_t hud_suppressed;     /* +24 : 1 while GraphicsEngine::renderFrame is suppressed */
    uint32_t force_stock_redraw; /* +28 : 1 to call invalidateAll(gfxeng+0x94) on next frame */
    uint32_t skip_first_menu;    /* +32 : 1 to ignore core.c post_menu_key() */
    uint32_t skip_synth_s1;      /* +36 : >0 while posting synthetic S1 press/release */
    uint32_t swallow_enter_rel;  /* +40 : 1 to swallow matching KEY_ENTER_REL after lock */
    uint32_t idx;                /* +44 : 0 = STOCK (OFF), 1..ARRI_N_LOOKS = active look */
    uint32_t dirty;              /* +48 : 1 when render thread should redraw OSD A/B */
    uint32_t need_full_clear;    /* +52 : 1 when render thread should clear y=0..479 */
    uint32_t thread_gen;         /* +56 : single-owner render thread generation */
    uint32_t thread_running;     /* +60 : 1 while render thread is alive */
    uint32_t enter_seq;          /* +64 : incremented on each arri_live_life(1) activation */
    uint32_t osd_a;              /* +68 : /dev/stream OSD_A VA */
    uint32_t osd_b;              /* +72 : /dev/stream OSD_B VA */
    uint32_t libobj_base;        /* +76 : libObj.so base VA from /proc/self/maps */
    uint32_t sabin_mounted;      /* +80 : optional SABIN mount state */
    uint32_t synth_s1_stage;     /* +84 : 0=nudge, 1=post exit-gallery, 2=done (UI thread) */
    uint32_t in_playback;        /* +88 : 1 if Playback/Gallery mode was active */
    uint32_t sup_hits;           /* +92 : number of suppressed stock renderFrame calls */
    uint32_t fb_w;               /* +96 : active OSD visible width in pixels */
    uint32_t fb_h;               /* +100: active OSD visible height in pixels */
    uint32_t fb_stride;          /* +104: active OSD row stride in bytes */
    uint32_t fb_bytes;           /* +108: active OSD byte size (fb_stride * fb_h) */
    uint32_t osd_src;            /* +112: 0=none, 1=gfx_bmp, 2=maps_stream, 3=maps_mem */
    uint32_t osd_pa_a;           /* +116: physical address of OSD_A */
    uint32_t gfx_w;              /* +120: live RenderTargetOGL width */
    uint32_t gfx_h;              /* +124: live RenderTargetOGL height */
};
_Static_assert(sizeof(struct arri_live_state) <= 128u, "arri_live_state exceeds 128B bss");

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((volatile struct arri_live_state *)__smod_bss)

extern uint32_t arri_original_event_push(void *mgr, void *ev, uint32_t notify)
    __attribute__((visibility("hidden")));
extern void arri_original_osd_draw(void *gfxeng)
    __attribute__((visibility("hidden")));

/* ---------------- Freestanding Linux ARM EABI syscalls ---------------- */

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

#ifdef SABIN_EMBEDDED
static long sc5(long n, long a, long b, long c, long d, long e) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7) : "memory");
    return r0;
}
#endif

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static int append_dec(char *buf, int n, uint32_t v) {
    static const uint32_t pows[6] = {100000u, 10000u, 1000u, 100u, 10u, 1u};
    int started = 0;
    for (int i = 0; i < 6; i++) {
        uint32_t p = pows[i];
        uint32_t d = 0u;
        while (v >= p) {
            v -= p;
            d++;
        }
        if (d || started || i == 5) {
            buf[n++] = (char)('0' + d);
            started = 1;
        }
    }
    return n;
}

static void log_evt(const char *tag, uint32_t idx, char g, char c, char l3, char s) {
    char buf[128];
    int n = 0;
    while (tag[n] && n < 16) { buf[n] = tag[n]; n++; }
    buf[n++] = ' '; buf[n++] = 'i'; buf[n++] = '=';
    buf[n++] = (char)('0' + (idx < 10u ? idx : 9u));
    buf[n++] = ' '; buf[n++] = 'g'; buf[n++] = '='; buf[n++] = g;
    buf[n++] = ' '; buf[n++] = 'c'; buf[n++] = '='; buf[n++] = c;
    buf[n++] = ' '; buf[n++] = 'l'; buf[n++] = '='; buf[n++] = l3;
    buf[n++] = ' '; buf[n++] = 's'; buf[n++] = '='; buf[n++] = s;
    volatile struct arri_live_state *st = ST;
    buf[n++] = ' '; buf[n++] = 'w'; buf[n++] = '=';
    n = append_dec(buf, n, st->fb_w);
    buf[n++] = ' '; buf[n++] = 'h'; buf[n++] = '=';
    n = append_dec(buf, n, st->fb_h);
    buf[n++] = ' '; buf[n++] = 'a'; buf[n++] = '='; buf[n++] = st->osd_a ? '1' : '0';
    buf[n++] = ' '; buf[n++] = 'b'; buf[n++] = '='; buf[n++] = st->osd_b ? '1' : '0';
    buf[n++] = ' '; buf[n++] = 's'; buf[n++] = 'u'; buf[n++] = 'p'; buf[n++] = '=';
    n = append_dec(buf, n, st->sup_hits);
    buf[n++] = '\n';
    long fd = sc3(5, (long)"/tmp_bt/mods/arrivederci_live.log", 0x441, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)buf, n);
        sc3(6, fd, 0, 0);
    }
}

static void sleep_ms(uint32_t ms) {
    uint32_t ts[2];
    uint32_t sec = 0u;
    while (ms >= 1000u) {
        sec++;
        ms -= 1000u;
    }
    ts[0] = sec;
    ts[1] = ms * 1000000u;
    sc3(162 /* nanosleep */, (long)ts, 0, 0);
}

/* ---------------- Dynamic OSD A/B & libObj.so discovery via /proc/self/maps ---------------- */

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

static int str_contains(const char *s, const char *needle) {
    for (; *s; s++) {
        const char *a = s;
        const char *b = needle;
        while (*b && *a == *b) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

static int is_valid_ptr(uint32_t p) {
    return (p >= 0x00010000u && p < 0xbf000000u && (p & 3u) == 0u);
}

static int probe_gfx_osd(volatile struct arri_live_state *s) {
    /* Direct active-OSD pointer chain verified on ILCE-6400 FW 2.00 libObj.so:
     *   g_gfx_ctx = *(libobj_base + 0x013F0118)
     *   rt        = *(g_gfx_ctx + 0x10)       (RenderTargetOGL; w=+0x14, h=+0x16)
     *   surf      = *(rt + 0x16C)             (EGLSurface)
     *   nwin      = *(surf + 0x70)            (type *(+0x04) == 0 -> Window)
     *   dwin      = *(nwin + 0x0C)            (dmpNative::Window)
     *   ring      = dwin + 0x58               (vec_begin=+0x58, vec_end=+0x5C)
     *   bmp[i]    = vec_begin[i * 2]          (info=+0x04, va=+0x08)
     *   info: vis_w=+0x10, vis_h=+0x12, alloc_w=+0x18, alloc_h=+0x1A, fmt=+0x1C, pa=+0x24
     * Works identically for DRAM, ESRAM (/dev/mem), gl_common, Rear LCD, and EVF.
     * Returns: 0 = unavailable, 1 = valid unchanged, 2 = valid changed. */
    uint32_t b = s->libobj_base;
    if (!is_valid_ptr(b)) return 0;
    uint32_t ctx = *(const volatile uint32_t *)(b + LIBOBJ_OFF_GFX_CTX);
    if (!is_valid_ptr(ctx)) return 0;
    uint32_t rt = *(const volatile uint32_t *)(ctx + 0x10u);
    if (!is_valid_ptr(rt)) return 0;

    uint32_t gw = (uint32_t)(*(const volatile uint16_t *)(rt + 0x14u));
    uint32_t gh = (uint32_t)(*(const volatile uint16_t *)(rt + 0x16u));
    if (gw >= 160u && gw <= 1280u && gh >= 120u && gh <= 1024u) {
        s->gfx_w = gw;
        s->gfx_h = gh;
    }

    uint32_t surf = *(const volatile uint32_t *)(rt + 0x16cu);
    if (!is_valid_ptr(surf)) return 0;
    uint32_t nwin = *(const volatile uint32_t *)(surf + 0x70u);
    if (!is_valid_ptr(nwin)) return 0;
    if (*(const volatile uint32_t *)(nwin + 0x04u) != 0u) return 0;
    uint32_t dwin = *(const volatile uint32_t *)(nwin + 0x0cu);
    if (!is_valid_ptr(dwin)) return 0;

    uint32_t ring = dwin + 0x58u;
    uint32_t vec_begin = *(const volatile uint32_t *)(ring + 0x58u);
    uint32_t vec_end   = *(const volatile uint32_t *)(ring + 0x5cu);
    if (!is_valid_ptr(vec_begin) || !is_valid_ptr(vec_end) || vec_end <= vec_begin) return 0;
    uint32_t span = vec_end - vec_begin;
    if (span < 8u || span > 64u || (span & 7u) != 0u) return 0;

    uint32_t count = span >> 3;
    uint32_t va_a = 0u, va_b = 0u, pa_a = 0u;
    uint32_t fw = 0u, fh = 0u, fstride = 0u, fbytes = 0u;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t bmp = *(const volatile uint32_t *)(vec_begin + i * 8u);
        if (!is_valid_ptr(bmp)) continue;
        uint32_t info = *(const volatile uint32_t *)(bmp + 0x04u);
        uint32_t va   = *(const volatile uint32_t *)(bmp + 0x08u);
        if (!is_valid_ptr(info) || !is_valid_ptr(va)) continue;
        uint32_t vis_w   = (uint32_t)(*(const volatile uint16_t *)(info + 0x10u));
        uint32_t vis_h   = (uint32_t)(*(const volatile uint16_t *)(info + 0x12u));
        uint32_t alloc_w = (uint32_t)(*(const volatile uint16_t *)(info + 0x18u));
        uint32_t alloc_h = (uint32_t)(*(const volatile uint16_t *)(info + 0x1au));
        uint32_t fmt     = *(const volatile uint32_t *)(info + 0x1cu);
        uint32_t pa      = *(const volatile uint32_t *)(info + 0x24u);
        /* Require RGBA4444 (fmt == 1, 2 Bpp) and valid OSD bounds */
        if (fmt != 1u || vis_w < 320u || vis_w > 1280u || vis_h < 240u || vis_h > 1024u) continue;
        if (alloc_w < vis_w || alloc_w > 2048u || alloc_h < vis_h || alloc_h > 1024u) continue;
        uint32_t stride = alloc_w * 2u;
        uint32_t bytes  = stride * vis_h;
        if (!va_a) {
            va_a = va;
            pa_a = pa;
            fw = vis_w;
            fh = vis_h;
            fstride = stride;
            fbytes = bytes;
        } else if (!va_b && va != va_a && vis_w == fw && vis_h == fh && stride == fstride) {
            va_b = va;
        }
    }
    if (!va_a) return 0;

    int changed = (s->osd_a != va_a || s->osd_b != va_b ||
                   s->fb_w != fw || s->fb_h != fh || s->fb_stride != fstride);
    if (changed) {
        s->osd_a = va_a;
        s->osd_b = va_b;
        s->fb_w = fw;
        s->fb_h = fh;
        s->fb_stride = fstride;
        s->fb_bytes = fbytes;
        s->osd_src = 1u;
        s->osd_pa_a = pa_a;
        __sync_synchronize();
        return 2;
    }
    return 1;
}

static void dump_stream_diag(const char *buf, uint32_t total_len) {
    long fd = sc3(5, (long)"/tmp_bt/mods/arrivederci_stream.log", 0x241 /* O_WRONLY|O_CREAT|O_TRUNC */, 0644);
    if (fd < 0) return;
    char hdr[32];
    int hn = 0;
    hdr[hn++] = 'n'; hdr[hn++] = '=';
    hn = append_dec(hdr, hn, total_len);
    hdr[hn++] = '\n';
    sc3(4, fd, (long)hdr, hn);
    const char *p = buf;
    while (*p) {
        const char *e = p;
        while (*e && *e != '\n') e++;
        /* Dump /dev/stream and /dev/mem lines (ESRAM OSD maps via /dev/mem) */
        int hit = 0;
        for (const char *q = p; q + 6 <= e; q++) {
            if ((q[0] == 's' && q[1] == 't' && q[2] == 'r' &&
                 q[3] == 'e' && q[4] == 'a' && q[5] == 'm') ||
                (q + 8 <= e && q[0] == '/' && q[1] == 'd' && q[2] == 'e' &&
                 q[3] == 'v' && q[4] == '/' && q[5] == 'm' && q[6] == 'e' && q[7] == 'm')) {
                hit = 1;
                break;
            }
        }
        if (hit) {
            long len = (long)(e - p) + (*e == '\n' ? 1 : 0);
            sc3(4, fd, (long)p, len);
        }
        p = *e ? e + 1 : e;
    }
    sc3(6, fd, 0, 0);
}

static void discover_maps(volatile struct arri_live_state *s) {
    const uint32_t map_sz = 131072u; /* 128 KiB, matches ModsUI full-file read */
    long mem = sc6(192 /* mmap2 */, 0, (long)map_sz, 3 /* PROT_RW */, 0x22 /* PRIV|ANON */, -1, 0);
    if (mem < 0 && mem > -4096) return;
    char *buf = (char *)mem;

    int fd = (int)sc3(5, (long)"/proc/self/maps", 0, 0);
    if (fd == -4) fd = (int)sc3(5, (long)"/proc/self/maps", 0, 0);
    uint32_t n = 0u;
    if (fd >= 0) {
        int retries = 0;
        while (n < map_sz - 1u) {
            int r = (int)sc3(3, fd, (long)(buf + n), (long)(map_sz - 1u - n));
            if (r == -4 || r == -11) {
                if (++retries <= 64) continue;
                break;
            }
            if (r <= 0) break;
            retries = 0;
            n += (uint32_t)r;
        }
        sc3(6, fd, 0, 0);
    }
    buf[n] = '\0';

    /* Candidate pairs from /proc/self/maps (/dev/stream and /dev/mem rw-s VMAs) */
    uint32_t lib = 0u;
    uint32_t a96 = 0u, b96 = 0u, pa96 = 0u, src96 = 0u;
    uint32_t fb96_a = 0u, fb96_b = 0u, fb96_pa = 0u, fb96_src = 0u;
    uint32_t a78 = 0u, b78 = 0u, pa78 = 0u, src78 = 0u;
    uint32_t a6a = 0u, b6a = 0u, pa6a = 0u, src6a = 0u;
    uint32_t a81 = 0u, b81 = 0u, pa81 = 0u, src81 = 0u;

    char *p = buf;
    while (*p) {
        char *e = p;
        while (*e && *e != '\n') e++;
        char saved = *e;
        *e = '\0';
        int n1 = 0, n2 = 0, n3 = 0;
        uint32_t lo = parse_hex(p, &n1);
        if (n1 > 0 && p[n1] == '-') {
            const char *q = p + n1 + 1;
            uint32_t hi = parse_hex(q, &n2);
            q += n2;
            while (*q == ' ') q++;
            int is_rws = (q[0] == 'r' && q[1] == 'w' && q[3] == 's');
            while (*q && *q != ' ') q++; /* perms */
            while (*q == ' ') q++;
            uint32_t off = parse_hex(q, &n3);
            q += n3;
            uint32_t sz = (hi > lo) ? (hi - lo) : 0u;
            int is_stream = str_contains(q, "/dev/stream");
            int is_devmem = !is_stream && str_contains(q, "/dev/mem");
            uint32_t src_tag = is_stream ? 2u : 3u;

            if (sz > 0u && (is_stream || is_devmem)) {
                /* Priority 1: 640x480 (0x96000) */
                if (is_stream && sz >= OSD_96K_BYTES) {
                    if (off == OSD_A_PA) { a96 = lo; pa96 = off; src96 = 2u; }
                    else if (off == OSD_B_PA) { b96 = lo; }
                }
                if (is_rws && sz == OSD_96K_BYTES) {
                    if (!fb96_a) { fb96_a = lo; fb96_pa = off; fb96_src = src_tag; }
                    else if (!fb96_b && lo != fb96_a) { fb96_b = lo; }
                }
                /* Priority 2: 640x384 (0x78000) */
                if (is_rws && sz == OSD_78K_BYTES) {
                    if (!a78) { a78 = lo; pa78 = off; src78 = src_tag; }
                    else if (!b78 && lo != a78) { b78 = lo; }
                }
                /* Priority 3: 532x400 (0x6A400 / 0x6B000 page-aligned) */
                if (is_rws && (sz == OSD_6A4_BYTES || sz == OSD_6B0_BYTES)) {
                    if (!a6a) { a6a = lo; pa6a = off; src6a = src_tag; }
                    else if (!b6a && lo != a6a) { b6a = lo; }
                }
                /* Priority 4: 0x81000 Live View pair (PA 0x23C30000 / 0x23CB0000) */
                if (is_stream && sz == OSD_81K_BYTES) {
                    if (off == OSD_LV_A_PA) { a81 = lo; pa81 = off; src81 = 2u; }
                    else if (off == OSD_LV_B_PA) { b81 = lo; }
                    else if (is_rws) {
                        if (!a81) { a81 = lo; pa81 = off; src81 = 2u; }
                        else if (!b81 && lo != a81) { b81 = lo; }
                    }
                }
            }
            if (!lib && off == 0u && str_contains(q, "libObj.so")) {
                lib = lo;
            }
        }
        *e = saved;
        p = saved ? (e + 1) : e;
    }

    if (lib) s->libobj_base = lib;

    /* Primary discovery: direct active-OSD pointer chain from RenderTargetOGL -> BMP[0..1].
     * Works for DRAM, ESRAM (/dev/mem), gl_common, Rear LCD, and EVF with exact geometry. */
    if (probe_gfx_osd(s) > 0) {
        sc3(91 /* munmap */, mem, (long)map_sz, 0);
        return;
    }

    /* Fallback discovery: select best mapped /dev/stream or /dev/mem OSD pair */
    if (!a96) { a96 = fb96_a; pa96 = fb96_pa; src96 = fb96_src; }
    if (!b96) { b96 = (fb96_b && fb96_b != a96) ? fb96_b : ((fb96_a && fb96_a != a96) ? fb96_a : 0u); }

    uint32_t na = 0u, nb = 0u, nw = 0u, nh = 0u, nstride = 0u, nbytes = 0u, nsrc = 0u, npa = 0u;
    if (a96) {
        na = a96; nb = b96; nw = 640u; nh = 480u; nstride = 1280u; nbytes = OSD_96K_BYTES;
        nsrc = src96; npa = pa96;
    } else if (a78) {
        na = a78; nb = b78; nw = 640u; nh = 384u; nstride = 1280u; nbytes = OSD_78K_BYTES;
        nsrc = src78; npa = pa78;
    } else if (a6a) {
        na = a6a; nb = b6a; nw = 532u; nh = 400u; nstride = 1088u; nbytes = OSD_6A4_BYTES;
        nsrc = src6a; npa = pa6a;
    } else if (a81) {
        /* 0x81000 (528,384 B): NEVER write 640x480 (0x96000) into 0x81000!
         * Use live (gfx_w, gfx_h) if valid and <= 0x81000, else safe 640x384 (0x78000 <= 0x81000). */
        uint32_t gw = s->gfx_w;
        uint32_t gh = s->gfx_h;
        uint32_t aw = (gw + 31u) & ~31u;
        if (gw >= 320u && gw <= 640u && gh >= 240u && gh <= 480u &&
            aw * 2u * gh <= OSD_81K_BYTES) {
            nw = gw;
            nh = gh;
            nstride = aw * 2u;
            nbytes = nstride * gh;
        } else {
            nw = 640u;
            nh = 384u;
            nstride = 1280u;
            nbytes = OSD_78K_BYTES;
        }
        na = a81; nb = b81; nsrc = src81; npa = pa81;
    }

    if (!na) {
        /* Fail-safe diagnostic only when no valid OSD surface was found */
        dump_stream_diag(buf, n);
    }
    sc3(91 /* munmap */, mem, (long)map_sz, 0);

    s->osd_a = na;
    s->osd_b = nb;
    s->fb_w = nw;
    s->fb_h = nh;
    s->fb_stride = nstride;
    s->fb_bytes = nbytes;
    s->osd_src = nsrc;
    s->osd_pa_a = npa;
    if (!na || nw < 320u || nh < 240u) {
        s->hud_suppressed = 0u;
    }
    __sync_synchronize();
}

/* ---------------- Guarded Single-Page /dev/mem ISP Swapper ---------------- */

static uint32_t read_elem(const volatile void *p, int sz, uint32_t i) {
    if (sz == 4) return ((const volatile uint32_t *)p)[i];
    if (sz == 2) return ((const volatile uint16_t *)p)[i];
    return p ? ((const volatile uint8_t *)p)[i] : 0u;
}

static uint32_t read_ref(const void *p, int sz, uint32_t i) {
    return p ? read_elem(p, sz, i) : 0u;
}

static int match_mem(const volatile void *p, int sz, uint32_t n, const void *ref) {
    for (uint32_t i = 0; i < n; i++) {
        if (read_elem(p, sz, i) != read_ref(ref, sz, i)) return 0;
    }
    return 1;
}

static char swap_gamma(int fd, uint32_t idx) {
    long base = sc6(192, 0, 4096, 3, 1, fd, (long)(GAMMA_PA >> 12));
    if (base < 0 && base > -4096) return 'm';
    volatile uint32_t *p = (volatile uint32_t *)(base + (GAMMA_PA & 0xfffu));
    const uint32_t *target = (idx == 0u) ? GAMMA_STOCK : GAMMA_LOOKS[idx - 1u];

    char code = 'x';
    if (match_mem(p, 4, 96u, target)) {
        code = 'a';
    } else {
        int known = match_mem(p, 4, 96u, GAMMA_STOCK);
        for (uint32_t k = 0; !known && k < ARRI_N_LOOKS; k++) {
            if (match_mem(p, 4, 96u, GAMMA_LOOKS[k])) known = 1;
        }
        if (known) {
            for (uint32_t i = 0; i < 96u; i++) p[i] = target[i];
            __asm__ volatile("dsb" ::: "memory");
            code = match_mem(p, 4, 96u, target) ? 'w' : 'v';
        }
    }
    sc3(91, base, 4096, 0);
    return code;
}

static char swap_matrix_at(volatile uint16_t *p, const int16_t *target) {
    if (match_mem(p, 2, 9u, target)) return 'a';
    int known = match_mem(p, 2, 9u, COLOR_STOCK);
    for (uint32_t k = 0; !known && k < ARRI_N_LOOKS; k++) {
        if (match_mem(p, 2, 9u, COLOR_LOOKS[k])) known = 1;
    }
    if (!known) return 'x';
    for (uint32_t i = 0; i < 9u; i++) p[i] = (uint16_t)target[i];
    __asm__ volatile("dsb" ::: "memory");
    return match_mem(p, 2, 9u, target) ? 'w' : 'v';
}

static char swap_color(int fd, uint32_t idx) {
    long base = sc6(192, 0, 4096, 3, 1, fd, (long)(COLOR_PA >> 12));
    if (base < 0 && base > -4096) return 'm';
    volatile uint16_t *p = (volatile uint16_t *)(base + (COLOR_PA & 0xfffu));
    const int16_t *target = (idx == 0u) ? COLOR_STOCK : COLOR_LOOKS[idx - 1u];

    char code = swap_matrix_at(p, target);
    sc3(91, base, 4096, 0);

#ifdef CC_LIVE_COMMIT
    /* Live commit: mirror the new 3x3 matrix directly into both non-backed-up CC output
     * copies (+0x12c at PA 0x043cc4b0, +0x686 at PA 0x043cca0a) using the same fail-closed
     * known-matrix guard. Both live copies reside inside page 0x043cc000. */
    if (code == 'w' || code == 'a') {
        long cbase = sc6(192, 0, 4096, 3, 1, fd, (long)(CC_OUT_PA >> 12));
        if (!(cbase < 0 && cbase > -4096)) {
            (void)swap_matrix_at((volatile uint16_t *)(cbase + (CC_LIVE_COPY1_PA & 0xfffu)), target);
            (void)swap_matrix_at((volatile uint16_t *)(cbase + (CC_LIVE_COPY2_PA & 0xfffu)), target);
            sc3(91, cbase, 4096, 0);
        }
    }
#endif
    return code;
}

#ifdef CC_LIVE_COMMIT
static int commit_live_3dlut(int fd, uint32_t idx) {
    /* Pack the 5x9x9 YCbCr 3D LUT into CamCore's active 1620-byte (0x654 B) eSRAM staging
     * bank pointed to by CC+0xac (PA 0x043cc430) and assert the software upload request
     * byte at CC+0xb0 (PA 0x043cc434) + stage block 0x64426af8+0x18 (PA 0x04426b10) so
     * CamCore 0x63bf9f2c uploads immediately in Live View without waiting for MENU exit. */
    long cc_base = sc6(192, 0, 4096, 3, 1, fd, (long)(CC_OUT_PA >> 12));
    if (cc_base < 0 && cc_base > -4096) return 0;

    uint32_t bank_va = *(const volatile uint32_t *)(cc_base + (CC_LUT_BANK_PA & 0xfffu));
    if (bank_va < AV_ORIL_VA_LO || bank_va > AV_ORIL_VA_HI || (bank_va & 3u) != 0u) {
        sc3(91, cc_base, 4096, 0);
        return 0;
    }

    uint32_t bank_pa = bank_va - AV_ORIL_VA_OFF;
    uint32_t page_off = bank_pa & 0xfffu;
    uint32_t map_len = ((page_off + 1620u) > 4096u) ? 8192u : 4096u;
    long bbase = sc6(192, 0, (long)map_len, 3, 1, fd, (long)(bank_pa >> 12));
    if (bbase < 0 && bbase > -4096) {
        sc3(91, cc_base, 4096, 0);
        return 0;
    }

    volatile uint32_t *dst = (volatile uint32_t *)(bbase + page_off);
    if (idx == 0u) {
        for (uint32_t s = 0; s < 405u; s++) dst[s] = 0u;
    } else {
        const uint8_t *planes = REFADR_LOOKS[idx - 1u];
        for (uint32_t s = 0; s < 405u; s++) {
            uint32_t node = (uint32_t)ESRAM_PERM[s];
            uint32_t dy  = (uint32_t)planes[node]        & 0x7fu;
            uint32_t dcb = (uint32_t)planes[node + 405u] & 0x7fu;
            uint32_t dcr = (uint32_t)planes[node + 810u] & 0x7fu;
            dst[s] = (dy << 16) | (dcb << 8) | dcr;
        }
    }
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, bbase, (long)map_len, 0);

    /* Assert CC+0xb0 upload request (copied every VD frame by 0x63da542a to stage+0x18). */
    *(volatile uint8_t *)(cc_base + (CC_LUT_REQ_PA & 0xfffu)) = 1u;
    __asm__ volatile("dsb" ::: "memory");
    sc3(91, cc_base, 4096, 0);

    /* Also assert stage+0x18 (PA 0x04426b10) when stage+0x14 holds the matching bank VA. */
    long st_base = sc6(192, 0, 4096, 3, 1, fd, (long)(LUT_STAGE_BANK_PA >> 12));
    if (!(st_base < 0 && st_base > -4096)) {
        if (*(const volatile uint32_t *)(st_base + (LUT_STAGE_BANK_PA & 0xfffu)) == bank_va) {
            *(volatile uint8_t *)(st_base + (LUT_STAGE_REQ_PA & 0xfffu)) = 1u;
            __asm__ volatile("dsb" ::: "memory");
        }
        sc3(91, st_base, 4096, 0);
    }
    return 1;
}
#endif

static char swap_refadr(int fd, uint32_t idx) {
    static const uint16_t cc_bypass = 0xffffu;
    static const uint16_t cc_enable = 0x0000u;

    long cbase = sc6(192, 0, 4096, 3, 1, fd, (long)(CC_TUNING_PA >> 12));
    if (cbase < 0 && cbase > -4096) return 'm';
    volatile uint16_t *cp = (volatile uint16_t *)(cbase + (CC_TUNING_PA & 0xfffu));
    uint16_t cur = *cp;
    /* Fail-closed: refuse any write if CC_TUNING_PA holds a foreign value */
    if (cur != cc_bypass && cur != cc_enable) {
        sc3(91, cbase, 4096, 0);
        return 'x';
    }
    if (idx == 0u && cur == cc_bypass) {
        sc3(91, cbase, 4096, 0);
        return 'a';
    }

    /* When disabling (idx == 0), restore CC_TUNING_PA = 0xFFFF first so 3D LUT is
     * bypassed immediately even if av-cam wrote scratch bytes into REFADR0_PA. */
    if (idx == 0u) {
        *cp = cc_bypass;
        __asm__ volatile("dsb" ::: "memory");
        if (*cp != cc_bypass) {
            sc3(91, cbase, 4096, 0);
            return 'v';
        }
    }

    long rbase = sc6(192, 0, 4096, 3, 1, fd, (long)(REFADR0_PA >> 12));
    if (rbase < 0 && rbase > -4096) {
        sc3(91, cbase, 4096, 0);
        return 'm';
    }
    volatile uint8_t *rp = (volatile uint8_t *)(rbase + (REFADR0_PA & 0xfffu));
    const uint8_t *target = (idx == 0u) ? 0 : REFADR_LOOKS[idx - 1u];

    char code = 'a';
    if (!match_mem(rp, 1, 1215u, target)) {
        for (uint32_t i = 0; i < 1215u; i++) rp[i] = target ? target[i] : 0u;
        __asm__ volatile("dsb" ::: "memory");
        code = match_mem(rp, 1, 1215u, target) ? 'w' : 'v';
    }
    sc3(91, rbase, 4096, 0);

    if (idx != 0u && code != 'v' && cur != cc_enable) {
        *cp = cc_enable;
        __asm__ volatile("dsb" ::: "memory");
        if (*cp != cc_enable) code = 'v';
    }
    sc3(91, cbase, 4096, 0);

#ifdef CC_LIVE_COMMIT
    if (code != 'v' && commit_live_3dlut(fd, idx)) {
        code = 'u';
    }
#endif
    return code;
}

/* ---------------- SABIN bind-mount helper (optional, disabled by default) ---------------- */
#ifdef SABIN_EMBEDDED
static const char *sabin_src(int i) {
    switch (i) {
        case 0: return "/tmp_bt/mods/sabin/dcv_psf_table_movie_bayer.bin";
        case 1: return "/tmp_bt/mods/sabin/dcv_psf_table_movie_4k.bin";
        case 2:
        case 3: return "/tmp_bt/mods/sabin/spica_c_zero.bin";
        case 4: return "/tmp_bt/mods/sabin/spica_musashi_mov_4k_y_tap_step1.bin";
        default: return "/tmp_bt/mods/sabin/spica_musashi_mov_4k_y_tap_step2.bin";
    }
}

static const char *sabin_dst(int i) {
    switch (i) {
        case 0: return "/usr/sabin/dcv_psf_table_movie_bayer.bin";
        case 1: return "/usr/sabin/dcv_psf_table_movie_4k.bin";
        case 2: return "/usr/sabin/spica_musashi_mov_4k_c_tap_step1.bin";
        case 3: return "/usr/sabin/spica_musashi_mov_4k_c_tap_step2.bin";
        case 4: return "/usr/sabin/spica_musashi_mov_4k_y_tap_step1.bin";
        default: return "/usr/sabin/spica_musashi_mov_4k_y_tap_step2.bin";
    }
}

static int write_all(long fd, const uint8_t *buf, uint32_t len) {
    uint32_t pos = 0;
    while (pos < len) {
        long w = sc3(4, fd, (long)(buf + pos), (long)(len - pos));
        if (w <= 0) return -1;
        pos += (uint32_t)w;
    }
    return 0;
}

static int ensure_file(const char *path, const uint8_t *data, uint32_t len) {
    long fd = sc3(5, (long)path, 01 | 0100 | 01000, 0644);
    if (fd < 0) return -1;
    int rc = 0;
    if (data) {
        rc = write_all(fd, data, len);
    } else {
        uint8_t zeros[256];
        for (uint32_t i = 0; i < sizeof(zeros); i++) zeros[i] = 0;
        uint32_t left = len;
        while (left > 0) {
            uint32_t chunk = left > sizeof(zeros) ? sizeof(zeros) : left;
            if (write_all(fd, zeros, chunk) < 0) { rc = -1; break; }
            left -= chunk;
        }
    }
    sc3(6, fd, 0, 0);
    return rc;
}
#endif

static char sync_sabin(volatile struct arri_live_state *s, int want_on) {
#ifdef SABIN_EMBEDDED
    if (want_on && s->sabin_mounted) return 'a';
    if (!want_on && !s->sabin_mounted) return 'a';
    if (want_on) {
        sc3(39, (long)"/tmp_bt/mods/sabin", 0755, 0);
#ifdef SABIN_Y_TAP_ZERO
        if (ensure_file(sabin_src(0), SABIN_DCV_BAYER, sizeof(SABIN_DCV_BAYER)) < 0 ||
            ensure_file(sabin_src(1), SABIN_DCV_4K, sizeof(SABIN_DCV_4K)) < 0 ||
            ensure_file(sabin_src(2), 0, 40000u) < 0 ||
            ensure_file(sabin_src(4), 0, 48000u) < 0 ||
            ensure_file(sabin_src(5), 0, 48000u) < 0) return 'e';
#else
        if (ensure_file(sabin_src(0), SABIN_DCV_BAYER, sizeof(SABIN_DCV_BAYER)) < 0 ||
            ensure_file(sabin_src(1), SABIN_DCV_4K, sizeof(SABIN_DCV_4K)) < 0 ||
            ensure_file(sabin_src(2), 0, 40000u) < 0 ||
            ensure_file(sabin_src(4), SABIN_Y_TAP_1, sizeof(SABIN_Y_TAP_1)) < 0 ||
            ensure_file(sabin_src(5), SABIN_Y_TAP_2, sizeof(SABIN_Y_TAP_2)) < 0) return 'e';
#endif
        char res = 'm';
        for (int i = 0; i < 6; i++) {
            if (sc5(21, (long)sabin_src(i), (long)sabin_dst(i), 0, 4096, 0) < 0) res = 'e';
        }
        if (res == 'm') s->sabin_mounted = 1u;
        return res;
    } else {
        for (int i = 0; i < 6; i++) sc3(52, (long)sabin_dst(i), 2, 0);
        s->sabin_mounted = 0u;
        return 'u';
    }
#else
    (void)s; (void)want_on;
    return 'n';
#endif
}

static void update_status(volatile struct arri_live_state *s, uint32_t idx) {
    const char *src = (idx == 0u) ? "Off" : ARRI_NAMES[idx];
    int i = 0;
    for (; src[i] && i < 15; i++) s->status[i] = src[i];
    s->status[i] = '\0';
}

static void apply_preset(volatile struct arri_live_state *s, uint32_t idx, const char *tag) {
    if (idx >= ARRI_N_PRESETS) return;
    update_status(s, idx);
    int fd = (int)sc3(5, (long)"/dev/mem", 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        log_evt(tag, idx, 'o', 'o', 'o', 'n');
        return;
    }
    char g = swap_gamma(fd, idx);
    char c = swap_color(fd, idx);
    char l3 = swap_refadr(fd, idx);
    sc3(6, fd, 0, 0);
    char sb = sync_sabin(s, idx != 0u);
    log_evt(tag, idx, g, c, l3, sb);
}

/* ---------------- Compact 5x7 Font & Modern Cinema Dock Renderer ---------------- */

static const uint8_t *glyph5x7(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    static const uint8_t g_space[5] = {0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_dash[5]  = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t g_dot[5]   = {0x00,0x60,0x60,0x00,0x00};
    static const uint8_t g_lparen[5]= {0x00,0x1c,0x22,0x41,0x00};
    static const uint8_t g_rparen[5]= {0x00,0x41,0x22,0x1c,0x00};
    static const uint8_t g_slash[5] = {0x20,0x10,0x08,0x04,0x02};
    static const uint8_t g_colon[5] = {0x00,0x36,0x36,0x00,0x00};
    static const uint8_t g_lt[5]    = {0x08,0x14,0x22,0x41,0x00};
    static const uint8_t g_gt[5]    = {0x41,0x22,0x14,0x08,0x00};
    static const uint8_t g_digits[10][5] = {
        {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
        {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4b,0x31},
        {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
        {0x3c,0x4a,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1e},
    };
    static const uint8_t g_alpha[26][5] = {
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
    };
    if (c >= 'A' && c <= 'Z') return g_alpha[c - 'A'];
    if (c >= '0' && c <= '9') return g_digits[c - '0'];
    if (c == '-') return g_dash;
    if (c == '.') return g_dot;
    if (c == '(') return g_lparen;
    if (c == ')') return g_rparen;
    if (c == '/') return g_slash;
    if (c == ':') return g_colon;
    if (c == '<') return g_lt;
    if (c == '>') return g_gt;
    return g_space;
}

static uint32_t str_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

struct osd_geom {
    uint32_t w;
    uint32_t h;
    uint32_t stride_px;
    uint32_t stride_b;
    uint32_t bytes;
    uint32_t dock_x;
    uint32_t dock_y;
    uint32_t dock_w;
    uint32_t dock_h;
};

static int calc_osd_geom(volatile struct arri_live_state *s, struct osd_geom *g) {
    uint32_t w = s->fb_w;
    uint32_t h = s->fb_h;
    uint32_t sb = s->fb_stride;
    uint32_t bytes = s->fb_bytes;
    if (w < 320u || w > 1280u || h < 240u || h > 1024u) return 0;
    if (sb < w * 2u || (sb & 1u) != 0u || bytes < sb * h) return 0;
    g->w = w;
    g->h = h;
    g->stride_b = sb;
    g->stride_px = sb >> 1;
    g->bytes = sb * h;
    g->dock_h = DOCK_H;
    g->dock_w = (w >= 620u) ? 592u : (w - 24u);
    g->dock_x = (w - g->dock_w) >> 1;
    g->dock_y = h - g->dock_h - 10u;
    return 1;
}

static inline void put_px(volatile uint16_t *fb, const struct osd_geom *g,
                          uint32_t x, uint32_t y, uint16_t col) {
    if (x < g->w && y < g->h) {
        fb[y * g->stride_px + x] = col;
    }
}

static void fill_rrect(volatile uint16_t *fb, const struct osd_geom *g,
                       uint32_t x0, uint32_t y0, uint32_t w, uint32_t h,
                       uint32_t r, uint16_t fill, uint16_t bdr, uint32_t bdr_w) {
    if (w == 0u || h == 0u) return;
    uint32_t x1 = x0 + w - 1u;
    uint32_t y1 = y0 + h - 1u;
    for (uint32_t y = y0; y <= y1; y++) {
        if (y >= g->h) break;
        uint32_t dy = (y - y0 < r) ? (r - (y - y0)) : ((y1 - y < r) ? (r - (y1 - y)) : 0u);
        uint32_t inset = 0u;
        if (dy > 0u) {
            /* Clean integer quarter-circle corner inset (r <= 8) */
            uint32_t r2 = r * r;
            uint32_t dy2 = dy * dy;
            uint32_t dx = r;
            while (dx > 0u && dx * dx + dy2 > r2) dx--;
            inset = r - dx;
        }
        uint32_t lx = x0 + inset;
        uint32_t rx = x1 - inset;
        for (uint32_t x = lx; x <= rx; x++) {
            if (x >= g->w) break;
            int is_bdr = (y < y0 + bdr_w || y > y1 - bdr_w ||
                          x < lx + bdr_w || x > rx - bdr_w);
            fb[y * g->stride_px + x] = is_bdr ? bdr : fill;
        }
    }
}

static void draw_text_1x(volatile uint16_t *fb, const struct osd_geom *g,
                         uint32_t x, uint32_t y, const char *s, uint16_t col) {
    for (uint32_t i = 0; s[i]; i++, x += 6u) {
        const uint8_t *gl = glyph5x7(s[i]);
        for (uint32_t cx = 0; cx < 5u; cx++) {
            uint8_t bits = gl[cx];
            for (uint32_t ry = 0; ry < 7u; ry++) {
                if ((bits >> ry) & 1u) put_px(fb, g, x + cx, y + ry, col);
            }
        }
    }
}

static void draw_text_2x(volatile uint16_t *fb, const struct osd_geom *g,
                         uint32_t x, uint32_t y, const char *s, uint16_t col) {
    for (uint32_t i = 0; s[i]; i++, x += 12u) {
        const uint8_t *gl = glyph5x7(s[i]);
        for (uint32_t cx = 0; cx < 5u; cx++) {
            uint8_t bits = gl[cx];
            for (uint32_t ry = 0; ry < 7u; ry++) {
                if (!((bits >> ry) & 1u)) continue;
                uint32_t px = x + cx * 2u;
                uint32_t py = y + ry * 2u;
                put_px(fb, g, px,      py,      col);
                put_px(fb, g, px + 1u, py,      col);
                put_px(fb, g, px,      py + 1u, col);
                put_px(fb, g, px + 1u, py + 1u, col);
            }
        }
    }
}

static void draw_swatch_dot(volatile uint16_t *fb, const struct osd_geom *g,
                            uint32_t cx, uint32_t cy, uint16_t col) {
    /* 10x10 rounded color dot */
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= 18) {
                int px = (int)cx + dx;
                int py = (int)cy + dy;
                if (px >= 0 && py >= 0) {
                    put_px(fb, g, (uint32_t)px, (uint32_t)py, (d2 >= 13) ? COL_WHITE : col);
                }
            }
        }
    }
}

static void render_dock_to(uint32_t addr, const struct osd_geom *g, uint32_t idx, int clear) {
    if (!addr) return;
    volatile uint16_t *fb = (volatile uint16_t *)addr;
    uint32_t dx0 = g->dock_x;
    uint32_t dy0 = g->dock_y;
    uint32_t dw0 = g->dock_w;
    uint32_t dh0 = g->dock_h;

    /* Clear entire dock bounding box first (also wipes cleanly on clear==1) */
    for (uint32_t y = dy0; y < dy0 + dh0 && y < g->h; y++) {
        volatile uint16_t *row = fb + y * g->stride_px;
        for (uint32_t x = dx0; x < dx0 + dw0 && x < g->w; x++) row[x] = COL_TRANSP;
    }
    if (clear) return;

    /* 1. Outer translucent glass dock with rounded corners + subtle orange top accent */
    fill_rrect(fb, g, dx0, dy0, dw0, dh0, 8u, COL_DOCK_BG, COL_DOCK_BDR, 1u);
    for (uint32_t x = dx0 + 18u; x + 18u < dx0 + dw0; x++) {
        put_px(fb, g, x, dy0 + 1u, COL_ORANGE);
    }

    /* 2. Top status header inside dock (y = dy0 + 8) */
    draw_text_1x(fb, g, dx0 + 16u, dy0 + 8u, "ARRIVEDERCI", COL_ORANGE);
    if (dw0 >= 340u) {
        const char *mode_lbl = (idx == 0u) ? "STOCK S-LOG3" : "3-STAGE ISP LUT";
        draw_text_1x(fb, g, dx0 + 126u, dy0 + 8u, mode_lbl, COL_MUTED);
    }

    /* Right-aligned preset index counter "1/7" or "OFF" */
    char cnt[8];
    if (idx == 0u) {
        cnt[0] = 'O'; cnt[1] = 'F'; cnt[2] = 'F'; cnt[3] = '\0';
    } else {
        cnt[0] = (char)('0' + idx);
        cnt[1] = '/';
        cnt[2] = (char)('0' + ARRI_N_LOOKS);
        cnt[3] = '\0';
    }
    uint32_t cw = str_len(cnt) * 6u;
    draw_text_1x(fb, g, dx0 + dw0 - 16u - cw, dy0 + 8u, cnt, COL_SILVER);

    /* 3. Responsive horizontal carousel (y = dy0 + 22 .. + 62) */
    uint32_t prev_idx = (idx == 0u) ? (ARRI_N_PRESETS - 1u) : (idx - 1u);
    uint32_t next_idx = (idx + 1u >= ARRI_N_PRESETS) ? 0u : (idx + 1u);
    uint16_t bdr_col = (idx == 0u) ? COL_SILVER : COL_ORANGE;
    uint32_t ax, aw;

    if (dw0 >= 420u) {
        aw = (dw0 >= 540u) ? 236u : 204u;
        uint32_t lw = (dw0 - aw - 52u) >> 1;
        uint32_t lh = 34u;
        uint32_t ly = dy0 + 25u;

        /* Left ghost chip (previous preset) */
        uint32_t lx = dx0 + 14u;
        fill_rrect(fb, g, lx, ly, lw, lh, 6u, COL_CARD_BG, COL_CARD_BDR, 1u);
        draw_text_1x(fb, g, lx + 8u, ly + 14u, "<", COL_ORANGE_DIM);
        const char *prev_nm = ARRI_NAMES[prev_idx];
        uint32_t pw = str_len(prev_nm) * 6u;
        uint32_t px = lx + 18u + ((lw > 24u + pw) ? (lw - 24u - pw) / 2u : 0u);
        draw_text_1x(fb, g, px, ly + 14u, prev_nm, COL_MUTED);

        /* Right ghost chip (next preset) */
        uint32_t rx = dx0 + dw0 - 14u - lw;
        fill_rrect(fb, g, rx, ly, lw, lh, 6u, COL_CARD_BG, COL_CARD_BDR, 1u);
        draw_text_1x(fb, g, rx + lw - 14u, ly + 14u, ">", COL_ORANGE_DIM);
        const char *next_nm = ARRI_NAMES[next_idx];
        uint32_t nw = str_len(next_nm) * 6u;
        uint32_t nx = rx + 6u + ((lw > 24u + nw) ? (lw - 24u - nw) / 2u : 0u);
        draw_text_1x(fb, g, nx, ly + 14u, next_nm, COL_MUTED);

        ax = dx0 + ((dw0 - aw) >> 1);
    } else {
        aw = dw0 - 28u;
        ax = dx0 + 14u;
    }

    /* Center elevated active pill */
    uint32_t ay = dy0 + 22u, ah = 40u;
    fill_rrect(fb, g, ax, ay, aw, ah, 7u, COL_ACT_BG, bdr_col, 2u);

    const char *cur_nm = ARRI_NAMES[idx];
    uint32_t cur_w = str_len(cur_nm) * 12u;
    uint32_t total_w = 18u + cur_w;
    if (aw >= total_w + 16u) {
        uint32_t tx = ax + ((aw - total_w) >> 1);
        draw_swatch_dot(fb, g, tx + 5u, ay + 20u, ARRI_SWATCH[idx]);
        draw_text_2x(fb, g, tx + 18u, ay + 13u, cur_nm, COL_WHITE);
    } else {
        uint32_t cur_w1 = str_len(cur_nm) * 6u;
        uint32_t total_w1 = 18u + cur_w1;
        uint32_t tx = ax + ((aw > total_w1) ? (aw - total_w1) >> 1 : 8u);
        draw_swatch_dot(fb, g, tx + 5u, ay + 20u, ARRI_SWATCH[idx]);
        draw_text_1x(fb, g, tx + 18u, ay + 17u, cur_nm, COL_WHITE);
    }

    /* 4. Progress dot bar (y = dy0 + 69..73) */
    uint32_t dots_w = (ARRI_N_PRESETS - 1u) * 10u + 18u;
    uint32_t dot_x = dx0 + ((dw0 > dots_w) ? (dw0 - dots_w) >> 1 : 0u);
    uint32_t dot_y = dy0 + 69u;
    for (uint32_t i = 0; i < ARRI_N_PRESETS; i++) {
        uint32_t dw = (i == idx) ? 16u : 4u;
        uint16_t dc = (i == idx) ? bdr_col : COL_DOT_OFF;
        for (uint32_t y = dot_y; y < dot_y + 4u; y++) {
            for (uint32_t x = dot_x; x < dot_x + dw; x++) put_px(fb, g, x, y, dc);
        }
        dot_x += dw + 6u;
    }

    /* 5. Bottom minimalist control hint bar (y = dy0 + 80) */
    const char *hint = "</>/WHEEL SWITCH   OK LOCK   S1 SHOOT";
    uint32_t hw = str_len(hint) * 6u;
    uint32_t hx = dx0 + ((dw0 > hw) ? (dw0 - hw) >> 1 : 8u);
    draw_text_1x(fb, g, hx, dy0 + 80u, hint, COL_MUTED);
}

static void flush_osd_range(uint32_t addr, uint32_t len) {
    if (!addr || !len) return;
    __asm__ volatile("dsb" ::: "memory");
    sc3(0x000f0002l /* ARM cacheflush */, (long)addr, (long)(addr + len), 0);
}

static void clear_rows_to(uint32_t addr, const struct osd_geom *g, uint32_t y0, uint32_t y1) {
    if (!addr || y0 >= y1 || y1 > g->h) return;
    if (((addr | g->stride_b) & 3u) == 0u) {
        uint32_t row_words = g->stride_b >> 2;
        for (uint32_t y = y0; y < y1; y++) {
            volatile uint32_t *dst = (volatile uint32_t *)(addr + y * g->stride_b);
            for (uint32_t i = 0; i < row_words; i++) dst[i] = 0u;
        }
    } else {
        volatile uint16_t *fb = (volatile uint16_t *)addr;
        for (uint32_t y = y0; y < y1; y++) {
            volatile uint16_t *row = fb + y * g->stride_px;
            for (uint32_t x = 0; x < g->w; x++) row[x] = 0u;
        }
    }
}

static void clear_full_and_draw_dock(volatile struct arri_live_state *s) {
    struct osd_geom g;
    if (!calc_osd_geom(s, &g)) return;
    uint32_t idx = s->idx;
    if (idx >= ARRI_N_PRESETS) idx = 0u;
    if (s->osd_a) {
        clear_rows_to(s->osd_a, &g, 0u, g.h);
        render_dock_to(s->osd_a, &g, idx, 0);
        flush_osd_range(s->osd_a, g.bytes);
    }
    if (s->osd_b) {
        clear_rows_to(s->osd_b, &g, 0u, g.h);
        render_dock_to(s->osd_b, &g, idx, 0);
        flush_osd_range(s->osd_b, g.bytes);
    }
}

static void clear_dock(volatile struct arri_live_state *s) {
    struct osd_geom g;
    if (!calc_osd_geom(s, &g)) return;
    uint32_t off = g.dock_y * g.stride_b;
    uint32_t len = (g.h - g.dock_y) * g.stride_b;
    if (s->osd_a) {
        clear_rows_to(s->osd_a, &g, g.dock_y, g.h);
        flush_osd_range(s->osd_a + off, len);
    }
    if (s->osd_b) {
        clear_rows_to(s->osd_b, &g, g.dock_y, g.h);
        flush_osd_range(s->osd_b + off, len);
    }
}

static void disarm_and_restore(volatile struct arri_live_state *s, const char *tag) {
    s->state = STATE_IDLE;
    s->dirty = 0u;
    s->need_full_clear = 0u;
    s->skip_first_menu = 0u;
    s->skip_synth_s1 = 0u;
    __sync_synchronize();
    clear_dock(s);
    s->force_stock_redraw = 1u;
    __sync_synchronize();
    s->hud_suppressed = 0u;
    __sync_synchronize();
    log_evt(tag, s->idx, '-', '-', '-', '-');
}

/* ---------------- Synthetic Event Posting (Force Live View from Gallery) ---------------- */

static int post_libobj_event(volatile struct arri_live_state *s, uint32_t ev_id) {
    /* MUST only be called on a real Sony im.elf pthread (never from raw clone() thread)! */
    uint32_t b = s->libobj_base;
    if (!b) return 0;
    uint32_t slot = *(const volatile uint32_t *)(b + LIBOBJ_OFF_EVMGR_SLOT);
    uint32_t mgr = slot ? *(const volatile uint32_t *)slot : 0u;
    if (!mgr) return 0;
    void *ev = ((void *(*)(uint32_t))(b + LIBOBJ_OFF_OP_NEW))(16u);
    if (!ev) return 0;
    ((void (*)(void *, uint32_t, uint8_t, uint8_t))(b + LIBOBJ_OFF_EV_CTOR))(ev, ev_id, 4u, 1u);
    ((void (*)(uint32_t, void *, uint32_t))(b + LIBOBJ_OFF_EVMGR_PUSH))(mgr, ev, 1u);
    return 1;
}

/* ---------------- 60 FPS Single-Owner Render Thread ---------------- */

static int osd_needs_repair(volatile struct arri_live_state *s) {
    struct osd_geom g;
    if (!calc_osd_geom(s, &g)) return 0;
    /* Verify top/center transparent live-view region and dock accent line on OSD_A & OSD_B */
    uint32_t clear_pts[3] = {
        16u * g.stride_px + 16u,
        (g.dock_y >> 1) * g.stride_px + (g.w >> 1),
        16u * g.stride_px + (g.w - 40u),
    };
    uint32_t accent_pt = (g.dock_y + 1u) * g.stride_px + (g.dock_x + 32u);
    for (int b = 0; b < 2; b++) {
        uint32_t addr = (b == 0) ? s->osd_a : s->osd_b;
        if (!addr) continue;
        const volatile uint16_t *fb = (const volatile uint16_t *)addr;
        for (int i = 0; i < 3; i++) {
            if (fb[clear_pts[i]] != COL_TRANSP) return 1;
        }
        if (fb[accent_pt] != COL_ORANGE) return 1;
    }
    return 0;
}

static int has_valid_osd(volatile struct arri_live_state *s) {
    return (s->osd_a != 0u && s->fb_w >= 320u && s->fb_h >= 240u &&
            s->fb_stride >= s->fb_w * 2u && s->fb_bytes >= s->fb_stride * s->fb_h);
}

__attribute__((noreturn, used)) static void arri_thread(void) {
    volatile struct arri_live_state *s = ST;
    uint32_t my_gen = s->thread_gen;
    s->thread_running = 1u;
    __sync_synchronize();
    sc3(172 /* prctl */, 15 /* PR_SET_NAME */, (long)"ArriLive", 0);

    uint32_t last_enter_seq = 0u;
    uint32_t last_gfx_w = 0u;
    uint32_t last_gfx_h = 0u;

    for (;;) {
        if (s->thread_gen != my_gen) {
            s->thread_running = 0u;
            __sync_synchronize();
            sc3(1 /* exit */, 0, 0, 0);
        }

        uint32_t st = s->state;
        if (st == STATE_IDLE) {
            sleep_ms(25u);
            continue;
        }

        if (st == STATE_ENTERING_LV) {
            uint32_t seq = s->enter_seq;
            if (seq == last_enter_seq) {
                sleep_ms(16u);
                continue;
            }
            last_enter_seq = seq;

            /* 1. Wait for core.c's post_menu_key() -> KEY_S1_PRESS + KEY_S1_REL rewrite
             *    in arri_event_push (up to 400 ms), then wait ~800 ms for ViewSettingMenu
             *    -> ActionOpenRecMode (Live View) to finish mounting cleanly even from Gallery. */
            for (uint32_t w = 0; w < 20u; w++) {
                sleep_ms(20u);
                if (s->state != STATE_ENTERING_LV || s->enter_seq != seq || s->thread_gen != my_gen) {
                    break;
                }
                if (s->synth_s1_stage >= 2u) {
                    break;
                }
            }
            if (s->state != STATE_ENTERING_LV || s->enter_seq != seq || s->thread_gen != my_gen) {
                continue;
            }

            sleep_ms(800u);
            if (s->state != STATE_ENTERING_LV || s->enter_seq != seq || s->thread_gen != my_gen) {
                continue;
            }

            discover_maps(s);
            last_gfx_w = s->gfx_w;
            last_gfx_h = s->gfx_h;

            /* Strict Fail-Safe: only suppress stock HUD if a valid OSD surface is mapped */
            s->hud_suppressed = has_valid_osd(s) ? 1u : 0u;
            s->skip_first_menu = 0u;
            s->need_full_clear = 1u;
            s->dirty = 1u;
            __sync_synchronize();
            s->state = STATE_ARMED;
            __sync_synchronize();
            log_evt("armed", s->idx, '-', '-', '-', '-');
            continue;
        }

        /* STATE_ARMED: 60 FPS single-owner OSD loop */
        uint32_t gw = s->gfx_w;
        uint32_t gh = s->gfx_h;
        int geom_changed = (gw >= 320u && gh >= 240u && (gw != last_gfx_w || gh != last_gfx_h));
        if (!has_valid_osd(s) || geom_changed) {
            if (geom_changed) {
                last_gfx_w = gw;
                last_gfx_h = gh;
            }
            discover_maps(s);
            if (has_valid_osd(s)) {
                s->hud_suppressed = 1u;
                s->need_full_clear = 1u;
                s->dirty = 1u;
                __sync_synchronize();
            } else {
                s->hud_suppressed = 0u;
                __sync_synchronize();
            }
        }
        if (has_valid_osd(s) && (s->need_full_clear || s->dirty || osd_needs_repair(s))) {
            s->need_full_clear = 0u;
            s->dirty = 0u;
            __sync_synchronize();
            clear_full_and_draw_dock(s);
            /* If disarmed concurrently mid-draw, ensure next Sony frame redraws stock HUD */
            if (s->state != STATE_ARMED) {
                clear_dock(s);
                s->force_stock_redraw = 1u;
                __sync_synchronize();
            }
        }
        sleep_ms(16u);
    }
}

static int start_thread(volatile struct arri_live_state *s) {
    s->thread_gen++;
    __sync_synchronize();
    long stk = sc6(192 /* mmap2 */, 0, 16384, 3 /* PROT_RW */, 0x22 /* PRIV|ANON */, -1, 0);
    if (stk < 0 && stk > -4096) return 0;
    register long r0 __asm__("r0") = 0x00050f00; /* VM|FS|FILES|SIGHAND|THREAD|SYSVSEM */
    register long r1 __asm__("r1") = stk + 16384 - 64;
    register long r2 __asm__("r2") = 0;
    register long r3 __asm__("r3") = 0;
    register long r4 __asm__("r4") = 0;
    register long r5 __asm__("r5") = (long)arri_thread;
    register long r7 __asm__("r7") = 120;        /* clone */
    __asm__ volatile(
        "svc #0\n\t"
        "cmp r0, #0\n\t"
        "bne 1f\n\t"
        "blx r5\n\t"
        "movs r7, #1\n\t"
        "svc #0\n\t"
        "1:\n\t"
        : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory", "cc", "lr");
    if (r0 <= 0) {
        sc3(91 /* munmap */, stk, 16384, 0);
        return 0;
    }
    return 1;
}

/* ---------------- Hook 2: ux::gfxeng::GraphicsEngine::renderFrame ---------------- */

__attribute__((visibility("default")))
void arri_osd_draw_hook(void *gfxeng) {
    volatile struct arri_live_state *s = ST;
    if (s->magic == LIVE_MAGIC) {
        /* Capture live active OSD geometry & VA directly from RenderTargetOGL -> BMP[0..1] */
        int probed = probe_gfx_osd(s);
        if (probed == 2 && s->state == STATE_ARMED) {
            s->need_full_clear = 1u;
            s->dirty = 1u;
            __sync_synchronize();
        }
        /* Strict Fail-Safe: NEVER suppress stock renderFrame unless a valid OSD surface is mapped */
        if (s->hud_suppressed && has_valid_osd(s)) {
            s->sup_hits++;
            return;
        }
        if (s->force_stock_redraw) {
            s->force_stock_redraw = 0u;
            __sync_synchronize();
            if (s->libobj_base && gfxeng) {
                typedef void (*inv_all_fn)(void *);
                inv_all_fn inv_all = (inv_all_fn)(s->libobj_base + LIBOBJ_OFF_INVALIDATE);
                inv_all((uint8_t *)gfxeng + 0x94u);
            }
            log_evt("rst", s->idx, '-', '-', '-', '-');
        }
    }
    arri_original_osd_draw(gfxeng);
}

/* ---------------- Hook 1: EventManager::push ---------------- */

static uint32_t rewrite_menu_to_s1(volatile struct arri_live_state *s,
                                   void *mgr, void *ev, uint32_t notify) {
    /* Rewrite core.c's synthetic KEY_MENU_EVENT in-place to KEY_S1_PRESS (0x15010022)
     * and follow immediately with KEY_S1_REL (0x15010021). ViewSettingMenu handles S1
     * directly via ActionOpenRecMode -> straight to Live View even when MENU was opened
     * from Gallery/Playback (zero intermediate return to Playback). */
    s->skip_first_menu = 0u;
    s->in_playback = 0u;
    *(volatile uint32_t *)((uintptr_t)ev + 4u) = KEY_S1_PRESS;
    __sync_synchronize();
    uint32_t rc = arri_original_event_push(mgr, ev, notify);
    s->skip_synth_s1 = 1u;
    __sync_synchronize();
    post_libobj_event(s, KEY_S1_REL);
    s->skip_synth_s1 = 0u;
    s->synth_s1_stage = 2u;
    __sync_synchronize();
    log_evt("s1", s->idx, '-', '-', '-', '-');
    return rc;
}

__attribute__((visibility("default")))
uint32_t arri_event_push(void *mgr, void *ev, uint32_t notify) {
    volatile struct arri_live_state *s = ST;
    if (s->magic == LIVE_MAGIC && ev) {
        uint32_t id = *(const volatile uint32_t *)((uintptr_t)ev + 4u);
        uint32_t st = s->state;

        if (st == STATE_IDLE) {
            if (s->swallow_enter_rel && id == KEY_ENTER_REL) {
                s->swallow_enter_rel = 0u;
                return 0u;
            }
            if (id == KEY_PLAY_PRESS) {
                s->in_playback ^= 1u;
            } else if (id == KEY_S1_PRESS || id == KEY_S2_PRESS || id == KEY_MOVIE_PRESS) {
                s->in_playback = 0u;
            }
            return arri_original_event_push(mgr, ev, notify);
        }

        if (st == STATE_ENTERING_LV) {
            if (id == KEY_MENU_EVENT && s->skip_first_menu) {
                return rewrite_menu_to_s1(s, mgr, ev, notify);
            }
            if ((id == KEY_S1_PRESS || id == KEY_S1_REL ||
                 id == KEY_PLAY_PRESS || id == KEY_PLAY_REL ||
                 id == KEY_USB_CONN || id == KEY_USB_DISC) && s->skip_synth_s1 > 0u) {
                s->skip_synth_s1--;
                return arri_original_event_push(mgr, ev, notify);
            }
            if (id == KEY_S1_PRESS || id == KEY_S2_PRESS || id == KEY_USB_CONN ||
                id == KEY_MOVIE_PRESS || id == KEY_PLAY_PRESS) {
                if (id == KEY_PLAY_PRESS) s->in_playback = 1u;
                else s->in_playback = 0u;
                disarm_and_restore(s, "cancel_lv");
                return arri_original_event_push(mgr, ev, notify);
            }
            return arri_original_event_push(mgr, ev, notify);
        }

        /* STATE_ARMED */
        if ((id == KEY_S1_PRESS || id == KEY_S1_REL ||
             id == KEY_PLAY_PRESS || id == KEY_PLAY_REL ||
             id == KEY_USB_CONN || id == KEY_USB_DISC) && s->skip_synth_s1 > 0u) {
            s->skip_synth_s1--;
            return arri_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_MENU_EVENT) {
            if (s->skip_first_menu) {
                return rewrite_menu_to_s1(s, mgr, ev, notify);
            }
            disarm_and_restore(s, "menu_exit");
            return arri_original_event_push(mgr, ev, notify);
        }
        if (id == KEY_LEFT_PRESS || id == KEY_UP_PRESS ||
            id == KEY_WHEEL_CCW || id == KEY_DIAL_CCW) {
            s->skip_first_menu = 0u;
            s->idx = (s->idx == 0u) ? (ARRI_N_PRESETS - 1u) : (s->idx - 1u);
            apply_preset(s, s->idx, "prev");
            if (s->thread_running) {
                s->dirty = 1u;
                __sync_synchronize();
            } else {
                clear_full_and_draw_dock(s);
            }
            return 0u;
        }
        if (id == KEY_RIGHT_PRESS || id == KEY_DOWN_PRESS ||
            id == KEY_WHEEL_CW || id == KEY_DIAL_CW) {
            s->skip_first_menu = 0u;
            s->idx = (s->idx + 1u >= ARRI_N_PRESETS) ? 0u : (s->idx + 1u);
            apply_preset(s, s->idx, "next");
            if (s->thread_running) {
                s->dirty = 1u;
                __sync_synchronize();
            } else {
                clear_full_and_draw_dock(s);
            }
            return 0u;
        }
        if (id == KEY_LEFT_REL || id == KEY_RIGHT_REL ||
            id == KEY_UP_REL || id == KEY_DOWN_REL) {
            return 0u;
        }
        if (id == KEY_ENTER_PRESS) {
            s->swallow_enter_rel = 1u;
            disarm_and_restore(s, "lock");
            /* Wake Sony's UI loop with a harmless key-release so renderFrame runs
             * immediately and restores the full stock Live View HUD via force_stock_redraw. */
            post_libobj_event(s, KEY_UP_REL);
            return 0u;
        }
        if (id == KEY_S1_PRESS || id == KEY_S2_PRESS || id == KEY_USB_CONN ||
            id == KEY_MOVIE_PRESS || id == KEY_PLAY_PRESS) {
            if (id == KEY_PLAY_PRESS) s->in_playback = 1u;
            else s->in_playback = 0u;
            disarm_and_restore(s, "mode_exit");
            return arri_original_event_push(mgr, ev, notify);
        }
    }
    return arri_original_event_push(mgr, ev, notify);
}

/* ---------------- Mod Loader v2 Action Entrypoint ---------------- */

__attribute__((visibility("default")))
void arri_live_life(int on) {
    volatile struct arri_live_state *s = ST;
    if (!on) {
        if (s->magic == LIVE_MAGIC) {
            s->thread_gen++;
            disarm_and_restore(s, "off");
        }
        return;
    }

    int was_valid = (s->magic == LIVE_MAGIC);
    uint32_t init_idx = (was_valid && s->idx < ARRI_N_PRESETS) ? s->idx : 1u;
    uint32_t was_sabin = was_valid ? s->sabin_mounted : 0u;
    uint32_t was_running = was_valid ? s->thread_running : 0u;
    uint32_t was_seq = was_valid ? s->enter_seq : 0u;

    if (!was_valid) {
        s->magic = 0u;
        s->thread_gen = 0u;
        s->thread_running = 0u;
        __sync_synchronize();
    }

    s->state = STATE_ENTERING_LV;
    s->hud_suppressed = 0u;
    s->sup_hits = 0u;
    s->force_stock_redraw = 0u;
    s->skip_first_menu = 1u;
    s->skip_synth_s1 = 0u;
    s->synth_s1_stage = 0u;
    s->swallow_enter_rel = 0u;
    s->idx = init_idx;
    s->dirty = 1u;
    s->need_full_clear = 1u;
    s->sabin_mounted = was_sabin;
    discover_maps(s);
    apply_preset(s, s->idx, "arm");
    s->enter_seq = was_seq + 1u;
    __sync_synchronize();
    s->magic = LIVE_MAGIC;
    __sync_synchronize();

    if (!was_running) {
        if (!start_thread(s)) {
            /* Fallback when clone() is unavailable (e.g. single-threaded Unicorn harness):
             * enter STATE_ARMED immediately; only suppress stock HUD if valid OSD is mapped. */
            int ok = has_valid_osd(s);
            s->hud_suppressed = ok ? 1u : 0u;
            s->state = STATE_ARMED;
            if (ok) {
                clear_full_and_draw_dock(s);
            }
            s->dirty = 0u;
            s->need_full_clear = 0u;
            __sync_synchronize();
        }
    }
}
