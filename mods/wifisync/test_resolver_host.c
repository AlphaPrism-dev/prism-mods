/* Host tests of the WiFiSync resolver (wifisync_resolver.c). Build with sanitizers:
 *
 *   cc -std=c11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
 *      -Imods/wifisync -o test_resolver_host mods/wifisync/wifisync_resolver.c \
 *      mods/wifisync/test_resolver_host.c
 *
 *   test_resolver_host selftest [ITERATIONS]
 *       synthetic ARM ELF images built here (no firmware byte): a library (ET_DYN) and an
 *       executable (ET_EXEC) mapped like the dynamic linker maps them, at several bases,
 *       with .dynamic as in the file and relocated; every lookup, every refusal it can
 *       give on purpose-made corruptions, /proc/self/maps parsing, then random corruption
 *       (ITERATIONS, default 20000) of both images. Each region is its own heap buffer of
 *       the mapping's exact size, so a read outside the mappings is an AddressSanitizer
 *       error. Prints "checks=N failures=F" last.
 *
 *   test_resolver_host run --kind mpr|fsys|imelf|backup --path P --maps FILE
 *       --region ADDR:FILE [...] [--orig HEX24] [--jump HEX24] [--libc LO:HI]
 *       [--set VADDR:HEX ...] [--xor VADDR:BYTE ...] [--fuzz N --seed S]
 *       one query on a loaded image laid out by the caller (tools/research/
 *       wifisync_resolver_check.py): the regions come from the maps lines through
 *       rs_maps_line(), their bytes from the files. Prints one JSON object. --set and --xor
 *       change bytes first; --fuzz then corrupts N times (restoring each time) and only
 *       reports how many runs ended in each reason.
 */
#define _POSIX_C_SOURCE 200809L
#include "wifisync_resolver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ check plumbing */

static unsigned g_checks, g_fail;

static void chk(const char *name, int cond) {
    g_checks++;
    if (!cond) {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static void chk_rc(const char *name, uint32_t got, uint32_t want) {
    g_checks++;
    if (got != want) {
        g_fail++;
        printf("FAIL %s: %s (%u), want %s (%u)\n", name, rs_reason_name(got), got, rs_reason_name(want), want);
    }
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ------------------------------------------------------------ synthetic images
 * File layout (offsets; segment 1 is vaddr V1 + offset, segment 2 vaddr V2 + offset - 0x1000):
 *   0x000 ELF header, 0x034 program headers, 0x100 .dynsym, 0x300 .dynstr, 0x500 .gnu.hash,
 *   0x600 .hash, 0x700 .rel.plt, 0x780 .rel.dyn, 0x800 code, 0x9f0 literal, 0xa00 string,
 *   0x1000 .dynamic (segment 2), 0x1100 GOT.
 * Library: V1 = 0, V2 = 0x11000. Executable: V1 = 0x8000, V2 = 0x19000. */
#define FX_FILE  0x1200u
#define FX_SEG1  0x1000u
#define OFF_SYM  0x100u
#define OFF_STR  0x300u
#define OFF_GNU  0x500u
#define OFF_HASH 0x600u
#define OFF_RELP 0x700u
#define OFF_RELD 0x780u
#define OFF_CODE 0x800u
#define OFF_LIT  0x9f0u
#define OFF_STRG 0xa00u
#define OFF_DYN  0x1000u
#define OFF_GOT  0x1100u
#define NB_GNU   3u
#define NB_SYSV  3u

typedef struct {
    const char *name;
    uint32_t value, size, info, shndx;
} fx_sym;

typedef struct {
    int exec;                 /* 1: ET_EXEC im.elf-like, 0: ET_DYN library */
    int gnu, sysv;            /* hash tables present */
    uint8_t file[FX_FILE];
    uint32_t v1, v2;          /* vaddr of file offset 0 and of file offset 0x1000 */
    uint32_t nsyms, symoffset, strsz;
    uint32_t dyn_count;
} fx;

#define F_THUMB_FUNC(n, va, sz) { n, (va) | 1u, sz, 0x12u, 7u }

static int g_fx_dup;                  /* fx_build: a second definition of "alpha" */

static uint32_t fx_va1(const fx *f, uint32_t off) { return f->v1 + off; }
static uint32_t fx_va2(const fx *f, uint32_t off) { return f->v2 + off - FX_SEG1; }

/* Build the file. The undefined imports come first (not hashed), then the definitions
 * sorted by GNU bucket, as a linker does. */
static void fx_build(fx *f, int exec, int gnu, int sysv) {
    uint8_t *b = f->file;
    uint32_t i, k, str = 1, nd = 0, plt0;
    fx_sym defs[16];
    fx_sym syms[24];
    uint32_t nsyms;
    uint32_t bloom[2] = { 0, 0 };
    memset(f, 0, sizeof(*f));
    f->exec = exec;
    f->gnu = gnu;
    f->sysv = sysv;
    f->v1 = exec ? 0x8000u : 0u;
    f->v2 = exec ? 0x19000u : 0x11000u;
    plt0 = fx_va1(f, OFF_CODE + 0x180u);
    {
        fx_sym d[] = {
            F_THUMB_FUNC("alpha", fx_va1(f, OFF_CODE + 0x00u), 16u),
            F_THUMB_FUNC("beta", fx_va1(f, OFF_CODE + 0x10u), 8u),
            { "gamma", fx_va1(f, OFF_CODE + 0x100u), 4u, 0x11u, 7u },            /* an object */
            { "delta", fx_va1(f, OFF_CODE + 0x20u) | 1u, 4u, 0x22u, 7u },        /* weak */
            { "epsilon", fx_va1(f, OFF_CODE + 0x30u), 4u, 0x12u, 7u },           /* no Thumb bit */
            F_THUMB_FUNC("zeta", fx_va1(f, OFF_CODE + 0x32u), 4u),               /* 2-aligned only */
            F_THUMB_FUNC("eta", fx_va2(f, OFF_GOT + 0x40u), 4u),                 /* in the data segment */
            F_THUMB_FUNC("theta", fx_va1(f, OFF_CODE + 0x40u), 0x2000u),         /* runs past the mapping */
            F_THUMB_FUNC("Backup_read_4Byte", fx_va1(f, OFF_CODE + 0x50u), 48u),
            F_THUMB_FUNC("iota", fx_va1(f, OFF_CODE + 0x90u), 4u),
            F_THUMB_FUNC("kappa", fx_va1(f, OFF_CODE + 0x94u), 4u),
            F_THUMB_FUNC("lambda", fx_va1(f, OFF_CODE + 0x98u), 4u),
        };
        nd = (uint32_t)(sizeof(d) / sizeof(d[0]));
        memcpy(defs, d, sizeof(d));
        if (g_fx_dup) defs[nd++] = (fx_sym)F_THUMB_FUNC("alpha", fx_va1(f, OFF_CODE + 0x60u), 16u);
    }
    /* symbol 0, then the imports (value = their PLT stub in an executable) */
    memset(&syms[0], 0, sizeof(syms[0]));
    syms[0].name = "";
    syms[1] = (fx_sym){ "open", exec ? fx_va1(f, OFF_CODE + 0x1a0u) : 0u, 0, 0x12u, 0 };
    syms[2] = (fx_sym){ "close", exec ? fx_va1(f, OFF_CODE + 0x1b0u) : 0u, 0, 0x12u, 0 };
    syms[3] = (fx_sym){ "write", exec ? fx_va1(f, OFF_CODE + 0x1c0u) : 0u, 0, 0x12u, 0 };
    syms[4] = (fx_sym){ "global_obj", 0, 0, 0x11u, 0 };
    nsyms = 5;
    f->symoffset = nsyms;
    for (k = 0; k < NB_GNU; k++)                       /* definitions grouped by bucket */
        for (i = 0; i < nd; i++)
            if (rs_gnu_hash(defs[i].name) % NB_GNU == k) syms[nsyms++] = defs[i];
    f->nsyms = nsyms;
    /* .dynstr and .dynsym */
    b[OFF_STR] = 0;
    for (i = 0; i < nsyms; i++) {
        uint8_t *s = b + OFF_SYM + i * 16u;
        uint32_t len = (uint32_t)strlen(syms[i].name);
        if (i) {
            memcpy(b + OFF_STR + str, syms[i].name, len + 1u);
            put32(s, str);
            str += len + 1u;
        }
        put32(s + 4, syms[i].value);
        put32(s + 8, syms[i].size);
        s[12] = (uint8_t)syms[i].info;
        put16(s + 14, syms[i].shndx);
    }
    f->strsz = str;
    /* .gnu.hash: nbuckets, symoffset, bloom words (2), shift 6 */
    if (gnu) {
        uint8_t *g = b + OFF_GNU;
        uint32_t last[NB_GNU] = { 0, 0, 0 };
        put32(g, NB_GNU);
        put32(g + 4, f->symoffset);
        put32(g + 8, 2u);
        put32(g + 12, 6u);
        for (i = f->symoffset; i < nsyms; i++) {
            uint32_t h = rs_gnu_hash(syms[i].name), bk = h % NB_GNU;
            bloom[(h / 32u) % 2u] |= (1u << (h % 32u)) | (1u << ((h >> 6) % 32u));
            if (!get32(g + 24 + bk * 4u)) put32(g + 24 + bk * 4u, i);
            last[bk] = i;
        }
        put32(g + 16, bloom[0]);
        put32(g + 20, bloom[1]);
        for (i = f->symoffset; i < nsyms; i++) {
            uint32_t h = rs_gnu_hash(syms[i].name), bk = h % NB_GNU;
            put32(g + 24 + NB_GNU * 4u + (i - f->symoffset) * 4u, (h & ~1u) | (last[bk] == i ? 1u : 0u));
        }
    }
    /* .hash: nbucket, nchain, buckets, chains */
    if (sysv) {
        uint8_t *h = b + OFF_HASH;
        put32(h, NB_SYSV);
        put32(h + 4, nsyms);
        for (i = 1; i < nsyms; i++) {
            uint32_t bk = rs_sysv_hash(syms[i].name) % NB_SYSV;
            put32(h + 8 + NB_SYSV * 4u + i * 4u, get32(h + 8 + bk * 4u));
            put32(h + 8 + bk * 4u, i);
        }
    }
    /* .rel.plt: JUMP_SLOT open, close, write; .rel.dyn: one GLOB_DAT of global_obj */
    for (i = 0; i < 3u; i++) {
        put32(b + OFF_RELP + i * 8u, fx_va2(f, OFF_GOT + 12u + i * 4u));
        put32(b + OFF_RELP + i * 8u + 4, (i + 1u) << 8 | 22u);
        put32(b + OFF_GOT + 12u + i * 4u, plt0);       /* lazy: PLT0 */
    }
    put32(b + OFF_RELD, fx_va2(f, OFF_GOT + 0x30u));
    put32(b + OFF_RELD + 4, 4u << 8 | 21u);
    /* code: a Thumb "ldr r0, [pc, #imm]" at +0x100 reading the literal, which holds the
     * string's address; the string itself. */
    {
        uint32_t ldr_va = fx_va1(f, OFF_CODE + 0x100u), lit_va = fx_va1(f, OFF_LIT);
        uint32_t imm = (lit_va - ((ldr_va + 4u) & ~3u)) / 4u;
        for (i = 0; i < 0x100u; i += 2u) put16(b + OFF_CODE + i, 0xbf00u);   /* nops */
        put16(b + OFF_CODE + 0x100u, 0x4800u | imm);
        put32(b + OFF_LIT, fx_va1(f, OFF_STRG));
        memcpy(b + OFF_STRG, "/sys/power/state", 17);
    }
    /* .dynamic */
    {
        uint32_t tags[20][2], t = 0;
        if (gnu) { tags[t][0] = 0x6ffffef5u; tags[t++][1] = fx_va1(f, OFF_GNU); }
        if (sysv) { tags[t][0] = 4u; tags[t++][1] = fx_va1(f, OFF_HASH); }
        tags[t][0] = 5u; tags[t++][1] = fx_va1(f, OFF_STR);
        tags[t][0] = 6u; tags[t++][1] = fx_va1(f, OFF_SYM);
        tags[t][0] = 10u; tags[t++][1] = str;
        tags[t][0] = 11u; tags[t++][1] = 16u;
        tags[t][0] = 3u; tags[t++][1] = fx_va2(f, OFF_GOT);
        tags[t][0] = 2u; tags[t++][1] = 24u;
        tags[t][0] = 20u; tags[t++][1] = 17u;
        tags[t][0] = 23u; tags[t++][1] = fx_va1(f, OFF_RELP);
        tags[t][0] = 17u; tags[t++][1] = fx_va1(f, OFF_RELD);
        tags[t][0] = 18u; tags[t++][1] = 8u;
        tags[t][0] = 19u; tags[t++][1] = 8u;
        tags[t][0] = 0u; tags[t++][1] = 0u;
        for (k = 0; k < t; k++) {
            put32(b + OFF_DYN + k * 8u, tags[k][0]);
            put32(b + OFF_DYN + k * 8u + 4u, tags[k][1]);
        }
        f->dyn_count = t;
    }
    /* ELF header and program headers: LOAD r-x, LOAD rw-, DYNAMIC */
    memcpy(b, "\x7f" "ELF\x01\x01\x01", 7);
    put16(b + 16, exec ? 2u : 3u);
    put16(b + 18, 40u);
    put32(b + 20, 1u);
    put32(b + 28, 0x34u);
    put16(b + 40, 52u);
    put16(b + 42, 32u);
    put16(b + 44, 3u);
    {
        uint32_t ph[3][8] = {
            { 1u, 0u, f->v1, f->v1, FX_SEG1, FX_SEG1, 5u, 0x8000u },
            { 1u, FX_SEG1, f->v2, f->v2, FX_FILE - FX_SEG1, 0x400u, 6u, 0x8000u },
            { 2u, OFF_DYN, f->v2, f->v2, 0x100u, 0x100u, 6u, 4u },
        };
        for (i = 0; i < 3u; i++)
            for (k = 0; k < 8u; k++) put32(b + 0x34u + i * 32u + k * 4u, ph[i][k]);
    }
}

/* A mapped image: segment 1 at base (bias + V1), segment 2 page at bias + V2. Each region
 * is a heap buffer of its exact length. */
typedef struct {
    rs_image img;
    uint8_t *buf[2];
    uint32_t len[2], addr[2];
    uint32_t bias;
} fx_map;

static int is_ptr_tag(uint32_t tag) {   /* the tags glibc relocates (elf/get-dynamic-info.h) */
    return tag == 4u || tag == 3u || tag == 5u || tag == 6u || tag == 7u || tag == 17u || tag == 23u ||
           tag == 0x6ffffff0u || tag == 0x6ffffef5u;
}

/* relocate: 1 add the bias to the d_ptr tags, as glibc does for a moved library. */
static void fx_map_at(fx_map *m, const fx *f, uint32_t bias, int relocate, uint32_t seg1_len) {
    uint32_t i;
    memset(m, 0, sizeof(*m));
    m->bias = bias;
    m->addr[0] = bias + f->v1;
    m->addr[1] = bias + f->v2;
    m->len[0] = seg1_len;
    m->len[1] = 0x1000u;
    m->buf[0] = calloc(1, m->len[0]);
    m->buf[1] = calloc(1, m->len[1]);
    if (!m->buf[0] || !m->buf[1]) abort();
    memcpy(m->buf[0], f->file, seg1_len < FX_SEG1 ? seg1_len : FX_SEG1);
    memcpy(m->buf[1], f->file + FX_SEG1, FX_FILE - FX_SEG1);
    if (relocate)
        for (i = 0; i < f->dyn_count; i++) {
            uint8_t *e = m->buf[1] + (OFF_DYN - FX_SEG1) + i * 8u;
            if (is_ptr_tag(get32(e))) put32(e + 4, get32(e + 4) + bias);
        }
    rs_image_init(&m->img);
    if (rs_image_add_region(&m->img, m->addr[0], m->len[0], RS_R | RS_X, 0, m->buf[0]) ||
        rs_image_add_region(&m->img, m->addr[1], m->len[1], RS_R | RS_W, FX_SEG1, m->buf[1]))
        abort();
}

static void fx_unmap(fx_map *m) {
    free(m->buf[0]);
    free(m->buf[1]);
    m->buf[0] = m->buf[1] = 0;
}

/* Memory byte at virtual address va of a mapped fixture. */
static uint8_t *fx_at(fx_map *m, const fx *f, uint32_t va) {
    if (va >= f->v1 && va - f->v1 < m->len[0]) return m->buf[0] + (va - f->v1);
    if (va >= f->v2 && va - f->v2 < m->len[1]) return m->buf[1] + (va - f->v2);
    abort();
}

/* ------------------------------------------------------------ positive cases */

static void lib_lookups(const char *tag, fx_map *m, const fx *f, uint32_t want_form) {
    rs_sym s;
    char n[128];
    uint32_t rc;
    rc = rs_elf_open(&m->img, RS_ET_DYN);
    snprintf(n, sizeof(n), "%s open", tag);
    chk_rc(n, rc, RS_OK);
    if (rc) return;
    snprintf(n, sizeof(n), "%s dyn_form", tag);
    chk(n, m->img.dyn_form == want_form);
    snprintf(n, sizeof(n), "%s bias", tag);
    chk(n, m->img.bias == m->bias);
    rc = rs_func(&m->img, "alpha", 16u, 4u, &s);
    snprintf(n, sizeof(n), "%s alpha", tag);
    chk(n, rc == RS_OK && s.value == (fx_va1(f, OFF_CODE) | 1u) && s.size == 16u);
    rc = rs_func(&m->img, "beta", 0, 2u, &s);
    snprintf(n, sizeof(n), "%s beta", tag);
    chk(n, rc == RS_OK && s.value == (fx_va1(f, OFF_CODE + 0x10u) | 1u));
    rc = rs_func(&m->img, "lambda", 4u, 4u, &s);
    snprintf(n, sizeof(n), "%s lambda", tag);
    chk(n, rc == RS_OK && s.value == (fx_va1(f, OFF_CODE + 0x98u) | 1u));
    rc = rs_backup_resolve(&m->img, &s);
    snprintf(n, sizeof(n), "%s Backup_read_4Byte", tag);
    chk(n, rc == RS_OK && s.value == (fx_va1(f, OFF_CODE + 0x50u) | 1u) && s.size == 48u);
    snprintf(n, sizeof(n), "%s missing name", tag);
    chk_rc(n, rs_sym_lookup(&m->img, "nope_not_here", &s), RS_E_NOT_FOUND);
    snprintf(n, sizeof(n), "%s import is undefined here", tag);
    chk_rc(n, rs_sym_lookup(&m->img, "open", &s), f->gnu ? RS_E_NOT_FOUND : RS_E_SYM_UNDEF);
    snprintf(n, sizeof(n), "%s object", tag);
    chk_rc(n, rs_func(&m->img, "gamma", 0, 2u, &s), RS_E_SYM_TYPE);
    snprintf(n, sizeof(n), "%s weak", tag);
    chk_rc(n, rs_func(&m->img, "delta", 0, 2u, &s), RS_E_SYM_BIND);
    snprintf(n, sizeof(n), "%s no thumb", tag);
    chk_rc(n, rs_func(&m->img, "epsilon", 0, 2u, &s), RS_E_SYM_THUMB);
    snprintf(n, sizeof(n), "%s misaligned", tag);
    chk_rc(n, rs_func(&m->img, "zeta", 0, 4u, &s), RS_E_SYM_ALIGN);
    snprintf(n, sizeof(n), "%s 2-aligned ok", tag);
    chk_rc(n, rs_func(&m->img, "zeta", 0, 2u, &s), RS_OK);
    snprintf(n, sizeof(n), "%s not executable", tag);
    chk_rc(n, rs_func(&m->img, "eta", 0, 2u, &s), RS_E_SYM_EXEC);
    snprintf(n, sizeof(n), "%s past the mapping", tag);
    chk_rc(n, rs_func(&m->img, "theta", 0, 2u, &s), RS_E_SYM_EXEC);
    snprintf(n, sizeof(n), "%s wrong size", tag);
    chk_rc(n, rs_func(&m->img, "alpha", 17u, 4u, &s), RS_E_SYM_SIZE);
    snprintf(n, sizeof(n), "%s bad align arg", tag);
    chk_rc(n, rs_func(&m->img, "alpha", 0, 3u, &s), RS_E_ARG);
    snprintf(n, sizeof(n), "%s empty name", tag);
    chk_rc(n, rs_sym_lookup(&m->img, "", &s), RS_E_ARG);
    snprintf(n, sizeof(n), "%s suspend needs ET_EXEC", tag);
    {
        rs_suspend sp;
        chk_rc(n, rs_suspend_resolve(&m->img, 0, 0, &sp), RS_E_TYPE);
    }
}

static void positive_cases(void) {
    static const uint32_t biases[] = { 0x07144000u, 0x40000000u, 0x00100000u, 0xfff00000u - 0x12000u };
    uint32_t i, form;
    fx f;
    fx_map m;
    char tag[64];
    for (i = 0; i < 4u; i++)
        for (form = 0; form < 2u; form++) {
            int gnu = (int)(i != 3u), sysv = (int)(i >= 2u);
            fx_build(&f, 0, gnu, sysv);
            fx_map_at(&m, &f, biases[i], (int)form, FX_SEG1);
            snprintf(tag, sizeof(tag), "lib@%08x/%s/%s%s", biases[i], form ? "relocated" : "file",
                     gnu ? "gnu" : "", sysv ? "+sysv" : "");
            lib_lookups(tag, &m, &f, form ? RS_DYN_RELOCATED : RS_DYN_FILE);
            fx_unmap(&m);
        }
    /* the SysV table alone, through the fallback */
    fx_build(&f, 0, 0, 1);
    fx_map_at(&m, &f, 0x20000000u, 1, FX_SEG1);
    chk_rc("sysv only open", rs_elf_open(&m.img, RS_ET_DYN), RS_OK);
    {
        rs_sym s;
        chk("sysv only alpha", rs_func(&m.img, "alpha", 16u, 4u, &s) == RS_OK && s.via_gnu == 0);
        chk_rc("sysv only import undefined", rs_sym_lookup(&m.img, "close", &s), RS_E_SYM_UNDEF);
    }
    fx_unmap(&m);
    /* bias 0 library: both forms are one */
    fx_build(&f, 0, 1, 0);
    fx_map_at(&m, &f, 0u, 0, FX_SEG1);
    chk_rc("lib@0 open", rs_elf_open(&m.img, RS_ET_DYN), RS_OK);
    chk("lib@0 same", m.img.dyn_form == RS_DYN_SAME);
    fx_unmap(&m);
    /* a small base: both readings of every d_ptr fit, the reader refuses to choose */
    fx_build(&f, 0, 1, 0);
    fx_map_at(&m, &f, 0x200u, 1, FX_SEG1);
    chk_rc("lib@0x200 ambiguous form", rs_elf_open(&m.img, RS_ET_DYN), RS_E_DYN_FORM);
    fx_unmap(&m);
}

static void exec_cases(void) {
    fx f;
    fx_map m;
    rs_suspend sp;
    uint32_t rc, slot, plt, kind, word, state;
    fx_build(&f, 1, 1, 0);
    fx_map_at(&m, &f, 0, 0, FX_SEG1);
    rc = rs_elf_open(&m.img, RS_ET_EXEC);
    chk_rc("exec open", rc, RS_OK);
    chk("exec same form", m.img.dyn_form == RS_DYN_SAME);
    chk_rc("exec as library", rs_elf_open(&m.img, RS_ET_DYN), RS_E_TYPE);
    rc = rs_elf_open(&m.img, RS_ET_EXEC);
    rc = rs_suspend_resolve(&m.img, 0x40000000u, 0x40100000u, &sp);
    chk_rc("exec suspend", rc, RS_OK);
    chk("exec suspend path", sp.path == fx_va1(&f, OFF_STRG));
    chk("exec suspend literal", sp.literal == fx_va1(&f, OFF_LIT));
    chk("exec suspend ldr", sp.ldr == fx_va1(&f, OFF_CODE + 0x100u));
    chk("exec suspend slots", sp.open_slot == fx_va2(&f, OFF_GOT + 12u) && sp.close_slot == fx_va2(&f, OFF_GOT + 16u) &&
                                  sp.write_slot == fx_va2(&f, OFF_GOT + 20u));
    chk("exec suspend plts", sp.open_plt == fx_va1(&f, OFF_CODE + 0x1a0u) && sp.close_plt == fx_va1(&f, OFF_CODE + 0x1b0u));
    chk("exec suspend lazy", sp.open_state == RS_GOT_LAZY && sp.close_state == RS_GOT_LAZY);
    chk_rc("exec glob_dat object", rs_got_slot(&m.img, "global_obj", &slot, &plt, &kind), RS_E_IMPORT_DEFINED);
    chk_rc("exec no import", rs_got_slot(&m.img, "fopen", &slot, &plt, &kind), RS_E_NO_IMPORT);
    /* the open slot bound into libc, then pointing elsewhere */
    put32(fx_at(&m, &f, fx_va2(&f, OFF_GOT + 12u)), 0x40001234u);
    chk("exec bound", rs_suspend_resolve(&m.img, 0x40000000u, 0x40100000u, &sp) == RS_OK && sp.open_state == RS_GOT_BOUND);
    chk_rc("exec bound outside libc", rs_suspend_resolve(&m.img, 0x50000000u, 0x50100000u, &sp), RS_E_GOT_WORD);
    chk("exec bound outside step", sp.step == 2u);
    chk_rc("exec got_word", rs_got_word(&m.img, fx_va2(&f, OFF_GOT + 16u), 0, 0, &word, &state), RS_OK);
    chk_rc("exec got_word bounds", rs_got_word(&m.img, 0x7000u, 0, 0, &word, &state), RS_E_BOUNDS);
    fx_unmap(&m);

    /* GOT inside PT_GNU_RELRO, then a read-only GOT mapping */
    fx_build(&f, 1, 1, 0);
    put16(f.file + 44, 4u);
    {
        uint32_t ph[8] = { 0x6474e552u, OFF_GOT, fx_va2(&f, OFF_GOT), fx_va2(&f, OFF_GOT), 0x40u, 0x40u, 4u, 1u };
        uint32_t k;
        for (k = 0; k < 8u; k++) put32(f.file + 0x34u + 3u * 32u + k * 4u, ph[k]);
    }
    fx_map_at(&m, &f, 0, 0, FX_SEG1);
    chk_rc("relro open", rs_elf_open(&m.img, RS_ET_EXEC), RS_OK);
    chk_rc("relro got", rs_got_slot(&m.img, "open", &slot, &plt, &kind), RS_E_GOT_RO);
    fx_unmap(&m);
    fx_build(&f, 1, 1, 0);
    fx_map_at(&m, &f, 0, 0, FX_SEG1);
    m.img.region[1].flags = RS_R;
    chk_rc("ro got open", rs_elf_open(&m.img, RS_ET_EXEC), RS_OK);
    chk_rc("ro got", rs_got_slot(&m.img, "open", &slot, &plt, &kind), RS_E_GOT_RO);
    fx_unmap(&m);

    /* two JUMP_SLOTs of open */
    fx_build(&f, 1, 1, 0);
    put32(f.file + OFF_RELP + 2u * 8u + 4u, 1u << 8 | 22u);
    fx_map_at(&m, &f, 0, 0, FX_SEG1);
    rs_elf_open(&m.img, RS_ET_EXEC);
    chk_rc("open twice", rs_got_slot(&m.img, "open", &slot, &plt, &kind), RS_E_IMPORT_TWICE);
    fx_unmap(&m);

    /* GLOB_DAT fallback: open only through .rel.dyn */
    fx_build(&f, 1, 1, 0);
    put32(f.file + OFF_RELP + 4u, 0u);                      /* JUMP_SLOT of open gone */
    put32(f.file + OFF_RELD + 4, 1u << 8 | 21u);            /* GLOB_DAT of open */
    fx_map_at(&m, &f, 0, 0, FX_SEG1);
    rs_elf_open(&m.img, RS_ET_EXEC);
    chk("glob_dat fallback", rs_got_slot(&m.img, "open", &slot, &plt, &kind) == RS_OK && kind == 21u &&
                                 slot == fx_va2(&f, OFF_GOT + 0x30u));
    fx_unmap(&m);

    /* string: none, twice; literal: none, twice, in data; ldr: none, twice */
    {
        struct { const char *name; uint32_t want; uint32_t step; } cs[] = {
            { "string none", RS_E_STR_NONE, 3u }, { "string twice", RS_E_STR_MANY, 3u },
            { "literal none", RS_E_XREF_NONE, 4u }, { "literal twice", RS_E_XREF_MANY, 4u },
            { "literal in data", RS_E_XREF_DATA, 4u }, { "ldr none", RS_E_LDR_NONE, 4u },
            { "ldr twice", RS_E_LDR_MANY, 4u }, { "ldr.w accepted", RS_OK, 0u },
        };
        uint32_t c;
        for (c = 0; c < sizeof(cs) / sizeof(cs[0]); c++) {
            fx_build(&f, 1, 1, 0);
            if (c == 0) f.file[OFF_STRG + 3] = 'X';
            if (c == 1) memcpy(f.file + OFF_STRG + 0x40u, "/sys/power/state", 17);
            if (c == 2 || c == 4) put32(f.file + OFF_LIT, 0);
            if (c == 3) put32(f.file + OFF_LIT + 4u, fx_va1(&f, OFF_STRG));
            if (c == 4) put32(f.file + OFF_GOT + 0x60u, fx_va1(&f, OFF_STRG));   /* only in the data segment */
            if (c == 5) put16(f.file + OFF_CODE + 0x100u, 0xbf00u);
            if (c == 6) put16(f.file + OFF_CODE + 0x0fcu, 0x4800u | ((fx_va1(&f, OFF_LIT) - ((fx_va1(&f, OFF_CODE + 0xfcu) + 4u) & ~3u)) / 4u));
            if (c == 7) {                                     /* ldr.w r0, [pc, #imm12] instead */
                uint32_t at = fx_va1(&f, OFF_CODE + 0x0f0u);
                put16(f.file + OFF_CODE + 0x100u, 0xbf00u);
                put16(f.file + OFF_CODE + 0x0f0u, 0xf8dfu);
                put16(f.file + OFF_CODE + 0x0f2u, (fx_va1(&f, OFF_LIT) - ((at + 4u) & ~3u)) & 0xFFFu);
            }
            fx_map_at(&m, &f, 0, 0, FX_SEG1);
            rs_elf_open(&m.img, RS_ET_EXEC);
            chk_rc(cs[c].name, rs_suspend_resolve(&m.img, 0, 0, &sp), cs[c].want);
            chk(cs[c].name, sp.step == cs[c].step);
            fx_unmap(&m);
        }
    }
}

/* ------------------------------------------------------------ corruptions */

typedef void (*fx_edit)(fx *f);
static void e_magic(fx *f) { f->file[1] = 'X'; }
static void e_class(fx *f) { f->file[4] = 2; }
static void e_data(fx *f) { f->file[5] = 2; }
static void e_version(fx *f) { put32(f->file + 20, 2u); }
static void e_machine(fx *f) { put16(f->file + 18, 183u); }
static void e_phentsize(fx *f) { put16(f->file + 42, 56u); }
static void e_phnum0(fx *f) { put16(f->file + 44, 0u); }
static void e_phnum_big(fx *f) { put16(f->file + 44, 0xffffu); }
static void e_phoff_far(fx *f) { put32(f->file + 28, 0xfffffff0u); }
static void e_phoff_out(fx *f) { put32(f->file + 28, 0xff0u); }
static void e_no_load(fx *f) { put32(f->file + 0x34, 9u); put32(f->file + 0x54, 9u); }
static void e_load_off(fx *f) { put32(f->file + 0x34 + 4, 0x1000u); }
static void e_load_order(fx *f) { put32(f->file + 0x54 + 8, 0u); }
static void e_load_fsz(fx *f) { put32(f->file + 0x34 + 16, 0x2000u); }
static void e_no_dyn(fx *f) { put32(f->file + 0x74, 9u); }
static void e_two_dyn(fx *f) { put16(f->file + 44, 4u); memcpy(f->file + 0x94, f->file + 0x74, 32); }
static void e_dyn_out(fx *f) { put32(f->file + 0x74 + 8, 0x30000u); }
static void e_dyn_unterm(fx *f) {
    uint32_t i;
    for (i = 0; i < 0x100u / 8u; i++) { put32(f->file + OFF_DYN + i * 8u, 1u); put32(f->file + OFF_DYN + i * 8u + 4, 0); }
}
static void e_dyn_dup(fx *f) { put32(f->file + OFF_DYN + 3u * 8u, 6u); }            /* a second DT_SYMTAB */
static void e_dyn_rela(fx *f) { put32(f->file + OFF_DYN + 7u * 8u, 7u); }            /* DT_RELA */
static void e_dyn_pltrel(fx *f) { put32(f->file + OFF_DYN + 7u * 8u + 4u, 7u); }     /* DT_PLTREL = DT_RELA */
static void e_dyn_relent(fx *f) { put32(f->file + OFF_DYN + 11u * 8u + 4u, 12u); }
static void e_dyn_ptr(fx *f) { put32(f->file + OFF_DYN + 2u * 8u + 4u, 0x7777000u); }
static void e_no_symtab(fx *f) { put32(f->file + OFF_DYN + 2u * 8u, 1u); }
static void e_syment(fx *f) { put32(f->file + OFF_DYN + 4u * 8u + 4u, 24u); }
static void e_strsz_big(fx *f) { put32(f->file + OFF_DYN + 3u * 8u + 4u, 0x5000u); }
static void e_no_hash(fx *f) { put32(f->file + OFF_DYN, 1u); }
static void e_gnu_nb0(fx *f) { put32(f->file + OFF_GNU, 0u); }
static void e_gnu_bloom3(fx *f) { put32(f->file + OFF_GNU + 8, 3u); }
static void e_gnu_shift(fx *f) { put32(f->file + OFF_GNU + 12, 40u); }
static void e_gnu_nb_huge(fx *f) { put32(f->file + OFF_GNU, 0x0fffffffu); }
static void e_gnu_bloom_huge(fx *f) { put32(f->file + OFF_GNU + 8, 0x80000000u); }
static void e_gnu_tables_out(fx *f) { put32(f->file + OFF_GNU, 0xF0000u); }
static void e_gnu_below(fx *f) {
    uint32_t k;
    for (k = 0; k < NB_GNU; k++) put32(f->file + OFF_GNU + 24 + k * 4u, 1u);
}
static void e_gnu_noend(fx *f) {      /* every chain word without its end bit: the walk runs to the mapping's end */
    uint32_t i;
    for (i = 0; i < 0x200u; i += 4u) put32(f->file + OFF_GNU + 24 + NB_GNU * 4u + i, 0x55555554u);
    memset(f->file + OFF_GNU + 24 + NB_GNU * 4u + 0x200u, 0x54, FX_SEG1 - (OFF_GNU + 24 + NB_GNU * 4u + 0x200u));
}
static void e_gnu_bucket_out(fx *f) {
    uint32_t k;
    for (k = 0; k < NB_GNU; k++) put32(f->file + OFF_GNU + 24 + k * 4u, 0x7fffffffu);
}
static void e_gnu_dup(fx *f) {
    g_fx_dup = 1;
    fx_build(f, 0, 1, 0);
    g_fx_dup = 0;
}
static void e_name_out(fx *f) {       /* every name offset past DT_STRSZ */
    uint32_t i;
    for (i = 1; i < f->nsyms; i++) put32(f->file + OFF_SYM + i * 16u, 0x4000u);
}
static void e_name_nonul(fx *f) {     /* DT_STRSZ ends inside "alpha" */
    uint32_t i;
    for (i = f->symoffset; i < f->nsyms; i++) {
        uint32_t nm = get32(f->file + OFF_SYM + i * 16u);
        if (!strcmp((const char *)f->file + OFF_STR + nm, "alpha")) put32(f->file + OFF_DYN + 3u * 8u + 4u, nm + 3u);
    }
}
static void e_sym_out(fx *f) { put32(f->file + OFF_DYN + 2u * 8u + 4u, 0xff8u); }   /* DT_SYMTAB at the page end */
static void e_sysv_loop(fx *f) {
    uint32_t i;
    for (i = 0; i < NB_SYSV; i++) put32(f->file + OFF_HASH + 8 + i * 4u, 1u);
    put32(f->file + OFF_HASH + 8 + NB_SYSV * 4u + 1u * 4u, 1u);       /* "open" (undefined) chains to itself */
}
static void e_sysv_idx(fx *f) {
    uint32_t i;
    for (i = 0; i < NB_SYSV; i++) put32(f->file + OFF_HASH + 8 + i * 4u, 0x400u);
}
static void e_sysv_n0(fx *f) { put32(f->file + OFF_HASH, 0u); }
static void e_sysv_out(fx *f) { put32(f->file + OFF_HASH + 4, 0xF0000u); }

typedef struct {
    const char *name;
    fx_edit edit;
    int sysv_only;            /* build with DT_HASH only */
    uint32_t want_open;       /* rs_elf_open() result */
    uint32_t want_lookup;     /* rs_func("alpha") result when open succeeds */
} corruption;

static void corruption_cases(void) {
    static const corruption cs[] = {
        { "magic", e_magic, 0, RS_E_MAGIC, 0 },
        { "class", e_class, 0, RS_E_CLASS, 0 },
        { "data", e_data, 0, RS_E_DATA, 0 },
        { "version", e_version, 0, RS_E_VERSION, 0 },
        { "machine", e_machine, 0, RS_E_MACHINE, 0 },
        { "phentsize", e_phentsize, 0, RS_E_PHDR, 0 },
        { "phnum 0", e_phnum0, 0, RS_E_PHDR, 0 },
        { "phnum huge", e_phnum_big, 0, RS_E_PHDR, 0 },
        { "phoff wraps", e_phoff_far, 0, RS_E_PHDR, 0 },
        { "phoff past the page", e_phoff_out, 0, RS_E_PHDR, 0 },
        { "no PT_LOAD", e_no_load, 0, RS_E_LOAD, 0 },
        { "first PT_LOAD not at offset 0", e_load_off, 0, RS_E_LOAD, 0 },
        { "PT_LOAD overlap", e_load_order, 0, RS_E_LOAD, 0 },
        { "filesz > memsz", e_load_fsz, 0, RS_E_LOAD, 0 },
        { "no PT_DYNAMIC", e_no_dyn, 0, RS_E_DYNAMIC, 0 },
        { "two PT_DYNAMIC", e_two_dyn, 0, RS_E_DYNAMIC, 0 },
        { "PT_DYNAMIC outside", e_dyn_out, 0, RS_E_DYNAMIC, 0 },
        { "no DT_NULL", e_dyn_unterm, 0, RS_E_DYN_UNTERMINATED, 0 },
        { "DT_SYMTAB twice", e_dyn_dup, 0, RS_E_DYN_DUP, 0 },
        { "DT_RELA", e_dyn_rela, 0, RS_E_RELTAB, 0 },
        { "DT_PLTREL RELA", e_dyn_pltrel, 0, RS_E_RELTAB, 0 },
        { "DT_RELENT 12", e_dyn_relent, 0, RS_E_RELTAB, 0 },
        { "d_ptr nowhere", e_dyn_ptr, 0, RS_E_DYN_PTR, 0 },
        { "no DT_SYMTAB", e_no_symtab, 0, RS_E_NO_SYMTAB, 0 },
        { "DT_SYMENT 24", e_syment, 0, RS_E_SYMENT, 0 },
        { "DT_STRSZ past the mapping", e_strsz_big, 0, RS_E_BOUNDS, 0 },
        { "no hash table", e_no_hash, 0, RS_E_NO_HASH, 0 },
        { "gnu nbuckets 0", e_gnu_nb0, 0, RS_OK, RS_E_GNU_HASH },
        { "gnu bloom 3 words", e_gnu_bloom3, 0, RS_OK, RS_E_GNU_HASH },
        { "gnu shift 40", e_gnu_shift, 0, RS_OK, RS_E_GNU_HASH },
        { "gnu nbuckets huge", e_gnu_nb_huge, 0, RS_OK, RS_E_GNU_HASH },
        { "gnu bloom huge", e_gnu_bloom_huge, 0, RS_OK, RS_E_GNU_HASH },
        { "gnu tables past the mapping", e_gnu_tables_out, 0, RS_OK, RS_E_BOUNDS },
        { "gnu bucket below symoffset", e_gnu_below, 0, RS_OK, RS_E_CHAIN },
        { "gnu chain without end", e_gnu_noend, 0, RS_OK, RS_E_BOUNDS },
        { "gnu bucket past the table", e_gnu_bucket_out, 0, RS_OK, RS_E_CHAIN },
        { "gnu duplicate definition", e_gnu_dup, 0, RS_OK, RS_E_DUPLICATE },
        { "names past DT_STRSZ", e_name_out, 0, RS_OK, RS_E_STRING },
        { "DT_STRSZ cuts the last name", e_name_nonul, 0, RS_OK, RS_E_STRING },
        { "DT_SYMTAB at the page end", e_sym_out, 0, RS_OK, RS_E_BOUNDS },
        { "sysv chain loop", e_sysv_loop, 1, RS_OK, RS_E_CHAIN },
        { "sysv index past nchain", e_sysv_idx, 1, RS_OK, RS_E_CHAIN },
        { "sysv nbucket 0", e_sysv_n0, 1, RS_OK, RS_E_HASH },
        { "sysv tables past the mapping", e_sysv_out, 1, RS_OK, RS_E_BOUNDS },
    };
    uint32_t c, form;
    for (c = 0; c < sizeof(cs) / sizeof(cs[0]); c++)
        for (form = 0; form < 2u; form++) {
            fx f;
            fx_map m;
            rs_sym s;
            char n[128];
            uint32_t rc;
            fx_build(&f, 0, !cs[c].sysv_only, cs[c].sysv_only);
            cs[c].edit(&f);
            fx_map_at(&m, &f, 0x30000000u, (int)form, FX_SEG1);
            rc = rs_elf_open(&m.img, RS_ET_DYN);
            snprintf(n, sizeof(n), "corrupt %s (%s) open", cs[c].name, form ? "relocated" : "file");
            /* "d_ptr nowhere" relocated: the bad value + bias still lies nowhere */
            chk_rc(n, rc, cs[c].want_open);
            if (rc == RS_OK) {
                snprintf(n, sizeof(n), "corrupt %s (%s) lookup", cs[c].name, form ? "relocated" : "file");
                chk_rc(n, rs_func(&m.img, "alpha", 0, 2u, &s), cs[c].want_lookup);
            }
            fx_unmap(&m);
        }
    /* a truncated first mapping: the tables run past it */
    {
        static const uint32_t lens[] = { 0x34u, 0x80u, 0x200u, 0x520u, 0x7ffu, 0x9f0u };
        uint32_t i;
        for (i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
            fx f;
            fx_map m;
            rs_sym s;
            uint32_t rc;
            char n[96];
            fx_build(&f, 0, 1, 0);
            fx_map_at(&m, &f, 0x30000000u, 1, lens[i]);
            rc = rs_elf_open(&m.img, RS_ET_DYN);
            if (rc == RS_OK) rc = rs_func(&m.img, "alpha", 0, 2u, &s);
            snprintf(n, sizeof(n), "truncated first mapping %#x refuses", lens[i]);
            chk(n, rc != RS_OK);
            fx_unmap(&m);
        }
    }
    /* the mixed form: DT_SYMTAB relocated, the others as in the file */
    {
        fx f;
        fx_map m;
        fx_build(&f, 0, 1, 0);
        fx_map_at(&m, &f, 0x30000000u, 0, FX_SEG1);
        put32(m.buf[1] + (OFF_DYN - FX_SEG1) + 2u * 8u + 4u, get32(m.buf[1] + (OFF_DYN - FX_SEG1) + 2u * 8u + 4u) + 0x30000000u);
        chk_rc("mixed d_ptr forms", rs_elf_open(&m.img, RS_ET_DYN), RS_E_DYN_FORM);
        fx_unmap(&m);
    }
    /* an executable that is not where its PT_LOAD says */
    {
        fx f;
        fx_map m;
        fx_build(&f, 1, 1, 0);
        fx_map_at(&m, &f, 0x1000u, 0, FX_SEG1);
        chk_rc("moved executable", rs_elf_open(&m.img, RS_ET_EXEC), RS_E_LOAD);
        fx_unmap(&m);
    }
}

/* ------------------------------------------------------------ signatures, ConPut, Fsys */

static void signature_cases(void) {
    fx f;
    fx_map m;
    rs_conput cp;
    rs_fsys fs;
    uint32_t i, fnv, seen, total = 0, n = rs_sig_count();
    uint8_t orig[12], jump[12];
    chk("sig table has ConPutWriteStill and six Fsys of each family", n == 13u && rs_sig_size(0) == 304u &&
        !strcmp(rs_sig_name(1), "Fsys_Open") && !strcmp(rs_sig_name(7), "Fsys_Open"));
    for (i = 0; i < n; i++) total += rs_sig_size(i);
    chk("sig sizes", total == 304u + 2192u + 552u + 512u + 448u + 444u + 356u   /* family A */
                              + 256u + 540u + 200u + 480u + 492u + 360u);     /* family B */
    chk("sig name out of range", !strcmp(rs_sig_name(99), "?"));
    /* A synthetic library that exports a 304-byte "ConPutWriteStill" whose code is not
     * Sony's: found by name, refused by the signature. */
    fx_build(&f, 0, 1, 0);
    {
        const char *cn = rs_sig_name(0);
        uint32_t len = (uint32_t)strlen(cn), sym = 0, k;
        /* rename "iota" (4 bytes at +0x90) into ConPutWriteStill of 304 bytes at +0x200 (4-aligned) */
        for (k = f.symoffset; k < f.nsyms; k++)
            if (!strcmp((const char *)f.file + OFF_STR + get32(f.file + OFF_SYM + k * 16u), "iota")) sym = k;
        memcpy(f.file + OFF_STR + f.strsz, cn, len + 1u);
        put32(f.file + OFF_SYM + sym * 16u, f.strsz);
        put32(f.file + OFF_SYM + sym * 16u + 4u, fx_va1(&f, 0xc00u) | 1u);
        put32(f.file + OFF_SYM + sym * 16u + 8u, 304u);
        put32(f.file + OFF_DYN + 3u * 8u + 4u, f.strsz + len + 1u);   /* DT_STRSZ (no hash change: */
        /* the GNU chain still holds iota's hash, so the lookup must not find it by the new name) */
        fx_map_at(&m, &f, 0x07144000u, 1, FX_SEG1);
        chk_rc("conput open", rs_elf_open(&m.img, RS_ET_DYN), RS_OK);
        for (k = 0; k < 12u; k++) orig[k] = (uint8_t)(0x10u + k);
        memset(jump, 0xab, sizeof(jump));
        chk_rc("conput not hashed under its name", rs_conput_resolve(&m.img, orig, jump, &cp), RS_E_NOT_FOUND);
        fx_unmap(&m);
        /* now with the hash fixed: rebuild the chain word of that symbol (one bucket per
         * symbol is enough here: make it a SysV-only image) */
        put32(f.file + OFF_DYN, 4u);                 /* DT_GNU_HASH -> DT_HASH */
        put32(f.file + OFF_DYN + 4u, fx_va1(&f, OFF_HASH));
        {
            uint8_t *h = f.file + OFF_HASH;
            memset(h, 0, 0x100);
            put32(h, NB_SYSV);
            put32(h + 4, f.nsyms);
            for (k = 1; k < f.nsyms; k++) {
                const char *nm = (const char *)f.file + OFF_STR + get32(f.file + OFF_SYM + k * 16u);
                uint32_t bk = rs_sysv_hash(nm) % NB_SYSV;
                put32(h + 8 + NB_SYSV * 4u + k * 4u, get32(h + 8 + bk * 4u));
                put32(h + 8 + bk * 4u, k);
            }
        }
        for (k = 0; k < 12u; k++) f.file[0xc00u + k] = orig[k];
        fx_map_at(&m, &f, 0x07144000u, 1, FX_SEG1);
        chk_rc("conput open 2", rs_elf_open(&m.img, RS_ET_DYN), RS_OK);
        chk_rc("conput foreign code refused", rs_conput_resolve(&m.img, orig, jump, &cp), RS_E_SIG);
        chk("conput foreign code site", cp.site == 0xc00u && cp.site_state == RS_SITE_ORIGINAL);
        for (k = 0; k < 12u; k++) m.buf[0][0xc00u + k] = jump[k];
        chk_rc("conput our jump, foreign code", rs_conput_resolve(&m.img, orig, jump, &cp), RS_E_SIG);
        chk("conput our jump seen", cp.site_state == RS_SITE_OURS);
        m.buf[0][0xc00u] ^= 1u;
        chk_rc("conput neither", rs_conput_resolve(&m.img, orig, jump, &cp), RS_E_SITE);
        chk_rc("conput no jump given", rs_conput_resolve(&m.img, orig, 0, &cp), RS_E_SITE);
        /* rs_masked_fnv itself: sizes, index, bounds */
        {
            chk_rc("masked fnv wrong size", rs_masked_fnv(&m.img, 0xc00u, 305u, 0, 0, 0, 0, &fnv, &seen), RS_E_SYM_SIZE);
            chk_rc("masked fnv bad index", rs_masked_fnv(&m.img, 0xc00u, 304u, 99u, 0, 0, 0, &fnv, &seen), RS_E_ARG);
            chk_rc("masked fnv past the mapping", rs_masked_fnv(&m.img, 0xf00u, 304u, 0, 0, 0, 0, &fnv, &seen), RS_E_BOUNDS);
        }
        /* changing a byte changes the masked hash unless the byte is masked: count both kinds */
        {
            uint32_t base_fnv, pos, changed = 0, same = 0;
            rs_masked_fnv(&m.img, 0xc00u, 304u, 0, 0, 0, 0, &base_fnv, &seen);
            for (pos = 0; pos < 304u; pos++) {
                m.buf[0][0xc00u + pos] ^= 0x5au;
                rs_masked_fnv(&m.img, 0xc00u, 304u, 0, 0, 0, 0, &fnv, &seen);
                m.buf[0][0xc00u + pos] ^= 0x5au;
                if (fnv != base_fnv) changed++;
                else same++;
            }
            chk("masked fnv: 185 bytes count, 119 do not", changed == 185u && same == 119u);
        }
        fx_unmap(&m);
    }
    /* Fsys: the synthetic library has no Fsys_*: not found, entry 0 */
    fx_build(&f, 0, 1, 0);
    fx_map_at(&m, &f, 0x07144000u, 1, FX_SEG1);
    rs_elf_open(&m.img, RS_ET_DYN);
    chk_rc("fsys not found", rs_fsys_resolve(&m.img, &fs), RS_E_NOT_FOUND);
    chk("fsys not found entry", fs.fn == 0u && fs.why == RS_E_NOT_FOUND && fs.family == 0u);
    fx_unmap(&m);
    /* an unopened image refuses everything */
    {
        rs_image img;
        rs_sym s;
        rs_suspend sp;
        rs_image_init(&img);
        chk_rc("unopened lookup", rs_sym_lookup(&img, "alpha", &s), RS_E_TYPE);
        chk_rc("unopened conput", rs_conput_resolve(&img, orig, 0, &cp), RS_E_TYPE);
        chk_rc("unopened fsys", rs_fsys_resolve(&img, &fs), RS_E_TYPE);
        chk_rc("unopened suspend", rs_suspend_resolve(&img, 0, 0, &sp), RS_E_TYPE);
        chk_rc("unopened backup", rs_backup_resolve(&img, &s), RS_E_TYPE);
        chk_rc("no base", rs_elf_open(&img, RS_ET_DYN), RS_E_NO_BASE);
        chk_rc("bad type arg", rs_elf_open(&img, 1u), RS_E_ARG);
    }
}

/* ------------------------------------------------------------ /proc/self/maps */

static void maps_cases(void) {
    rs_image img;
    const char *path = "/usr/lib/libmpr.so";
    static const char *ok_lines[] = {
        "00008000-0000d000 r-xp 00000000 fc:0f 22000      /usr/bin/im.elf\n",
        "07144000-07d44000 r-xp 00000000 fc:0f 22411      /usr/lib/libmpr.so\n",
        "07d44000-07d4b000 ---p 00c00000 fc:0f 22411      /usr/lib/libmpr.so\n",
        "07d4b000-07d72000 rw-p 00bff000 fc:0f 22411      /usr/lib/libmpr.so",
        "07d72000-07e3e000 rw-p 00000000 00:00 0 \n",
        "07e3e000-07e40000 r-xp 00000000 fc:0f 22412      /usr/lib/libmpr.so.bak\n",
        "07e40000-07e41000 r--p 00000000 fc:0f 22413      /tmp/usr/lib/libmpr.so\n",
    };
    uint32_t i, rc = 0;
    rs_image_init(&img);
    for (i = 0; i < sizeof(ok_lines) / sizeof(ok_lines[0]); i++) {
        rc = rs_maps_line(&img, ok_lines[i], (uint32_t)strlen(ok_lines[i]), path);
        if (rc) break;
    }
    chk_rc("maps lines", rc, RS_OK);
    chk("maps two readable regions", img.nregions == 2u);
    chk("maps base", img.has_base && img.base == 0x07144000u);
    chk("maps r-x", img.region[0].addr == 0x07144000u && img.region[0].len == 0xc00000u &&
                        img.region[0].flags == (RS_R | RS_X) && img.region[0].off == 0);
    chk("maps rw-", img.region[1].addr == 0x07d4b000u && img.region[1].len == 0x27000u &&
                        img.region[1].flags == (RS_R | RS_W) && img.region[1].off == 0xbff000u);
    chk("maps mem is the address", img.region[0].mem == (const uint8_t *)(uintptr_t)0x07144000u);
    chk_rc("maps second base", rs_maps_line(&img, ok_lines[1], (uint32_t)strlen(ok_lines[1]), path), RS_E_MAPS_ORDER);
    {
        const char *l = "07f00000-07f01000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so";
        chk_rc("maps base twice", rs_maps_line(&img, l, (uint32_t)strlen(l), path), RS_E_MAPS_BASE_TWICE);
    }
    {
        static const char *bad[] = {
            "zz144000-07d44000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07144000_07d44000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07144000-07d44000 r-xp 0000000g fc:0f 22411 /usr/lib/libmpr.so",
            "07144000-07d44000 r-xp 00000000 fc0f 22411 /usr/lib/libmpr.so",
            "07144000-07d44000 r-xp 00000000 fc:0f x /usr/lib/libmpr.so",
            "107144000-07d44000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07d44000-07144000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07144000-07d44000 r-x",
        };
        static const uint32_t want[] = { RS_E_MAPS_LINE, RS_E_MAPS_LINE, RS_E_MAPS_LINE, RS_E_MAPS_LINE,
                                         RS_E_MAPS_LINE, RS_E_MAPS_LINE, RS_E_MAPS_LINE, RS_OK };
        for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
            char n[64];
            rs_image_init(&img);
            snprintf(n, sizeof(n), "maps bad line %u", i);
            chk_rc(n, rs_maps_line(&img, bad[i], (uint32_t)strlen(bad[i]), path), want[i]);
            chk(n, img.nregions == 0);
        }
    }
    {
        char l[96];
        rs_image_init(&img);
        rc = RS_OK;
        for (i = 0; i <= RS_MAX_REGIONS && !rc; i++) {
            snprintf(l, sizeof(l), "%08x-%08x r--p %08x fc:0f 1 /usr/lib/libmpr.so", 0x1000u * (i + 1u) * 2u,
                     0x1000u * (i + 1u) * 2u + 0x1000u, i * 0x1000u);
            rc = rs_maps_line(&img, l, (uint32_t)strlen(l), path);
        }
        chk_rc("maps full", rc, RS_E_MAPS_FULL);
    }
    {
        /* A code segment split by mprotect() (the capture hook's RWX page): one region again. */
        static const char *split[] = {
            "07144000-07a00000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07a00000-07a01000 rwxp 008bc000 fc:0f 22411 /usr/lib/libmpr.so",
            "07a01000-07d44000 r-xp 008bd000 fc:0f 22411 /usr/lib/libmpr.so",
            "07d44000-07d4b000 ---p 00c00000 fc:0f 22411 /usr/lib/libmpr.so",
            "07d4b000-07d4c000 r--p 00bff000 fc:0f 22411 /usr/lib/libmpr.so",
            "07d4c000-07d72000 rw-p 00c00000 fc:0f 22411 /usr/lib/libmpr.so",
        };
        rs_image_init(&img);
        rc = RS_OK;
        for (i = 0; i < sizeof(split) / sizeof(split[0]) && !rc; i++)
            rc = rs_maps_line(&img, split[i], (uint32_t)strlen(split[i]), path);
        chk_rc("maps split code lines", rc, RS_OK);
        chk("maps split code is one region", img.nregions == 3u && img.region[0].addr == 0x07144000u &&
                                             img.region[0].len == 0xc00000u && img.region[0].flags == (RS_R | RS_X));
        chk("maps data not joined, W kept", img.region[1].flags == RS_R && img.region[2].flags == (RS_R | RS_W) &&
                                            img.region[2].addr == 0x07d4c000u);
    }
    {
        /* Not one segment: another file offset after the code, or not executable. */
        static const char *apart[] = {
            "07144000-07a00000 r-xp 00000000 fc:0f 22411 /usr/lib/libmpr.so",
            "07a00000-07a01000 r-xp 00900000 fc:0f 22411 /usr/lib/libmpr.so",
        };
        rs_image_init(&img);
        rc = rs_maps_line(&img, apart[0], (uint32_t)strlen(apart[0]), path);
        if (!rc) rc = rs_maps_line(&img, apart[1], (uint32_t)strlen(apart[1]), path);
        chk("maps code at another file offset not joined", rc == RS_OK && img.nregions == 2u);
    }
    rs_image_init(&img);
    chk_rc("maps null path", rs_maps_line(&img, "x", 1, ""), RS_E_ARG);
    chk_rc("add region zero", rs_image_add_region(&img, 0x1000u, 0, RS_R, 0, (const uint8_t *)"x"), RS_E_ARG);
    chk_rc("add region wraps", rs_image_add_region(&img, 0xfffff000u, 0x2000u, RS_R, 0, (const uint8_t *)"x"), RS_E_ARG);
    chk_rc("add region unreadable", rs_image_add_region(&img, 0x1000u, 0x10u, RS_W, 0, (const uint8_t *)"x"), RS_E_ARG);
    /* the reason names */
    chk("reason names", !strcmp(rs_reason_name(RS_OK), "ok") && !strcmp(rs_reason_name(RS_E_SIG_TABLE), "sig_table") &&
                            !strcmp(rs_reason_name(RS_E_COUNT), "?"));
}

/* ------------------------------------------------------------ random corruption */

static uint32_t g_rng = 0x12345678u;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static uint32_t interesting(void) {
    static const uint32_t v[] = { 0u, 1u, 2u, 3u, 4u, 7u, 8u, 16u, 17u, 0x7fu, 0x80u, 0xffu, 0x100u, 0xfffu,
                                  0x1000u, 0x11000u, 0x30000000u, 0x30011000u, 0x7fffffffu, 0x80000000u,
                                  0xfffffff0u, 0xfffffffcu, 0xffffffffu, 0x6ffffef5u };
    return v[rnd() % (sizeof(v) / sizeof(v[0]))];
}

static uint32_t run_all(rs_image *img, int exec, uint32_t *ok_count) {
    uint32_t rc = rs_elf_open(img, exec ? RS_ET_EXEC : RS_ET_DYN), r2;
    uint8_t orig[12] = { 0 }, jump[12] = { 1 };
    if (rc) return rc;
    if (exec) {
        rs_suspend sp;
        r2 = rs_suspend_resolve(img, 0x40000000u, 0x40100000u, &sp);
    } else {
        rs_sym s;
        rs_conput cp;
        rs_fsys fs;
        uint32_t fnv, seen;
        r2 = rs_func(img, "alpha", 0, 2u, &s);
        (void)rs_sym_lookup(img, "kappa", &s);
        (void)rs_backup_resolve(img, &s);
        (void)rs_conput_resolve(img, orig, jump, &cp);
        (void)rs_fsys_resolve(img, &fs);
        (void)rs_masked_fnv(img, 0x800u, 304u, 0, orig, jump, 12u, &fnv, &seen);
        {
            uint32_t slot, plt, kind;
            (void)rs_got_slot(img, "close", &slot, &plt, &kind);
        }
    }
    if (!r2) (*ok_count)++;
    return r2;
}

static void fuzz_cases(uint32_t iterations) {
    uint32_t it, ok = 0, by_rc[RS_E_COUNT + 1u];
    memset(by_rc, 0, sizeof(by_rc));
    for (it = 0; it < iterations; it++) {
        fx f;
        fx_map m;
        uint32_t k, n = 1u + rnd() % 6u, exec = rnd() & 1u, rc;
        fx_build(&f, (int)exec, 1, (int)(rnd() & 1u));
        for (k = 0; k < n; k++) {
            uint32_t mode = rnd() % 4u, pos;
            /* aim at the header, program headers, tables and .dynamic most of the time */
            if (mode == 0) pos = rnd() % 0x100u;
            else if (mode == 1) pos = OFF_SYM + rnd() % (OFF_CODE - OFF_SYM);
            else if (mode == 2) pos = OFF_DYN + rnd() % 0x100u;
            else pos = rnd() % FX_FILE;
            pos &= ~3u;
            if (rnd() & 1u) put32(f.file + pos, interesting());
            else f.file[pos + (rnd() & 3u)] ^= (uint8_t)(1u << (rnd() & 7u));
        }
        fx_map_at(&m, &f, exec ? 0u : 0x30000000u, (int)(rnd() & 1u), FX_SEG1);
        rc = run_all(&m.img, (int)exec, &ok);
        by_rc[rc < RS_E_COUNT ? rc : RS_E_COUNT]++;
        fx_unmap(&m);
    }
    chk("fuzz completed without a fault", 1);
    printf("fuzz iterations=%u still_resolved=%u", iterations, ok);
    for (it = 0; it <= RS_E_COUNT; it++)
        if (by_rc[it]) printf(" %s=%u", it < RS_E_COUNT ? rs_reason_name(it) : "?", by_rc[it]);
    printf("\n");
}

static int selftest(uint32_t iterations) {
    positive_cases();
    exec_cases();
    corruption_cases();
    signature_cases();
    maps_cases();
    fuzz_cases(iterations);
    printf("checks=%u failures=%u\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

/* ------------------------------------------------------------ run: one query on a laid-out image */

typedef struct {
    uint32_t addr;
    uint8_t *buf;
    uint32_t len;
} run_region;

static uint8_t *read_file(const char *path, uint32_t *len) {
    FILE *fp = fopen(path, "rb");
    long n;
    uint8_t *b;
    if (!fp) return 0;
    if (fseek(fp, 0, SEEK_END) || (n = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET)) { fclose(fp); return 0; }
    b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, fp) != (size_t)n) { fclose(fp); free(b); return 0; }
    fclose(fp);
    *len = (uint32_t)n;
    return b;
}

static int parse_hex_bytes(const char *s, uint8_t *out, uint32_t n) {
    uint32_t i;
    if (strlen(s) != n * 2u) return 0;
    for (i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(s + i * 2u, "%2x", &v) != 1) return 0;
        out[i] = (uint8_t)v;
    }
    return 1;
}

/* Host byte at camera address a, or 0. */
static uint8_t *run_at(rs_image *img, uint32_t a) {
    uint32_t i;
    for (i = 0; i < img->nregions; i++)
        if (a >= img->region[i].addr && a - img->region[i].addr < img->region[i].len)
            return (uint8_t *)(uintptr_t)img->region[i].mem + (a - img->region[i].addr);
    return 0;
}

static void print_result(const char *kind, rs_image *img, uint32_t rc_open, uint32_t rc,
                         const rs_conput *cp, const rs_fsys *fs, const rs_suspend *sp, const rs_sym *sym) {
    uint32_t k;
    printf("{\"kind\": \"%s\", \"open\": \"%s\", \"rc\": \"%s\", \"base\": %u, \"bias\": %u, \"dyn_form\": %u",
           kind, rs_reason_name(rc_open), rs_reason_name(rc), img->base, img->bias, img->dyn_form);
    if (cp)
        printf(", \"site\": %u, \"size\": %u, \"site_state\": %u, \"literal_word\": %u, \"literal_form\": %u, "
               "\"literal_target\": %u, \"fnv\": %u, \"steps\": %u",
               cp->site, cp->size, cp->site_state, cp->literal_word, cp->literal_form, cp->literal_target, cp->fnv, cp->steps);
    if (fs) {
        printf(", \"family\": %u, \"fn\": %u, \"why\": \"%s\", \"addr\": [", fs->family, fs->fn, rs_reason_name(fs->why));
        for (k = 0; k < RS_FSYS_FNS; k++) printf("%s%u", k ? ", " : "", fs->addr[k]);
        printf("], \"sizes\": [");
        for (k = 0; k < RS_FSYS_FNS; k++) printf("%s%u", k ? ", " : "", fs->size[k]);
        printf("]");
    }
    if (sp)
        printf(", \"path\": %u, \"literal\": %u, \"ldr\": %u, \"open_slot\": %u, \"close_slot\": %u, \"write_slot\": %u, "
               "\"open_plt\": %u, \"close_plt\": %u, \"write_plt\": %u, \"open_state\": %u, \"close_state\": %u, \"step\": %u",
               sp->path, sp->literal, sp->ldr, sp->open_slot, sp->close_slot, sp->write_slot, sp->open_plt,
               sp->close_plt, sp->write_plt, sp->open_state, sp->close_state, sp->step);
    if (sym)
        printf(", \"value\": %u, \"size\": %u, \"info\": %u, \"steps\": %u, \"via_gnu\": %u",
               sym->value, sym->size, sym->info, sym->steps, sym->via_gnu);
    printf("}\n");
}

static uint32_t run_query(const char *kind, rs_image *img, const uint8_t *orig, const uint8_t *jump, int have_jump,
                          uint32_t libc_lo, uint32_t libc_hi, int print) {
    uint32_t rc_open, rc = RS_E_ARG;
    int exec = !strcmp(kind, "imelf");
    rs_conput cp;
    rs_fsys fs;
    rs_suspend sp;
    rs_sym sym;
    memset(&cp, 0, sizeof(cp));
    memset(&fs, 0, sizeof(fs));
    memset(&sp, 0, sizeof(sp));
    memset(&sym, 0, sizeof(sym));
    rc_open = rs_elf_open(img, exec ? RS_ET_EXEC : RS_ET_DYN);
    if (!rc_open) {
        if (!strcmp(kind, "mpr")) rc = rs_conput_resolve(img, orig, have_jump ? jump : 0, &cp);
        else if (!strcmp(kind, "fsys")) rc = rs_fsys_resolve(img, &fs);
        else if (exec) rc = rs_suspend_resolve(img, libc_lo, libc_hi, &sp);
        else if (!strcmp(kind, "backup")) rc = rs_backup_resolve(img, &sym);
    } else {
        rc = rc_open;
    }
    if (print)
        print_result(kind, img, rc_open, rc, !strcmp(kind, "mpr") ? &cp : 0, !strcmp(kind, "fsys") ? &fs : 0,
                     exec ? &sp : 0, !strcmp(kind, "backup") ? &sym : 0);
    return rc;
}

static int run_main(int argc, char **argv) {
    const char *kind = 0, *path = 0, *maps = 0;
    run_region regs[RS_MAX_REGIONS];
    uint32_t nregs = 0, i, libc_lo = 0, libc_hi = 0, fuzz = 0, seed = 1, maps_len = 0;
    uint8_t orig[12] = { 0 }, jump[12] = { 0 };
    int have_orig = 0, have_jump = 0;
    rs_image img;
    uint8_t *mtext;
    const char *sets[64];
    uint32_t nsets = 0;
    const char *xors[64];
    uint32_t nxors = 0;
    for (i = 2; i < (uint32_t)argc; i += 2u) {
        const char *a = argv[i], *v = i + 1u < (uint32_t)argc ? argv[i + 1u] : 0;
        if (!v) { fprintf(stderr, "missing value after %s\n", a); return 2; }
        if (!strcmp(a, "--kind")) kind = v;
        else if (!strcmp(a, "--path")) path = v;
        else if (!strcmp(a, "--maps")) maps = v;
        else if (!strcmp(a, "--region")) {
            unsigned long addr;
            char file[1024];
            if (nregs >= RS_MAX_REGIONS || sscanf(v, "%lx:%1023s", &addr, file) != 2) { fprintf(stderr, "bad --region\n"); return 2; }
            regs[nregs].addr = (uint32_t)addr;
            regs[nregs].buf = read_file(file, &regs[nregs].len);
            if (!regs[nregs].buf) { fprintf(stderr, "cannot read region file\n"); return 2; }
            nregs++;
        } else if (!strcmp(a, "--orig")) have_orig = parse_hex_bytes(v, orig, 12);
        else if (!strcmp(a, "--jump")) have_jump = parse_hex_bytes(v, jump, 12);
        else if (!strcmp(a, "--libc")) {
            unsigned long lo, hi;
            if (sscanf(v, "%lx:%lx", &lo, &hi) != 2) return 2;
            libc_lo = (uint32_t)lo;
            libc_hi = (uint32_t)hi;
        } else if (!strcmp(a, "--set") && nsets < 64u) sets[nsets++] = v;
        else if (!strcmp(a, "--xor") && nxors < 64u) xors[nxors++] = v;
        else if (!strcmp(a, "--fuzz")) fuzz = (uint32_t)strtoul(v, 0, 0);
        else if (!strcmp(a, "--seed")) seed = (uint32_t)strtoul(v, 0, 0);
        else { fprintf(stderr, "unknown option %s\n", a); return 2; }
    }
    if (!kind || !path || !maps) { fprintf(stderr, "--kind, --path and --maps are required\n"); return 2; }
    if (!strcmp(kind, "mpr") && !have_orig) { fprintf(stderr, "--orig is required for mpr\n"); return 2; }
    mtext = read_file(maps, &maps_len);
    if (!mtext) { fprintf(stderr, "cannot read maps\n"); return 2; }
    rs_image_init(&img);
    {
        uint32_t s = 0, e;
        for (e = 0; e <= maps_len; e++) {
            if (e == maps_len || mtext[e] == '\n') {
                if (e > s) {
                    uint32_t rc = rs_maps_line(&img, (const char *)mtext + s, e - s, path);
                    if (rc) { printf("{\"kind\": \"%s\", \"open\": \"%s\", \"rc\": \"%s\"}\n", kind, rs_reason_name(rc), rs_reason_name(rc)); return 0; }
                }
                s = e + 1u;
            }
        }
    }
    free(mtext);
    /* the bytes of each region from its file: same address, same length */
    for (i = 0; i < img.nregions; i++) {
        uint32_t k, found = 0;
        for (k = 0; k < nregs; k++)
            if (regs[k].addr == img.region[i].addr) {
                if (regs[k].len != img.region[i].len) { fprintf(stderr, "region length differs from maps\n"); return 2; }
                img.region[i].mem = regs[k].buf;
                found = 1;
            }
        if (!found) { fprintf(stderr, "no --region for a readable mapping\n"); return 2; }
    }
    for (i = 0; i < nsets; i++) {
        unsigned long a;
        char hex[256];
        uint8_t bytes[128];
        uint32_t n, k;
        if (sscanf(sets[i], "%lx:%255s", &a, hex) != 2 || (n = (uint32_t)strlen(hex) / 2u) > 128u ||
            !parse_hex_bytes(hex, bytes, n)) { fprintf(stderr, "bad --set\n"); return 2; }
        for (k = 0; k < n; k++) {
            uint8_t *p = run_at(&img, (uint32_t)a + k);
            if (!p) { fprintf(stderr, "--set outside the regions\n"); return 2; }
            *p = bytes[k];
        }
    }
    for (i = 0; i < nxors; i++) {
        unsigned long a, x;
        uint8_t *p;
        if (sscanf(xors[i], "%lx:%lx", &a, &x) != 2 || !(p = run_at(&img, (uint32_t)a))) { fprintf(stderr, "bad --xor\n"); return 2; }
        *p ^= (uint8_t)x;
    }
    if (!fuzz) {
        run_query(kind, &img, orig, jump, have_jump, libc_lo, libc_hi, 1);
    } else {
        /* corrupt 1 to 4 words of the header, program headers, .dynamic and the symbol
         * tables, query, put them back */
        uint32_t it, by_rc[RS_E_COUNT + 1u], ok = 0, lo_tab = 0, hi_tab = 0, dyn_a = 0;
        rs_image probe = img;
        memset(by_rc, 0, sizeof(by_rc));
        g_rng = seed ? seed : 1u;
        if (!rs_elf_open(&probe, !strcmp(kind, "imelf") ? RS_ET_EXEC : RS_ET_DYN)) {
            /* the hash table, .dynsym and the start of .dynstr, wherever the file puts them */
            uint32_t a1 = probe.gnu_hash ? probe.gnu_hash : probe.hash, a2 = probe.symtab, a3 = probe.strtab;
            lo_tab = a1 < a2 ? a1 : a2;
            hi_tab = (a1 > a2 ? a1 : a2) + 0x4000u;
            if (a3 + 0x1000u > hi_tab) hi_tab = a3 + 0x1000u;
            lo_tab += probe.bias;
            hi_tab += probe.bias;
            dyn_a = probe.bias + probe.dyn_vaddr;
        }
        for (it = 0; it < fuzz; it++) {
            uint32_t n = 1u + rnd() % 4u, k, rc;
            uint32_t at[4];
            uint8_t save[4][4];
            for (k = 0; k < n; k++) {
                uint32_t mode = rnd() % 4u, a;
                uint8_t *p;
                if (mode == 0) a = img.base + (rnd() % 0x200u);
                else if (mode == 1 && dyn_a) a = dyn_a + (rnd() % 0x150u);
                else if (mode == 2 && hi_tab > lo_tab) a = lo_tab + rnd() % (hi_tab - lo_tab);
                else a = img.base + (rnd() % 0x10000u);
                a &= ~3u;
                p = run_at(&img, a);
                if (!p || !run_at(&img, a + 3u)) { at[k] = 0; continue; }
                at[k] = a;
                memcpy(save[k], p, 4);
                if (rnd() & 1u) put32(p, interesting() + ((rnd() & 1u) ? img.base : 0u));
                else p[rnd() & 3u] ^= (uint8_t)(1u << (rnd() & 7u));
            }
            rc = run_query(kind, &img, orig, jump, have_jump, libc_lo, libc_hi, 0);
            if (!rc) ok++;
            by_rc[rc < RS_E_COUNT ? rc : RS_E_COUNT]++;
            for (k = n; k-- > 0;)
                if (at[k]) memcpy(run_at(&img, at[k]), save[k], 4);
        }
        printf("{\"kind\": \"%s\", \"fuzz\": %u, \"resolved\": %u, \"reasons\": {", kind, fuzz, ok);
        {
            int first = 1;
            for (it = 0; it <= RS_E_COUNT; it++)
                if (by_rc[it]) {
                    printf("%s\"%s\": %u", first ? "" : ", ", it < RS_E_COUNT ? rs_reason_name(it) : "?", by_rc[it]);
                    first = 0;
                }
        }
        printf("}}\n");
    }
    for (i = 0; i < nregs; i++) free(regs[i].buf);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "selftest"))
        return selftest(argc >= 3 ? (uint32_t)strtoul(argv[2], 0, 0) : 20000u);
    if (argc >= 2 && !strcmp(argv[1], "run")) return run_main(argc, argv);
    fprintf(stderr, "usage: %s selftest [ITERATIONS] | run --kind K --path P --maps FILE --region ADDR:FILE...\n", argv[0]);
    return 2;
}
