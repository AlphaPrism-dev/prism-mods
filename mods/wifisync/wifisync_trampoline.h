/* WiFiSync generic capture trampoline: one for every body (study stage 4).
 *
 * The per-profile trampolines of wifisync_hook.S each carry two words for one
 * libmpr.so layout, relocated by Mod Loader v2 (RLC1). This one is compiled once
 * and holds no library address: the site is found at ON (the resolver,
 * wifisync_resolver.h) and the two words it needs are written into the mod's own
 * memory then, by ws_tramp_prepare():
 *
 *   ws_tramp_words[0] = site + 0x10C       the word "ldr r1, [pc, #0x100]" reads
 *   ws_tramp_words[1] = site + 0x0C | 1    where ConPutWriteStill goes on
 *
 * ConPutWriteStill's 12 first bytes are the same on the seven 32-bit firmware sets
 * (study 2.4): push.w {r4-r8, lr}; mov r5, r1; add r7, sp, #0; mov r4, r0;
 * ldr r1, [pc, #0x100]. Only the last one reads the PC: with a 4-aligned site it
 * reads the word at site + 0x10C (Align(site + 0x0A + 4, 4) + 0x100), which the
 * trampoline reads through ws_tramp_words[0] at call time, as the dynamic linker
 * left it (R_ARM_RELATIVE). The four others never read the PC.
 *
 * Path of a call once installed:
 *   site: ldr.w pc, [pc, #4]; nop; nop; .word entry   (the jump, 12 bytes)
 *   entry: save r0-r3, r12, lr and the APSR flags; if both words are set, call
 *          ws_hook_note() (wifisync_mod.c); restore; replay the 12 bytes; resume
 *          at site + 0x0C. If a word is 0 (the code was just reloaded and not yet
 *          prepared), restore and return to the caller instead, as the return
 *          stub of the three-step write does.
 *
 * Order (the same three-step write as today, site_change() in wifisync_mod.c):
 *   ON   1. resolve the site: rs_conput_resolve(img, ws_tramp_head, jump, &c), jump
 *           from ws_tramp_jump() (an ON whose OFF did not run left it there);
 *        2. ws_tramp_prepare_resolved(img, &c, &plan): checks, then the two words,
 *           each followed by a barrier, before any byte of the site changes;
 *        3. ws_tramp_install(&plan, at, site_change): the site must hold its
 *           original bytes (or already our jump: nothing written); site_change()
 *           writes the jump in three aligned-word steps (return stub, pause,
 *           +4 and +8, first word), each with a barrier and a flush on every CPU;
 *           then the 12 bytes are read back.
 *   OFF  4. ws_tramp_restore(&plan, at, site_change): the original bytes back,
 *           only over our own jump, the same three steps; read back.
 *        5. The words stay as they are: a thread may still be inside the
 *           trampoline. Only Mod Loader v2 clears them, when it reloads the code
 *           at the next ON (load_code), which comes after this OFF.
 * `at` is the site as the mod reads it: (volatile uint8_t *)plan.site on the
 * camera, a buffer in host tests.
 *
 * No libc, no heap, no pointer in a static table: it builds into the mod with the
 * mod's flags. Design notes: mods/wifisync/README.md, "Generic capture trampoline".
 */
#ifndef WIFISYNC_TRAMPOLINE_H
#define WIFISYNC_TRAMPOLINE_H

#include <stdint.h>

#define WS_TRAMP_HEAD     12u      /* bytes of ConPutWriteStill the jump replaces */
#define WS_TRAMP_RESUME   0x0Cu    /* where the replayed code goes on ("mov r8, r5") */
#define WS_TRAMP_LITERAL  0x10Cu   /* the word "ldr r1, [pc, #0x100]" reads */

/* Reason codes. */
#define WS_TRAMP_OK             0u   /* done: words written or already in place; jump or original bytes written */
#define WS_TRAMP_KEPT           1u   /* nothing to write: the site already holds what was asked */
#define WS_TRAMP_E_ARG          2u   /* null pointer */
#define WS_TRAMP_E_ALIGN        3u   /* site 0, not 4-aligned, or site + 0x110 wraps */
#define WS_TRAMP_E_ORIG         4u   /* the bytes given are not the 12 the trampoline replays */
#define WS_TRAMP_E_WORDS        5u   /* the words hold neither 0 nor this site's values (this load of the mod) */
#define WS_TRAMP_E_UNPREPARED   6u   /* not a plan ws_tramp_prepare() made, or (install) its words are not in place */
#define WS_TRAMP_E_SITE         7u   /* the site holds neither the original bytes nor our jump */
#define WS_TRAMP_E_WRITE        8u   /* the writer failed (mprotect) */
#define WS_TRAMP_E_READBACK     9u   /* after the write the 12 bytes are not what was written */
#define WS_TRAMP_E_STATE       10u   /* adapter: the resolver did not report original or ours */

/* What the 12 bytes at a site hold. */
#define WS_TRAMP_SITE_ORIGINAL 1u
#define WS_TRAMP_SITE_OURS     2u
#define WS_TRAMP_SITE_OTHER    3u

typedef struct {
    uint32_t site;                  /* ConPutWriteStill in the running libmpr.so, Thumb bit clear */
    uint32_t entry;                 /* the trampoline, Thumb bit set: what the jump names */
    uint32_t literal;               /* site + 0x10C (ws_tramp_words[0]) */
    uint32_t resume;                /* site + 0x0C | 1 (ws_tramp_words[1]) */
    uint8_t  orig[WS_TRAMP_HEAD];   /* what OFF writes back */
    uint8_t  jump[WS_TRAMP_HEAD];   /* what ON writes */
} ws_tramp_plan;

_Static_assert(sizeof(ws_tramp_plan) == 40u, "test_wifisync_trampoline.py reads this layout");

/* The 12 bytes the trampoline replays, in the form the mod checks them
 * (ws_con_put_orig in wifisync_mod.c holds the same). */
extern const uint8_t ws_tramp_head[WS_TRAMP_HEAD] __attribute__((visibility("hidden")));

/* The two words the trampoline reads, in the mod's code area (Mod Loader v2 maps
 * it RWX; 0 in the package, so the packer never relocates them). */
extern volatile uint32_t ws_tramp_words[2] __attribute__((visibility("hidden")));

/* The trampoline's address, Thumb bit set. */
uint32_t ws_tramp_entry_addr(void);

/* The 12-byte jump to the trampoline: ldr.w pc, [pc, #4]; nop; nop; entry. The
 * resolver accepts it as "ours" at the site. */
void ws_tramp_jump(uint8_t out[WS_TRAMP_HEAD]);

/* From the resolved site (camera address, 4-aligned) and the 12 original bytes the
 * resolver verified there: check, write the two words (literal first, a barrier,
 * then resume, a barrier) unless they already hold these values, fill `out`.
 * Refuses before writing anything: E_ARG, E_ALIGN, E_ORIG, E_WORDS. */
uint32_t ws_tramp_prepare(uint32_t site, const uint8_t orig[WS_TRAMP_HEAD], ws_tramp_plan *out);

/* What the 12 bytes at `at` hold, against the plan. */
uint32_t ws_tramp_site_state(const ws_tramp_plan *p, const volatile uint8_t *at);

/* The writer: site_change() in wifisync_mod.c (the three-step write); 0 done, < 0 failed. */
typedef int (*ws_tramp_writer)(uint32_t site, const uint8_t *to);

/* ON: our jump over the original bytes. OK written and read back; KEPT already ours;
 * E_UNPREPARED, E_SITE refuse before writing; E_WRITE, E_READBACK after. */
uint32_t ws_tramp_install(const ws_tramp_plan *p, volatile uint8_t *at, ws_tramp_writer write);

/* OFF: the original bytes over our own jump. OK written and read back; KEPT already
 * original; E_UNPREPARED, E_SITE (something else is there: left alone) refuse before
 * writing; E_WRITE, E_READBACK after. The words are left as they are. */
uint32_t ws_tramp_restore(const ws_tramp_plan *p, volatile uint8_t *at, ws_tramp_writer write);

/* ------------------------------------------------------------ adapter to the resolver
 * The stage-0 resolver (wifisync_resolver.h) gives the site as an ELF virtual address
 * and the image's bias. Only the macros below name it: a rename there costs one line
 * here. Compiled when wifisync_resolver.h is included before this header. */
#ifdef WIFISYNC_RESOLVER_H
#define WS_TRAMP_RS_IMAGE       rs_image
#define WS_TRAMP_RS_CONPUT      rs_conput
#define WS_TRAMP_RS_ADDR(img, c) ((img)->bias + (c)->site)
#define WS_TRAMP_RS_STATE(c)    ((c)->site_state)
#define WS_TRAMP_RS_ORIGINAL    RS_SITE_ORIGINAL
#define WS_TRAMP_RS_OURS        RS_SITE_OURS
_Static_assert(RS_CONPUT_HEAD == WS_TRAMP_HEAD, "resolver and trampoline replace the same bytes");
_Static_assert(RS_CONPUT_RESUME == WS_TRAMP_RESUME, "resolver and trampoline resume at the same place");
_Static_assert(RS_CONPUT_LITERAL == WS_TRAMP_LITERAL, "resolver and trampoline read the same literal");

/* ws_tramp_prepare() on what rs_conput_resolve() returned (called with ws_tramp_head
 * as its original bytes): E_STATE unless the site was found original or ours. */
static inline uint32_t ws_tramp_prepare_resolved(const WS_TRAMP_RS_IMAGE *img, const WS_TRAMP_RS_CONPUT *c,
                                                 ws_tramp_plan *out) {
    if (!img || !c || !out) return WS_TRAMP_E_ARG;
    if (WS_TRAMP_RS_STATE(c) != WS_TRAMP_RS_ORIGINAL && WS_TRAMP_RS_STATE(c) != WS_TRAMP_RS_OURS)
        return WS_TRAMP_E_STATE;
    return ws_tramp_prepare(WS_TRAMP_RS_ADDR(img, c), ws_tramp_head, out);
}
#endif

#endif
