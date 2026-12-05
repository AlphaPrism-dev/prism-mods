/* Host checks of the generic capture trampoline's C side (wifisync_trampoline.c):
 * the jump bytes, which of the 12 replayed bytes read the PC, prepare's refusals
 * and the order of its two word writes, the site states, install and restore with
 * a writer that does the three-step write into a buffer, and (built with
 * -DWS_TRAMP_TEST_RESOLVER -I<dir of wifisync_resolver.h>) the resolver adapter.
 * The trampoline itself is Thumb-2: test_wifisync_trampoline.py runs it in Unicorn.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -Imods/wifisync \
 *      -o test_trampoline_host mods/wifisync/test_trampoline_host.c && ./test_trampoline_host
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef WS_TRAMP_TEST_RESOLVER
#include "wifisync_resolver.h"
#endif

/* Every barrier of the C side: when, and what the two words held then. */
static uint32_t g_dmb, g_dmb_w0[8], g_dmb_w1[8];
static void note_dmb(void);
#define WS_TRAMP_DMB() note_dmb()
#include "wifisync_trampoline.c"

static void note_dmb(void) {
    if (g_dmb < 8u) {
        g_dmb_w0[g_dmb] = ws_tramp_words[0];
        g_dmb_w1[g_dmb] = ws_tramp_words[1];
    }
    g_dmb++;
}

static unsigned g_checks, g_fails;

static void check(const char *name, int ok) {
    g_checks++;
    if (!ok) g_fails++;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
}

static void words_clear(void) { ws_tramp_words[0] = ws_tramp_words[1] = 0; }

/* ------------------------------------------------------------ the 12 bytes, decoded
 * Only the encodings the 12 bytes use are known here; anything else is "unknown" and
 * fails the check, so that a change of those bytes cannot pass unexamined. */
enum { INS_UNKNOWN, INS_PUSH_W, INS_MOV_REG, INS_ADD_SP_IMM, INS_LDR_LIT };
typedef struct {
    uint32_t off, len, kind, reads_pc, reads_sp, rt, imm;
} insn;

static uint32_t decode(const uint8_t *b, uint32_t n, insn *out, uint32_t max) {
    uint32_t off = 0, k = 0;
    while (off + 2u <= n && k < max) {
        uint32_t h = (uint32_t)b[off] | (uint32_t)b[off + 1] << 8;
        insn *i = &out[k++];
        memset(i, 0, sizeof(*i));
        i->off = off;
        if ((h >> 11) == 0x1Du || (h >> 11) == 0x1Eu || (h >> 11) == 0x1Fu) {   /* 32-bit Thumb-2 */
            uint32_t h2;
            if (off + 4u > n) { i->len = 2; i->kind = INS_UNKNOWN; break; }
            h2 = (uint32_t)b[off + 2] | (uint32_t)b[off + 3] << 8;
            i->len = 4;
            /* STMDB SP!, <list> (PUSH.W, T2): 1110 1001 0010 1101 | P M 0 list; P must be 0 */
            if (h == 0xE92Du && !(h2 & 0xA000u)) {
                i->kind = INS_PUSH_W;
                i->reads_sp = 1;
                i->imm = h2;           /* register list */
            }
        } else {
            i->len = 2;
            if ((h & 0xFF00u) == 0x4600u) {                 /* MOV Rd, Rm (T1) */
                uint32_t rm = (h >> 3) & 0xFu;
                i->kind = INS_MOV_REG;
                i->rt = ((h >> 4) & 0x8u) | (h & 7u);
                i->reads_pc = rm == 15u;
                i->reads_sp = rm == 13u;
                i->imm = rm;
            } else if ((h & 0xF800u) == 0xA800u) {          /* ADD Rd, SP, #imm8*4 (T1) */
                i->kind = INS_ADD_SP_IMM;
                i->rt = (h >> 8) & 7u;
                i->imm = (h & 0xFFu) * 4u;
                i->reads_sp = 1;
            } else if ((h & 0xF800u) == 0x4800u) {          /* LDR Rt, [PC, #imm8*4] (T1) */
                i->kind = INS_LDR_LIT;
                i->rt = (h >> 8) & 7u;
                i->imm = (h & 0xFFu) * 4u;
                i->reads_pc = 1;
            }
        }
        off += i->len;
    }
    return k;
}

static void test_head_decoded(void) {
    insn ins[8];
    uint32_t n = decode(ws_tramp_head, WS_TRAMP_HEAD, ins, 8), i, unknown = 0, pc_readers = 0, end = 0;
    for (i = 0; i < n; i++) {
        unknown += ins[i].kind == INS_UNKNOWN;
        pc_readers += ins[i].reads_pc;
        end = ins[i].off + ins[i].len;
    }
    check("head:five_instructions_all_known", n == 5u && unknown == 0u && end == WS_TRAMP_HEAD);
    check("head:push_w_r4_r8_lr", ins[0].kind == INS_PUSH_W && ins[0].imm == 0x41F0u && !ins[0].reads_pc);
    check("head:mov_r5_r1", ins[1].kind == INS_MOV_REG && ins[1].rt == 5u && ins[1].imm == 1u && !ins[1].reads_pc);
    check("head:add_r7_sp_0", ins[2].kind == INS_ADD_SP_IMM && ins[2].rt == 7u && ins[2].imm == 0u);
    check("head:mov_r4_r0", ins[3].kind == INS_MOV_REG && ins[3].rt == 4u && ins[3].imm == 0u && !ins[3].reads_pc);
    check("head:one_pc_reader_the_ldr_at_0x0a", pc_readers == 1u && ins[4].kind == INS_LDR_LIT &&
          ins[4].off == 0x0Au && ins[4].rt == 1u && ins[4].imm == 0x100u);
    /* LDR (literal): address = Align(PC, 4) + imm, PC = instruction + 4. */
    {
        uint32_t site = 0x0786A000u, a4 = ((site + ins[4].off + 4u) & ~3u) + ins[4].imm;
        uint32_t a2 = (((site + 2u) + ins[4].off + 4u) & ~3u) + ins[4].imm;
        check("head:ldr_reads_site_plus_0x10c_when_4_aligned", a4 == site + WS_TRAMP_LITERAL);
        check("head:ldr_would_read_another_word_when_2_aligned", a2 != site + 2u + WS_TRAMP_LITERAL);
    }
    check("head:resume_after_the_ldr", ins[4].off + ins[4].len == WS_TRAMP_RESUME);
}

static void test_jump(void) {
    uint8_t j[WS_TRAMP_HEAD];
    uint32_t e = ws_tramp_entry_addr();
    ws_tramp_jump(j);
    check("jump:ldr_w_pc_pc_4_nop_nop", memcmp(j, "\xdf\xf8\x04\xf0\x00\xbf\x00\xbf", 8) == 0);
    check("jump:entry_little_endian_thumb", (e & 1u) && j[8] == (uint8_t)e && j[9] == (uint8_t)(e >> 8) &&
          j[10] == (uint8_t)(e >> 16) && j[11] == (uint8_t)(e >> 24));
    {   /* ldr.w pc, [pc, #4] at a 4-aligned site loads the word at site + 8 */
        uint32_t h1 = (uint32_t)j[0] | (uint32_t)j[1] << 8, h2 = (uint32_t)j[2] | (uint32_t)j[3] << 8;
        uint32_t site = 0x0786A000u;
        check("jump:loads_site_plus_8", h1 == 0xF8DFu && (h2 >> 12) == 0xFu && ((site + 4u) & ~3u) + (h2 & 0xFFFu) == site + 8u);
    }
}

static void test_prepare(void) {
    ws_tramp_plan p, q;
    uint8_t bad[WS_TRAMP_HEAD];
    uint32_t i, rc, site = 0x0786A00Cu, all = 1;

    words_clear();
    check("prepare:null_orig", ws_tramp_prepare(site, 0, &p) == WS_TRAMP_E_ARG);
    check("prepare:null_plan", ws_tramp_prepare(site, ws_tramp_head, 0) == WS_TRAMP_E_ARG);
    check("prepare:site_0", ws_tramp_prepare(0, ws_tramp_head, &p) == WS_TRAMP_E_ALIGN);
    check("prepare:site_2_aligned", ws_tramp_prepare(site + 2u, ws_tramp_head, &p) == WS_TRAMP_E_ALIGN);
    check("prepare:site_odd", ws_tramp_prepare(site | 1u, ws_tramp_head, &p) == WS_TRAMP_E_ALIGN);
    check("prepare:site_wraps", ws_tramp_prepare(0xFFFFFF00u, ws_tramp_head, &p) == WS_TRAMP_E_ALIGN);
    check("prepare:site_whose_literal_word_ends_past_4_gib", ws_tramp_prepare(0xFFFFFEF0u, ws_tramp_head, &p) == WS_TRAMP_E_ALIGN);
    check("prepare:highest_site", ws_tramp_prepare(0xFFFFFEECu, ws_tramp_head, &p) == WS_TRAMP_OK &&
          ws_tramp_words[0] == 0xFFFFFFF8u);
    words_clear();
    for (i = 0; i < WS_TRAMP_HEAD * 8u; i++) {
        memcpy(bad, ws_tramp_head, sizeof(bad));
        bad[i / 8u] ^= (uint8_t)(1u << (i % 8u));
        if (ws_tramp_prepare(site, bad, &p) != WS_TRAMP_E_ORIG) all = 0;
    }
    check("prepare:refuses_each_changed_bit_of_the_12_bytes", all);
    check("prepare:refusals_leave_the_words_alone", ws_tramp_words[0] == 0u && ws_tramp_words[1] == 0u);

    g_dmb = 0;
    memset(&p, 0xA5, sizeof(p));
    rc = ws_tramp_prepare(site, ws_tramp_head, &p);
    check("prepare:ok", rc == WS_TRAMP_OK);
    check("prepare:plan_site_entry", p.site == site && p.entry == ws_tramp_entry_addr());
    check("prepare:plan_words", p.literal == site + 0x10Cu && p.resume == (site + 0x0Cu) + 1u);
    check("prepare:words_written", ws_tramp_words[0] == site + 0x10Cu && ws_tramp_words[1] == ((site + 0x0Cu) | 1u));
    check("prepare:literal_then_barrier_then_resume_then_barrier",
          g_dmb == 2u && g_dmb_w0[0] == p.literal && g_dmb_w1[0] == 0u &&
          g_dmb_w0[1] == p.literal && g_dmb_w1[1] == p.resume);
    {
        uint8_t j[WS_TRAMP_HEAD];
        ws_tramp_jump(j);
        check("prepare:plan_bytes", memcmp(p.orig, ws_tramp_head, 12) == 0 && memcmp(p.jump, j, 12) == 0);
    }

    g_dmb = 0;
    rc = ws_tramp_prepare(site, ws_tramp_head, &q);
    check("prepare:again_same_site_no_write", rc == WS_TRAMP_OK && g_dmb == 0u && memcmp(&p, &q, sizeof(p)) == 0);
    check("prepare:other_site_refused", ws_tramp_prepare(site + 4u, ws_tramp_head, &q) == WS_TRAMP_E_WORDS &&
          ws_tramp_words[0] == p.literal && ws_tramp_words[1] == p.resume);

    ws_tramp_words[1] = 0;                 /* half a pair: never left so by prepare */
    check("prepare:refuses_literal_without_resume", ws_tramp_prepare(site, ws_tramp_head, &q) == WS_TRAMP_E_WORDS);
    ws_tramp_words[0] = 0;
    ws_tramp_words[1] = p.resume;
    check("prepare:refuses_resume_without_literal", ws_tramp_prepare(site, ws_tramp_head, &q) == WS_TRAMP_E_WORDS);
    ws_tramp_words[0] = p.literal + 4u;
    ws_tramp_words[1] = 0;
    check("prepare:refuses_another_literal", ws_tramp_prepare(site, ws_tramp_head, &q) == WS_TRAMP_E_WORDS);
    words_clear();
}

/* ------------------------------------------------------------ install and restore */
static uint8_t g_site[16];
static uint32_t g_writes, g_write_site, g_steps, g_words_before, g_dmb_before, g_fail_write, g_garble;
static uint8_t g_seen[3][WS_TRAMP_HEAD];

static uint32_t le32(const uint8_t *b) {
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void store32(uint32_t k, uint32_t w) { memcpy(&g_site[4u * k], &w, 4); }

/* site_change() of wifisync_mod.c without its syscalls: stub word, then +4 and +8,
 * then the first word; the 12 bytes after each step are kept. */
static int fake_site_change(uint32_t site, const uint8_t *to) {
    g_writes++;
    g_write_site = site;
    g_words_before = ws_tramp_words[0] != 0u && ws_tramp_words[1] != 0u;
    g_dmb_before = g_dmb;
    if (g_fail_write) return -1;
    store32(0, 0xBF004770u);
    memcpy(g_seen[0], g_site, WS_TRAMP_HEAD);
    store32(1, le32(to + 4));
    store32(2, le32(to + 8));
    memcpy(g_seen[1], g_site, WS_TRAMP_HEAD);
    store32(0, le32(to));
    memcpy(g_seen[2], g_site, WS_TRAMP_HEAD);
    if (g_garble) g_site[3] ^= 0x10u;
    g_steps = 3;
    return 0;
}

static void reset_writer(void) { g_writes = g_steps = g_words_before = g_fail_write = g_garble = 0; }

static void test_install_restore(void) {
    ws_tramp_plan p, bad;
    uint32_t site = 0x0786A00Cu, rc, i, other_all = 1;

    words_clear();
    memcpy(g_site, ws_tramp_head, WS_TRAMP_HEAD);
    check("install:prepare", ws_tramp_prepare(site, ws_tramp_head, &p) == WS_TRAMP_OK);
    check("state:original", ws_tramp_site_state(&p, g_site) == WS_TRAMP_SITE_ORIGINAL);
    check("state:null", ws_tramp_site_state(0, g_site) == WS_TRAMP_SITE_OTHER &&
          ws_tramp_site_state(&p, 0) == WS_TRAMP_SITE_OTHER);

    reset_writer();
    check("install:null_args", ws_tramp_install(0, g_site, fake_site_change) == WS_TRAMP_E_ARG &&
          ws_tramp_install(&p, 0, fake_site_change) == WS_TRAMP_E_ARG &&
          ws_tramp_install(&p, g_site, 0) == WS_TRAMP_E_ARG && g_writes == 0u);

    words_clear();                        /* code reloaded, words not prepared */
    check("install:refused_without_its_words", ws_tramp_install(&p, g_site, fake_site_change) == WS_TRAMP_E_UNPREPARED
          && g_writes == 0u);
    check("install:prepare_again", ws_tramp_prepare(site, ws_tramp_head, &p) == WS_TRAMP_OK);
    bad = p;
    bad.jump[9] ^= 1u;
    check("install:refused_with_a_changed_jump", ws_tramp_install(&bad, g_site, fake_site_change) == WS_TRAMP_E_UNPREPARED);
    bad = p;
    bad.orig[0] ^= 1u;
    check("install:refused_with_changed_original_bytes", ws_tramp_install(&bad, g_site, fake_site_change) == WS_TRAMP_E_UNPREPARED);
    bad = p;
    bad.resume += 2u;
    check("install:refused_with_another_resume", ws_tramp_install(&bad, g_site, fake_site_change) == WS_TRAMP_E_UNPREPARED
          && g_writes == 0u);

    for (i = 0; i < WS_TRAMP_HEAD; i++) {
        memcpy(g_site, ws_tramp_head, WS_TRAMP_HEAD);
        g_site[i] ^= 0x01u;
        if (ws_tramp_site_state(&p, g_site) != WS_TRAMP_SITE_OTHER ||
            ws_tramp_install(&p, g_site, fake_site_change) != WS_TRAMP_E_SITE) other_all = 0;
    }
    check("install:refuses_a_site_with_any_byte_changed", other_all && g_writes == 0u);

    memcpy(g_site, ws_tramp_head, WS_TRAMP_HEAD);
    reset_writer();
    g_dmb = 0;
    rc = ws_tramp_install(&p, g_site, fake_site_change);
    check("install:ok", rc == WS_TRAMP_OK && g_writes == 1u && g_write_site == site);
    check("install:words_in_place_and_a_barrier_before_the_first_store", g_words_before && g_dmb_before >= 1u);
    check("install:site_reads_back_ours", ws_tramp_site_state(&p, g_site) == WS_TRAMP_SITE_OURS &&
          memcmp(g_site, p.jump, WS_TRAMP_HEAD) == 0);
    check("install:steps_stub_then_tail_then_head",
          le32(g_seen[0]) == 0xBF004770u && memcmp(g_seen[0] + 4, ws_tramp_head + 4, 8) == 0 &&
          le32(g_seen[1]) == 0xBF004770u && memcmp(g_seen[1] + 4, p.jump + 4, 8) == 0 &&
          memcmp(g_seen[2], p.jump, WS_TRAMP_HEAD) == 0);

    reset_writer();
    check("install:already_ours_kept", ws_tramp_install(&p, g_site, fake_site_change) == WS_TRAMP_KEPT && g_writes == 0u);
    {
        uint8_t j2[WS_TRAMP_HEAD];
        memcpy(j2, p.jump, WS_TRAMP_HEAD);
        j2[8] ^= 0x40u;                   /* a jump to another trampoline */
        check("state:another_jump_is_other", ws_tramp_site_state(&p, j2) == WS_TRAMP_SITE_OTHER);
    }

    reset_writer();
    rc = ws_tramp_restore(&p, g_site, fake_site_change);
    check("restore:ok", rc == WS_TRAMP_OK && g_writes == 1u && memcmp(g_site, ws_tramp_head, WS_TRAMP_HEAD) == 0);
    check("restore:steps_stub_then_tail_then_head",
          le32(g_seen[0]) == 0xBF004770u && memcmp(g_seen[0] + 4, p.jump + 4, 8) == 0 &&
          le32(g_seen[1]) == 0xBF004770u && memcmp(g_seen[1] + 4, ws_tramp_head + 4, 8) == 0);
    check("restore:words_left_in_place", ws_tramp_words[0] == p.literal && ws_tramp_words[1] == p.resume);
    reset_writer();
    check("restore:already_original_kept", ws_tramp_restore(&p, g_site, fake_site_change) == WS_TRAMP_KEPT && g_writes == 0u);
    g_site[2] ^= 1u;
    check("restore:something_else_left_alone", ws_tramp_restore(&p, g_site, fake_site_change) == WS_TRAMP_E_SITE &&
          g_writes == 0u);
    memcpy(g_site, p.jump, WS_TRAMP_HEAD);
    bad = p;
    bad.orig[5] ^= 1u;
    check("restore:refused_with_changed_original_bytes", ws_tramp_restore(&bad, g_site, fake_site_change) ==
          WS_TRAMP_E_UNPREPARED && g_writes == 0u);
    words_clear();
    check("restore:works_without_the_words", ws_tramp_restore(&p, g_site, fake_site_change) == WS_TRAMP_OK &&
          memcmp(g_site, ws_tramp_head, WS_TRAMP_HEAD) == 0);

    check("install:prepare_third", ws_tramp_prepare(site, ws_tramp_head, &p) == WS_TRAMP_OK);
    memcpy(g_site, ws_tramp_head, WS_TRAMP_HEAD);
    reset_writer();
    g_fail_write = 1;
    check("install:writer_failure", ws_tramp_install(&p, g_site, fake_site_change) == WS_TRAMP_E_WRITE);
    reset_writer();
    g_garble = 1;
    check("install:readback_failure", ws_tramp_install(&p, g_site, fake_site_change) == WS_TRAMP_E_READBACK);
    memcpy(g_site, p.jump, WS_TRAMP_HEAD);
    reset_writer();
    g_fail_write = 1;
    check("restore:writer_failure", ws_tramp_restore(&p, g_site, fake_site_change) == WS_TRAMP_E_WRITE);
    reset_writer();
    g_garble = 1;
    check("restore:readback_failure", ws_tramp_restore(&p, g_site, fake_site_change) == WS_TRAMP_E_READBACK);
    words_clear();
}

#ifdef WS_TRAMP_TEST_RESOLVER
static void test_adapter(void) {
    rs_image img;
    rs_conput c;
    ws_tramp_plan p;
    memset(&img, 0, sizeof(img));
    memset(&c, 0, sizeof(c));
    img.bias = 0x07144000u;
    c.site = 0x008791A4u;
    words_clear();
    check("adapter:null", ws_tramp_prepare_resolved(0, &c, &p) == WS_TRAMP_E_ARG &&
          ws_tramp_prepare_resolved(&img, 0, &p) == WS_TRAMP_E_ARG);
    c.site_state = 0;
    check("adapter:refuses_an_unknown_site_state", ws_tramp_prepare_resolved(&img, &c, &p) == WS_TRAMP_E_STATE);
    c.site_state = RS_SITE_ORIGINAL;
    check("adapter:original_site_at_bias_plus_vaddr", ws_tramp_prepare_resolved(&img, &c, &p) == WS_TRAMP_OK &&
          p.site == 0x07144000u + 0x008791A4u && p.literal == p.site + RS_CONPUT_LITERAL &&
          p.resume == ((p.site + RS_CONPUT_RESUME) | 1u));
    c.site_state = RS_SITE_OURS;
    check("adapter:ours_same_plan", ws_tramp_prepare_resolved(&img, &c, &p) == WS_TRAMP_OK);
    words_clear();
}
#endif

int main(void) {
    test_head_decoded();
    test_jump();
    test_prepare();
    test_install_restore();
#ifdef WS_TRAMP_TEST_RESOLVER
    test_adapter();
    printf("adapter=compiled\n");
#else
    printf("adapter=skipped (build with -DWS_TRAMP_TEST_RESOLVER -I<dir of wifisync_resolver.h>)\n");
#endif
    printf("checks=%u failures=%u\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
