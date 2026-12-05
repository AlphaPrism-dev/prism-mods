/* ARM side of test_wifisync_trampoline.py: linked with wifisync_trampoline.c (mod
 * flags, mod_v2.ld, at address 0) and run in Unicorn at several addresses. It gives
 * the trampoline the callback it calls and the writer that install and restore use.
 * Writable data lives in .data, which mod_v2.ld puts in .text, as in the mod. */
#include "wifisync_trampoline.h"

#define TT_DATA __attribute__((used, visibility("hidden"), section(".data.tt")))

TT_DATA volatile uint32_t tt_notes = 0;            /* calls of ws_hook_note() */
TT_DATA volatile uint32_t tt_writes = 0;           /* calls of tt_site_change() */
TT_DATA volatile uint32_t tt_words_at_write = 0;   /* both words set when the last write began */

/* The trampoline's callback (wifisync_mod.c has the real one). It counts, then
 * leaves every register a callee may change changed: r0-r3, r12 and all of the
 * APSR (N Z C V Q, GE). A trampoline that did not save one would show it. */
__attribute__((used, visibility("hidden"), noinline)) void ws_hook_note(void) {
    tt_notes = tt_notes + 1u;
    __asm__ volatile(
        "movw r0, #0\n\t"
        "movt r0, #0xF80F\n\t"
        "msr  APSR_nzcvqg, r0\n\t"
        "movw r0, #0xBEEF\n\t"
        "movt r0, #0xDEAD\n\t"
        "mov  r1, r0\n\t"
        "mov  r2, r0\n\t"
        "mov  r3, r0\n\t"
        "mov  r12, r0\n\t"
        ::: "r0", "r1", "r2", "r3", "r12", "cc", "memory");
}

static uint32_t le32(const uint8_t *b) {
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* site_change() of wifisync_mod.c without its syscalls (the test makes the page
 * writable first, as its mprotect does): the return stub as the first word, then
 * the words at +4 and +8, then the first word, each followed by a barrier. */
__attribute__((used, visibility("hidden"), noinline)) int tt_site_change(uint32_t site, const uint8_t *to) {
    volatile uint32_t *w = (volatile uint32_t *)site;
    tt_writes = tt_writes + 1u;
    tt_words_at_write = ws_tramp_words[0] != 0u && ws_tramp_words[1] != 0u;
    w[0] = 0xBF004770u;
    __asm__ volatile("dmb" ::: "memory");
    w[1] = le32(to + 4);
    w[2] = le32(to + 8);
    __asm__ volatile("dmb" ::: "memory");
    w[0] = le32(to);
    __asm__ volatile("dmb" ::: "memory");
    return 0;
}
