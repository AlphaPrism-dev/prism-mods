/* WiFiSync generic capture trampoline (wifisync_trampoline.h): the trampoline
 * itself (Thumb-2, ARM builds) and the C side that prepares, installs and
 * restores it. */
#include "wifisync_trampoline.h"

#ifndef WS_TRAMP_DMB
#if defined(__arm__)
#define WS_TRAMP_DMB() __asm__ volatile("dmb" ::: "memory")
#else
#define WS_TRAMP_DMB() __asm__ volatile("" ::: "memory")
#endif
#endif

/* push.w {r4-r8, lr}; mov r5, r1; add r7, sp, #0; mov r4, r0; ldr r1, [pc, #0x100] */
__attribute__((used, visibility("hidden")))
const uint8_t ws_tramp_head[WS_TRAMP_HEAD] = {
    0x2d, 0xe9, 0xf0, 0x41, 0x0d, 0x46, 0x00, 0xaf, 0x04, 0x46, 0x40, 0x49 };

/* ldr.w pc, [pc, #4]; nop; nop: the 12-byte jump's first 8 bytes (Mod Loader v2's
 * template; ws_jump_head in wifisync_mod.c). At a 4-aligned site it loads the word
 * at site + 8. */
static const uint8_t ws_tramp_jump_head[8] = { 0xdf, 0xf8, 0x04, 0xf0, 0x00, 0xbf, 0x00, 0xbf };

#if defined(__arm__) && defined(__thumb2__)
/* Entered by the jump at ConPutWriteStill with every register as the caller left it.
 *
 * 1. Save r0-r3, r12, lr, then the APSR (N Z C V Q and GE) with a pad word: 32
 *    bytes, so sp keeps the 8-byte alignment the caller gave it for the call to
 *    ws_hook_note(). r4-r11 and sp are callee-saved: ws_hook_note() keeps them.
 * 2. Both words set: call ws_hook_note(); else skip it and, after step 3, return
 *    to the caller (the code was reloaded under our jump and not prepared yet).
 *    The trampoline reads each word once here and again below: a word never
 *    changes from one non-zero value to another (ws_tramp_prepare refuses), so the
 *    second read sees the same value (read-read coherence). Only Mod Loader v2's
 *    reload of the code sets them back to 0 (load_code, at an ON after an OFF that
 *    could not restore the site): a thread between this check and the replay at
 *    that moment is not covered, the same window today's relocated words have.
 * 3. Restore the flags and the six registers: from here every register is as at
 *    the entry.
 * 4. Replay the 12 bytes. Four of the five instructions are the original ones; the
 *    fifth, ldr r1, [pc, #0x100], becomes a load through the word's address.
 * 5. Resume at site + 0x0C, Thumb (ldr to pc interworks).
 * The words follow the code, read with PC-relative loads: no relocation. */
__asm__(
    ".pushsection .text.ws_tramp, \"ax\", %progbits\n"
    ".syntax unified\n"
    ".thumb\n"
    ".balign 4\n"
    ".global ws_tramp_entry\n"
    ".hidden ws_tramp_entry\n"
    ".type ws_tramp_entry, %function\n"
    ".thumb_func\n"
    "ws_tramp_entry:\n"
    "    push    {r0, r1, r2, r3, r12, lr}\n"
    "    mrs     r0, APSR\n"
    "    push    {r0, r1}\n"
    "    ldr     r0, .Lws_tramp_literal\n"
    "    cbz     r0, .Lws_tramp_not_ready\n"
    "    ldr     r0, .Lws_tramp_resume\n"
    "    cbz     r0, .Lws_tramp_not_ready\n"
    "    bl      ws_hook_note\n"
    "    pop     {r0, r1}\n"
    "    msr     APSR_nzcvqg, r0\n"
    "    pop     {r0, r1, r2, r3, r12, lr}\n"
    "    push.w  {r4, r5, r6, r7, r8, lr}\n"
    "    mov     r5, r1\n"
    "    add     r7, sp, #0\n"
    "    mov     r4, r0\n"
    "    ldr     r1, .Lws_tramp_literal\n"
    "    ldr     r1, [r1]\n"
    "    ldr.w   pc, .Lws_tramp_resume\n"
    ".Lws_tramp_not_ready:\n"
    "    pop     {r0, r1}\n"
    "    msr     APSR_nzcvqg, r0\n"
    "    pop     {r0, r1, r2, r3, r12, lr}\n"
    "    bx      lr\n"
    ".size ws_tramp_entry, . - ws_tramp_entry\n"
    ".balign 4\n"
    ".global ws_tramp_words\n"
    ".hidden ws_tramp_words\n"
    ".type ws_tramp_words, %object\n"
    "ws_tramp_words:\n"
    ".Lws_tramp_literal: .word 0\n"
    ".Lws_tramp_resume:  .word 0\n"
    ".size ws_tramp_words, 8\n"
    ".popsection\n");

extern void ws_tramp_entry(void) __attribute__((visibility("hidden")));

uint32_t ws_tramp_entry_addr(void) { return (uint32_t)&ws_tramp_entry | 1u; }
#elif defined(__arm__)
#error "the generic trampoline is Thumb-2 code: build with -mthumb for a Cortex-A"
#else
/* Host builds: no trampoline, the words as plain memory, and an entry address
 * that only has to be a number (WS_TRAMP_HOST_ENTRY, Thumb bit set). */
#ifndef WS_TRAMP_HOST_ENTRY
#define WS_TRAMP_HOST_ENTRY 0x4000F001u
#endif
volatile uint32_t ws_tramp_words[2];

uint32_t ws_tramp_entry_addr(void) { return (uint32_t)WS_TRAMP_HOST_ENTRY | 1u; }
#endif

void ws_tramp_jump(uint8_t out[WS_TRAMP_HEAD]) {
    uint32_t entry = ws_tramp_entry_addr(), i;
    for (i = 0; i < 8u; i++) out[i] = ws_tramp_jump_head[i];
    for (i = 0; i < 4u; i++) out[8u + i] = (uint8_t)(entry >> (i * 8u));
}

uint32_t ws_tramp_prepare(uint32_t site, const uint8_t orig[WS_TRAMP_HEAD], ws_tramp_plan *out) {
    uint32_t lit, res, w0, w1, i;
    if (!orig || !out) return WS_TRAMP_E_ARG;
    if (!site || (site & 3u) || site > 0xFFFFFFFFu - (WS_TRAMP_LITERAL + 4u)) return WS_TRAMP_E_ALIGN;
    for (i = 0; i < WS_TRAMP_HEAD; i++)
        if (orig[i] != ws_tramp_head[i]) return WS_TRAMP_E_ORIG;
    lit = site + WS_TRAMP_LITERAL;
    res = (site + WS_TRAMP_RESUME) | 1u;
    w0 = ws_tramp_words[0];
    w1 = ws_tramp_words[1];
    if (!(w0 == 0u && w1 == 0u) && !(w0 == lit && w1 == res)) return WS_TRAMP_E_WORDS;
    if (w0 == 0u) {
        ws_tramp_words[0] = lit;
        WS_TRAMP_DMB();
        ws_tramp_words[1] = res;
        WS_TRAMP_DMB();
    }
    out->site = site;
    out->entry = ws_tramp_entry_addr();
    out->literal = lit;
    out->resume = res;
    for (i = 0; i < WS_TRAMP_HEAD; i++) out->orig[i] = ws_tramp_head[i];
    ws_tramp_jump(out->jump);
    return WS_TRAMP_OK;
}

uint32_t ws_tramp_site_state(const ws_tramp_plan *p, const volatile uint8_t *at) {
    uint32_t i;
    int orig = 1, ours = 1;
    if (!p || !at) return WS_TRAMP_SITE_OTHER;
    for (i = 0; i < WS_TRAMP_HEAD; i++) {
        uint8_t b = at[i];
        if (b != p->orig[i]) orig = 0;
        if (b != p->jump[i]) ours = 0;
    }
    if (orig) return WS_TRAMP_SITE_ORIGINAL;
    if (ours) return WS_TRAMP_SITE_OURS;
    return WS_TRAMP_SITE_OTHER;
}

/* The plan's 12-byte sequences are the ones ws_tramp_prepare() makes: nothing
 * else is ever written at the site. */
static int plan_bytes_ok(const ws_tramp_plan *p) {
    uint8_t jump[WS_TRAMP_HEAD];
    uint32_t i;
    ws_tramp_jump(jump);
    for (i = 0; i < WS_TRAMP_HEAD; i++)
        if (p->orig[i] != ws_tramp_head[i] || p->jump[i] != jump[i]) return 0;
    return 1;
}

/* And its words are in place, so the jump never names a trampoline without them. */
static int plan_ready(const ws_tramp_plan *p) {
    return p->literal == p->site + WS_TRAMP_LITERAL && p->resume == ((p->site + WS_TRAMP_RESUME) | 1u) &&
           ws_tramp_words[0] == p->literal && ws_tramp_words[1] == p->resume && plan_bytes_ok(p);
}

uint32_t ws_tramp_install(const ws_tramp_plan *p, volatile uint8_t *at, ws_tramp_writer write) {
    uint32_t st;
    if (!p || !at || !write) return WS_TRAMP_E_ARG;
    if (!plan_ready(p)) return WS_TRAMP_E_UNPREPARED;
    st = ws_tramp_site_state(p, at);
    if (st == WS_TRAMP_SITE_OURS) return WS_TRAMP_KEPT;
    if (st != WS_TRAMP_SITE_ORIGINAL) return WS_TRAMP_E_SITE;
    WS_TRAMP_DMB();
    if (write(p->site, p->jump) != 0) return WS_TRAMP_E_WRITE;
    return ws_tramp_site_state(p, at) == WS_TRAMP_SITE_OURS ? WS_TRAMP_OK : WS_TRAMP_E_READBACK;
}

uint32_t ws_tramp_restore(const ws_tramp_plan *p, volatile uint8_t *at, ws_tramp_writer write) {
    uint32_t st;
    if (!p || !at || !write) return WS_TRAMP_E_ARG;
    if (!plan_bytes_ok(p)) return WS_TRAMP_E_UNPREPARED;
    st = ws_tramp_site_state(p, at);
    if (st == WS_TRAMP_SITE_ORIGINAL) return WS_TRAMP_KEPT;
    if (st != WS_TRAMP_SITE_OURS) return WS_TRAMP_E_SITE;
    if (write(p->site, p->orig) != 0) return WS_TRAMP_E_WRITE;
    return ws_tramp_site_state(p, at) == WS_TRAMP_SITE_ORIGINAL ? WS_TRAMP_OK : WS_TRAMP_E_READBACK;
}
