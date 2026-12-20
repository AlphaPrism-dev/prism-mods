/* WiFiSync resolver: see wifisync_resolver.h and mods/wifisync/README.md, "Resolver".
 *
 * Every byte this file reads goes through span(): the camera address range must lie in
 * one readable mapping of the file (from /proc/self/maps, or a test buffer). Counts read
 * from the file are capped before any multiplication, and every sum is checked for
 * wrap-around, so a malformed table can only make a lookup refuse.
 *
 * Freestanding on purpose: no libc call, no division by a variable (rs_umod), no switch
 * that could become a TBB/TBH table, no pointer in a static initialiser. */
#include "wifisync_resolver.h"
#include "wifisync_resolver_sigs.h"

#define RS_MAX_CHAIN   4096u      /* hash chain entries looked at for one name */
#define RS_MAX_DYN     512u       /* .dynamic entries */
#define RS_MAX_RELS    65536u     /* relocations of one table */
#define RS_MAX_BUCKETS 0x100000u  /* hash buckets, bloom words, nchain */

#define DT_NULL      0u
#define DT_PLTRELSZ  2u
#define DT_HASH      4u
#define DT_STRTAB    5u
#define DT_SYMTAB    6u
#define DT_RELA      7u
#define DT_STRSZ     10u
#define DT_SYMENT    11u
#define DT_REL       17u
#define DT_RELSZ     18u
#define DT_RELENT    19u
#define DT_PLTREL    20u
#define DT_TEXTREL   22u
#define DT_JMPREL    23u
#define DT_FLAGS     30u
#define DT_GNU_HASH  0x6ffffef5u
#define DF_TEXTREL   4u

#define PT_LOAD       1u
#define PT_DYNAMIC    2u
#define PT_GNU_RELRO  0x6474e552u
#define PF_X 1u
#define PF_W 2u

#define STB_GLOBAL 1u
#define STT_FUNC   2u
#define R_ARM_GLOB_DAT  21u
#define R_ARM_JUMP_SLOT 22u

/* ------------------------------------------------------------ small helpers */

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* a mod b for b in [1, 2^31): no __aeabi_uidivmod on the camera. */
static uint32_t rs_umod(uint32_t a, uint32_t b) {
    uint32_t r = 0;
    int i;
    for (i = 31; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1u);
        if (r >= b) r -= b;
    }
    return r;
}

static uint32_t name_len(const char *s, uint32_t cap) {
    uint32_t n = 0;
    while (n < cap && s[n]) n++;
    return n;
}

uint32_t rs_fnv1a(const uint8_t *p, uint32_t n) {
    uint32_t h = 2166136261u, i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

uint32_t rs_gnu_hash(const char *name) {
    uint32_t h = 5381u;
    const uint8_t *s = (const uint8_t *)name;
    while (*s) h = h * 33u + *s++;
    return h;
}

uint32_t rs_sysv_hash(const char *name) {
    uint32_t h = 0, g;
    const uint8_t *s = (const uint8_t *)name;
    while (*s) {
        h = (h << 4) + *s++;
        g = h & 0xf0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

/* The region holding [a, a + n), n >= 1, or 0. */
static const rs_region *region_of(const rs_image *img, uint32_t a, uint32_t n) {
    uint32_t i;
    if (n == 0) return 0;
    for (i = 0; i < img->nregions && i < RS_MAX_REGIONS; i++) {
        const rs_region *r = &img->region[i];
        if (a >= r->addr && n <= r->len && a - r->addr <= r->len - n) return r;
    }
    return 0;
}

/* Bytes [a, a + n) of camera memory, or 0 when they are not all in one readable mapping. */
static const uint8_t *span(const rs_image *img, uint32_t a, uint32_t n) {
    const rs_region *r = region_of(img, a, n);
    return r ? r->mem + (a - r->addr) : 0;
}

/* Camera address of virtual address va; 0 with *ok = 0 when bias + va wraps. */
static uint32_t va2a(const rs_image *img, uint32_t va, int *ok) {
    uint32_t a = img->bias + va;
    *ok = a >= img->bias;
    return a;
}

static const uint8_t *vspan(const rs_image *img, uint32_t va, uint32_t n) {
    int ok;
    uint32_t a = va2a(img, va, &ok);
    return ok ? span(img, a, n) : 0;
}

static uint32_t vread32(const rs_image *img, uint32_t va, uint32_t *v) {
    const uint8_t *p = vspan(img, va, 4);
    if (!p) return RS_E_BOUNDS;
    *v = le32(p);
    return RS_OK;
}

/* va + k * size without wrap-around; 0 with *ok = 0 otherwise. */
static uint32_t va_index(uint32_t va, uint32_t k, uint32_t size, int *ok) {
    uint32_t off;
    if (k > 0x0FFFFFFFu / size) { *ok = 0; return 0; }
    off = k * size;
    *ok = va + off >= va;
    return va + off;
}

/* 1 when va lies in a PT_LOAD's memory image. */
static int in_load(const rs_image *img, uint32_t va) {
    uint32_t i;
    for (i = 0; i < img->nload; i++)
        if (va >= img->load[i].vaddr && va - img->load[i].vaddr < img->load[i].memsz) return 1;
    return 0;
}

/* ------------------------------------------------------------ building an image */

void rs_image_init(rs_image *img) {
    uint8_t *p = (uint8_t *)img;
    uint32_t i;
    if (!img) return;
    for (i = 0; i < (uint32_t)sizeof(*img); i++) p[i] = 0;
}

uint32_t rs_image_add_region(rs_image *img, uint32_t addr, uint32_t len, uint32_t flags,
                             uint32_t file_off, const uint8_t *mem) {
    rs_region *r;
    if (!img || !mem || !len || addr + len < addr || !(flags & RS_R)) return RS_E_ARG;
    if (img->nregions) {
        rs_region *prev = &img->region[img->nregions - 1u];
        if (addr < prev->addr + prev->len) return RS_E_MAPS_ORDER;
        /* One code segment that mprotect() split: the next address, the next file offset and
         * the next bytes, both executable. The mod's own capture-hook write leaves a page of
         * libmpr.so RWX (the next ON sees r-x, rwx, r-x lines); Mod Loader v2's writes do the
         * same. Kept as one region, so that a PT_LOAD or a function across the split is still
         * in one mapping; W only when both had it. Data mappings (not executable) are never
         * joined: a GOT keeps its own writable mapping. */
        if ((flags & RS_X) && (prev->flags & RS_X) && file_off != 0 && addr == prev->addr + prev->len &&
            file_off == prev->off + prev->len && mem == prev->mem + prev->len) {
            prev->len += len;
            prev->flags &= flags & (RS_R | RS_W | RS_X);
            return RS_OK;
        }
    }
    if (img->nregions >= RS_MAX_REGIONS) return RS_E_MAPS_FULL;
    if (file_off == 0) {
        if (img->has_base) return RS_E_MAPS_BASE_TWICE;
        img->base = addr;
        img->has_base = 1;
    }
    r = &img->region[img->nregions++];
    r->addr = addr;
    r->len = len;
    r->flags = flags & (RS_R | RS_W | RS_X);
    r->off = file_off;
    r->mem = mem;
    return RS_OK;
}

/* Parse up to 8 hex digits at line[*i]; 0 digits or more than 8 fail. */
static int maps_hex(const char *line, uint32_t len, uint32_t *i, uint32_t *v) {
    uint32_t n = 0, x = 0;
    while (*i < len) {
        char c = line[*i];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else break;
        if (++n > 8u) return 0;
        x = (x << 4) | d;
        (*i)++;
    }
    *v = x;
    return n > 0;
}

static int maps_char(const char *line, uint32_t len, uint32_t *i, char c) {
    if (*i >= len || line[*i] != c) return 0;
    (*i)++;
    return 1;
}

/* 1 when line[from, len) is exactly path. */
static int maps_path_is(const char *line, uint32_t from, uint32_t len, const char *path) {
    uint32_t k = 0;
    while (from + k < len && path[k] && line[from + k] == path[k]) k++;
    return from + k == len && path[k] == 0;
}

/* 1 when the line ends with " " + path (what a line of that file looks like even if
 * the rest does not parse). */
static int maps_ends_with_path(const char *line, uint32_t len, const char *path) {
    uint32_t pl = name_len(path, 4096u);
    if (pl == 0 || len < pl + 1u) return 0;
    return line[len - pl - 1u] == ' ' && maps_path_is(line, len - pl, len, path);
}

/* The fields before the path: "lo-hi perm offset major:minor inode   "; 1 when they all
 * parse, with *path_at where the path starts. */
static int maps_fields(const char *line, uint32_t len, uint32_t *lo, uint32_t *hi, char *perm, uint32_t *off,
                       uint32_t *path_at) {
    uint32_t i = 0, dev, inode_digits = 0, k;
    if (!maps_hex(line, len, &i, lo) || !maps_char(line, len, &i, '-') || !maps_hex(line, len, &i, hi) ||
        !maps_char(line, len, &i, ' ') || i + 4u > len)
        return 0;
    for (k = 0; k < 4u; k++) perm[k] = line[i++];
    if (!maps_char(line, len, &i, ' ') || !maps_hex(line, len, &i, off) || !maps_char(line, len, &i, ' ') ||
        !maps_hex(line, len, &i, &dev) || !maps_char(line, len, &i, ':') || !maps_hex(line, len, &i, &dev) ||
        !maps_char(line, len, &i, ' '))
        return 0;
    while (i < len && line[i] >= '0' && line[i] <= '9') { i++; inode_digits++; }
    while (i < len && line[i] == ' ') i++;
    *path_at = i;
    return inode_digits > 0;
}

uint32_t rs_maps_line(rs_image *img, const char *line, uint32_t len, const char *path) {
    uint32_t lo, hi, off, path_at, flags;
    char perm[4];
    if (!img || !line || !path || !path[0]) return RS_E_ARG;
    while (len && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) len--;
    if (!maps_fields(line, len, &lo, &hi, perm, &off, &path_at))
        return maps_ends_with_path(line, len, path) ? RS_E_MAPS_LINE : RS_OK;
    if (!maps_path_is(line, path_at, len, path)) return RS_OK;   /* another file, or anonymous */
    if (hi <= lo) return RS_E_MAPS_LINE;
    if (perm[0] != 'r') return RS_OK;                           /* the ---p gap between segments */
    flags = RS_R | (perm[1] == 'w' ? RS_W : 0u) | (perm[2] == 'x' ? RS_X : 0u);
    return rs_image_add_region(img, lo, hi - lo, flags, off, (const uint8_t *)(uintptr_t)lo);
}

/* ------------------------------------------------------------ ELF header and .dynamic */

#define TAG_GNU_HASH 0u
#define TAG_HASH     1u
#define TAG_SYMTAB   2u
#define TAG_STRTAB   3u
#define TAG_JMPREL   4u
#define TAG_REL      5u
#define TAG_PTRS     6u   /* the d_ptr tags above, the ones glibc relocates that we use */
#define TAG_STRSZ    6u
#define TAG_SYMENT   7u
#define TAG_PLTRELSZ 8u
#define TAG_PLTREL   9u
#define TAG_RELSZ    10u
#define TAG_RELENT   11u
#define TAG_N        12u

/* The tags in TAG_* order. A loop over this table, not an if-chain: GCC turns a chain of
 * equality tests into a TBH jump table, which the mod's packaging forbids. */
static const uint32_t rs_tags[TAG_N] = {
    DT_GNU_HASH, DT_HASH, DT_SYMTAB, DT_STRTAB, DT_JMPREL, DT_REL,
    DT_STRSZ, DT_SYMENT, DT_PLTRELSZ, DT_PLTREL, DT_RELSZ, DT_RELENT,
};

static uint32_t tag_slot(uint32_t tag) {
    uint32_t k;
    for (k = 0; k < TAG_N; k++)
        if (rs_tags[k] == tag) return k;
    return TAG_N;
}

static uint32_t read_phdrs(rs_image *img, const uint8_t *h, uint32_t *dyn_memsz) {
    uint32_t phoff = le32(h + 28), phentsize = le16(h + 42), phnum = le16(h + 44);
    uint32_t i, ndyn = 0, a;
    const rs_region *r;
    const uint8_t *ph;
    if (phentsize != 32u || phnum == 0 || phnum > 32u) return RS_E_PHDR;
    a = img->base + phoff;
    if (a < img->base) return RS_E_PHDR;
    r = region_of(img, a, phnum * 32u);
    if (!r || r->addr != img->base || r->off != 0) return RS_E_PHDR;   /* file offset phoff, in the base mapping */
    ph = r->mem + (a - r->addr);
    for (i = 0; i < phnum; i++) {
        const uint8_t *p = ph + i * 32u;
        uint32_t type = le32(p), off = le32(p + 4), vaddr = le32(p + 8);
        uint32_t filesz = le32(p + 16), memsz = le32(p + 20), flags = le32(p + 24);
        if (type == PT_LOAD) {
            rs_load *l;
            if (img->nload >= RS_MAX_LOADS) return RS_E_LOAD;
            if (filesz > memsz || !memsz || vaddr + memsz < vaddr) return RS_E_LOAD;
            if (img->nload) {
                const rs_load *prev = &img->load[img->nload - 1u];
                if (vaddr < prev->vaddr + prev->memsz) return RS_E_LOAD;   /* ascending, not overlapping */
            } else if (off != 0) {
                return RS_E_LOAD;                                          /* the base maps file offset 0 */
            }
            l = &img->load[img->nload++];
            l->vaddr = vaddr;
            l->filesz = filesz;
            l->memsz = memsz;
            l->flags = flags;
        } else if (type == PT_DYNAMIC) {
            if (++ndyn > 1u) return RS_E_DYNAMIC;
            img->dyn_vaddr = vaddr;
            *dyn_memsz = filesz;
        } else if (type == PT_GNU_RELRO) {
            if (vaddr + memsz < vaddr) return RS_E_PHDR;
            img->relro_lo = vaddr;
            img->relro_hi = vaddr + memsz;
        }
    }
    if (!img->nload) return RS_E_LOAD;
    if (ndyn != 1u) return RS_E_DYNAMIC;
    return RS_OK;
}

/* Is the whole of [va, va + n) inside one PT_LOAD's file bytes? */
static int in_load_file(const rs_image *img, uint32_t va, uint32_t n) {
    uint32_t i;
    for (i = 0; i < img->nload; i++) {
        const rs_load *l = &img->load[i];
        if (va >= l->vaddr && n <= l->filesz && va - l->vaddr <= l->filesz - n) return 1;
    }
    return 0;
}

/* Decide the d_ptr form and turn every pointer tag into a virtual address. */
static uint32_t dyn_form(rs_image *img, uint32_t *val, const uint32_t *seen) {
    uint32_t k, file_ok = 1, reloc_ok = 1, any_neither = 0;
    if (img->bias == 0) {
        img->dyn_form = RS_DYN_SAME;
        return RS_OK;
    }
    for (k = 0; k < TAG_PTRS; k++) {
        uint32_t v = val[k], f, r;
        if (!seen[k]) continue;
        f = (uint32_t)in_load(img, v);
        r = v >= img->bias && in_load(img, v - img->bias);
        if (!f) file_ok = 0;
        if (!r) reloc_ok = 0;
        if (!f && !r) any_neither = 1;
    }
    if (any_neither) return RS_E_DYN_PTR;
    if (file_ok && reloc_ok) return RS_E_DYN_FORM;   /* both readings fit: refuse to choose */
    if (file_ok) {
        img->dyn_form = RS_DYN_FILE;
        return RS_OK;
    }
    if (!reloc_ok) return RS_E_DYN_FORM;              /* some tags as in the file, others relocated */
    img->dyn_form = RS_DYN_RELOCATED;
    for (k = 0; k < TAG_PTRS; k++)
        if (seen[k]) val[k] -= img->bias;
    return RS_OK;
}

uint32_t rs_elf_open(rs_image *img, uint32_t want_type) {
    const uint8_t *h;
    uint32_t rc, dyn_size = 0, i, n, first_page;
    uint32_t val[TAG_N], seen[TAG_N];
    if (!img || (want_type != RS_ET_DYN && want_type != RS_ET_EXEC)) return RS_E_ARG;
    img->type = 0;
    img->nload = 0;
    img->relro_lo = img->relro_hi = 0;
    img->dyn_form = 0;
    img->textrel = 0;
    if (!img->has_base) return RS_E_NO_BASE;
    h = span(img, img->base, 52u);
    if (!h) return RS_E_BOUNDS;
    if (h[0] != 0x7fu || h[1] != 'E' || h[2] != 'L' || h[3] != 'F') return RS_E_MAGIC;
    if (h[4] != 1u) return RS_E_CLASS;
    if (h[5] != 1u) return RS_E_DATA;
    if (h[6] != 1u || le32(h + 20) != 1u) return RS_E_VERSION;
    if (le16(h + 18) != 40u) return RS_E_MACHINE;
    if (le16(h + 16) != want_type) return RS_E_TYPE;
    rc = read_phdrs(img, h, &dyn_size);
    if (rc) return rc;
    first_page = img->load[0].vaddr & ~0xFFFu;
    if (img->base < first_page) return RS_E_LOAD;
    img->bias = img->base - first_page;
    if (want_type == RS_ET_EXEC && img->bias != 0) return RS_E_LOAD;   /* an executable is not moved */
    for (i = 0; i < img->nload; i++)                 /* the mappings hold every segment's file bytes */
        if (img->load[i].filesz && !vspan(img, img->load[i].vaddr, img->load[i].filesz)) return RS_E_LOAD;
    if (!dyn_size || !in_load_file(img, img->dyn_vaddr, dyn_size)) return RS_E_DYNAMIC;

    for (i = 0; i < TAG_N; i++) val[i] = seen[i] = 0;
    n = dyn_size / 8u;
    if (n > RS_MAX_DYN) n = RS_MAX_DYN;
    for (i = 0; i < n; i++) {
        const uint8_t *e = vspan(img, img->dyn_vaddr + i * 8u, 8u);
        uint32_t tag, v, slot;
        if (!e) return RS_E_BOUNDS;
        tag = le32(e);
        v = le32(e + 4);
        if (tag == DT_NULL) break;
        if (tag == DT_TEXTREL || (tag == DT_FLAGS && (v & DF_TEXTREL))) img->textrel = 1;
        if (tag == DT_RELA) return RS_E_RELTAB;                    /* ARM uses REL; anything else is a doubt */
        slot = tag_slot(tag);
        if (slot == TAG_N) continue;
        if (seen[slot]) return RS_E_DYN_DUP;
        seen[slot] = 1;
        val[slot] = v;
    }
    if (i == n) return RS_E_DYN_UNTERMINATED;
    rc = dyn_form(img, val, seen);
    if (rc) return rc;
    if (!seen[TAG_SYMTAB] || !seen[TAG_STRTAB] || !seen[TAG_STRSZ] || !val[TAG_STRSZ]) return RS_E_NO_SYMTAB;
    if (!seen[TAG_SYMENT] || val[TAG_SYMENT] != 16u) return RS_E_SYMENT;
    if (!vspan(img, val[TAG_STRTAB], val[TAG_STRSZ])) return RS_E_BOUNDS;
    if (!seen[TAG_GNU_HASH] && !seen[TAG_HASH]) return RS_E_NO_HASH;
    if (seen[TAG_JMPREL] && (!seen[TAG_PLTRELSZ] || !seen[TAG_PLTREL] || val[TAG_PLTREL] != DT_REL ||
                             (val[TAG_PLTRELSZ] & 7u)))
        return RS_E_RELTAB;
    if (seen[TAG_REL] && (!seen[TAG_RELSZ] || !seen[TAG_RELENT] || val[TAG_RELENT] != 8u || (val[TAG_RELSZ] & 7u)))
        return RS_E_RELTAB;
    img->symtab = val[TAG_SYMTAB];
    img->strtab = val[TAG_STRTAB];
    img->strsz = val[TAG_STRSZ];
    img->gnu_hash = seen[TAG_GNU_HASH] ? val[TAG_GNU_HASH] : 0u;
    img->hash = seen[TAG_HASH] ? val[TAG_HASH] : 0u;
    img->jmprel = seen[TAG_JMPREL] ? val[TAG_JMPREL] : 0u;
    img->pltrelsz = seen[TAG_JMPREL] ? val[TAG_PLTRELSZ] : 0u;
    img->rel = seen[TAG_REL] ? val[TAG_REL] : 0u;
    img->relsz = seen[TAG_REL] ? val[TAG_RELSZ] : 0u;
    if ((seen[TAG_GNU_HASH] && !img->gnu_hash) || (seen[TAG_HASH] && !img->hash)) return RS_E_NO_HASH;
    img->type = want_type;
    return RS_OK;
}

/* ------------------------------------------------------------ symbols */

static uint32_t sym_read(const rs_image *img, uint32_t idx, rs_sym *s) {
    int ok;
    uint32_t va = va_index(img->symtab, idx, 16u, &ok);
    const uint8_t *p = ok ? vspan(img, va, 16u) : 0;
    if (!p) return RS_E_BOUNDS;
    s->index = idx;
    s->value = le32(p + 4);
    s->size = le32(p + 8);
    s->info = p[12];
    s->other = p[13];
    s->shndx = le16(p + 14);
    return RS_OK;
}

/* *eq = 1 when the .dynstr name at st_name is exactly `name`. */
static uint32_t sym_name_is(const rs_image *img, uint32_t st_name, const char *name, int *eq) {
    const uint8_t *str = vspan(img, img->strtab, img->strsz);   /* checked readable at open */
    uint32_t i;
    *eq = 0;
    if (!str) return RS_E_BOUNDS;
    if (st_name >= img->strsz) return RS_E_STRING;
    for (i = 0; st_name + i < img->strsz; i++) {
        uint8_t c = str[st_name + i];
        if (c != (uint8_t)name[i]) return RS_OK;
        if (!c) { *eq = 1; return RS_OK; }
    }
    return RS_E_STRING;                                        /* runs past DT_STRSZ without a NUL */
}

static uint32_t st_name_of(const rs_image *img, uint32_t idx, uint32_t *st_name) {
    int ok;
    uint32_t va = va_index(img->symtab, idx, 16u, &ok);
    return ok ? vread32(img, va, st_name) : RS_E_BOUNDS;
}

/* Looks at symbol idx: *hit 1 defined match, 2 undefined match, 0 none. */
static uint32_t sym_match(const rs_image *img, uint32_t idx, const char *name, rs_sym *s, int *hit) {
    uint32_t rc, st_name;
    int eq;
    *hit = 0;
    rc = st_name_of(img, idx, &st_name);
    if (rc) return rc;
    rc = sym_name_is(img, st_name, name, &eq);
    if (rc || !eq) return rc;
    rc = sym_read(img, idx, s);
    if (rc) return rc;
    *hit = s->shndx ? 1 : 2;
    return RS_OK;
}

static uint32_t gnu_lookup(const rs_image *img, const char *name, rs_sym *out) {
    uint32_t h = rs_gnu_hash(name), nb, symoff, nbloom, shift, bloom, buckets, chain, word, mask, idx;
    uint32_t steps = 0, found = 0, undef = 0, rc;
    const uint8_t *p = vspan(img, img->gnu_hash, 16u);
    int ok;
    rs_sym s;
    if (!p) return RS_E_BOUNDS;
    nb = le32(p);
    symoff = le32(p + 4);
    nbloom = le32(p + 8);
    shift = le32(p + 12);
    if (!nb || nb > RS_MAX_BUCKETS || !nbloom || nbloom > RS_MAX_BUCKETS || (nbloom & (nbloom - 1u)) || shift >= 32u)
        return RS_E_GNU_HASH;
    bloom = img->gnu_hash + 16u;
    buckets = va_index(bloom, nbloom, 4u, &ok);
    if (!ok || bloom < img->gnu_hash) return RS_E_GNU_HASH;
    chain = va_index(buckets, nb, 4u, &ok);
    if (!ok || !vspan(img, bloom, chain - bloom)) return RS_E_BOUNDS;
    rc = vread32(img, bloom + ((h >> 5) & (nbloom - 1u)) * 4u, &word);
    if (rc) return rc;
    mask = (1u << (h & 31u)) | (1u << ((h >> shift) & 31u));
    out->steps = 0;
    out->via_gnu = 1;
    if ((word & mask) != mask) return RS_E_NOT_FOUND;
    rc = vread32(img, buckets + rs_umod(h, nb) * 4u, &idx);
    if (rc) return rc;
    if (idx == 0) return RS_E_NOT_FOUND;
    if (idx < symoff) return RS_E_CHAIN;
    for (;;) {
        uint32_t cv, at;
        int hit;
        if (steps >= RS_MAX_CHAIN) return RS_E_CHAIN;
        at = va_index(chain, idx - symoff, 4u, &ok);
        if (!ok) return RS_E_CHAIN;
        rc = vread32(img, at, &cv);
        if (rc) return rc;
        steps++;
        if ((cv | 1u) == (h | 1u)) {
            rc = sym_match(img, idx, name, &s, &hit);
            if (rc) return rc;
            if (hit == 1) {
                if (found) return RS_E_DUPLICATE;
                found = 1;
                *out = s;
                out->steps = steps;
                out->via_gnu = 1;
            } else if (hit == 2) {
                undef = 1;
            }
        }
        if (cv & 1u) break;
        if (++idx == 0) return RS_E_CHAIN;
    }
    if (found) return RS_OK;
    return undef ? RS_E_SYM_UNDEF : RS_E_NOT_FOUND;
}

static uint32_t sysv_lookup(const rs_image *img, const char *name, rs_sym *out) {
    uint32_t h = rs_sysv_hash(name), nbucket, nchain, buckets, chains, idx, rc, steps = 0, found = 0, undef = 0;
    const uint8_t *p = vspan(img, img->hash, 8u);
    int ok;
    rs_sym s;
    if (!p) return RS_E_BOUNDS;
    nbucket = le32(p);
    nchain = le32(p + 4);
    if (!nbucket || nbucket > RS_MAX_BUCKETS || !nchain || nchain > RS_MAX_BUCKETS) return RS_E_HASH;
    buckets = img->hash + 8u;
    if (buckets < img->hash) return RS_E_HASH;
    chains = va_index(buckets, nbucket, 4u, &ok);
    if (!ok) return RS_E_HASH;
    (void)va_index(chains, nchain, 4u, &ok);
    if (!ok) return RS_E_HASH;
    if (!vspan(img, buckets, (nbucket + nchain) * 4u)) return RS_E_BOUNDS;
    out->steps = 0;
    out->via_gnu = 0;
    rc = vread32(img, buckets + rs_umod(h, nbucket) * 4u, &idx);
    if (rc) return rc;
    while (idx != 0) {
        int hit;
        if (idx >= nchain) return RS_E_CHAIN;
        if (++steps > nchain || steps > RS_MAX_CHAIN) return RS_E_CHAIN;   /* a loop */
        rc = sym_match(img, idx, name, &s, &hit);
        if (rc) return rc;
        if (hit == 1) {
            if (found) return RS_E_DUPLICATE;
            found = 1;
            *out = s;
            out->steps = steps;
            out->via_gnu = 0;
        } else if (hit == 2) {
            undef = 1;
        }
        rc = vread32(img, chains + idx * 4u, &idx);
        if (rc) return rc;
    }
    if (found) return RS_OK;
    return undef ? RS_E_SYM_UNDEF : RS_E_NOT_FOUND;
}

uint32_t rs_sym_lookup(const rs_image *img, const char *name, rs_sym *out) {
    if (!out) return RS_E_ARG;
    out->value = out->size = out->info = out->other = out->shndx = out->index = 0;
    out->steps = out->via_gnu = 0;
    if (!img || !name || !name[0]) return RS_E_ARG;
    if (!img->type) return RS_E_TYPE;
    if (img->gnu_hash) return gnu_lookup(img, name, out);
    if (img->hash) return sysv_lookup(img, name, out);
    return RS_E_NO_HASH;
}

uint32_t rs_func(const rs_image *img, const char *name, uint32_t want_size, uint32_t align, rs_sym *out) {
    uint32_t rc, addr, a, n;
    int ok;
    const rs_region *r;
    rc = rs_sym_lookup(img, name, out);
    if (!rc && align != 2u && align != 4u) rc = RS_E_ARG;
    if (rc) return rc;
    if ((out->info >> 4) != STB_GLOBAL) return RS_E_SYM_BIND;
    if ((out->info & 0xFu) != STT_FUNC) return RS_E_SYM_TYPE;
    if (want_size && out->size != want_size) return RS_E_SYM_SIZE;
    if (!(out->value & 1u)) return RS_E_SYM_THUMB;
    addr = out->value & ~1u;
    if (addr & (align - 1u)) return RS_E_SYM_ALIGN;
    n = out->size ? out->size : 2u;
    a = va2a(img, addr, &ok);
    r = ok ? region_of(img, a, n) : 0;
    if (!r || !(r->flags & RS_X) || !in_load_file(img, addr, n)) return RS_E_SYM_EXEC;
    return RS_OK;
}

/* ------------------------------------------------------------ imports */

/* Every relocation of type `type` in DT_JMPREL and DT_REL whose symbol is `name`. */
static uint32_t rel_scan(const rs_image *img, const char *name, uint32_t type, uint32_t *count,
                         uint32_t *slot, rs_sym *sym) {
    uint32_t t, rc;
    *count = 0;
    for (t = 0; t < 2u; t++) {
        uint32_t tab = t ? img->rel : img->jmprel, sz = t ? img->relsz : img->pltrelsz, n, i;
        const uint8_t *rels;
        if (!tab) continue;
        n = sz / 8u;
        if (!n) continue;
        if (n > RS_MAX_RELS) return RS_E_RELTAB;
        rels = vspan(img, tab, n * 8u);
        if (!rels) return RS_E_BOUNDS;
        for (i = 0; i < n; i++) {
            const uint8_t *e = rels + i * 8u;
            uint32_t info, idx, st_name;
            int eq;
            info = le32(e + 4);
            idx = info >> 8;
            if ((info & 0xFFu) != type || !idx) continue;
            rc = st_name_of(img, idx, &st_name);
            if (rc) return rc;
            rc = sym_name_is(img, st_name, name, &eq);
            if (rc) return rc;
            if (!eq) continue;
            if (++*count == 1u) {
                *slot = le32(e);
                rc = sym_read(img, idx, sym);
                if (rc) return rc;
            }
        }
    }
    return RS_OK;
}

uint32_t rs_got_slot(const rs_image *img, const char *name, uint32_t *slot, uint32_t *plt, uint32_t *kind) {
    uint32_t rc, count, s = 0, k = R_ARM_JUMP_SLOT, a;
    int ok;
    rs_sym sym;
    const rs_region *r;
    if (!img || !name || !name[0] || !slot || !plt || !kind) return RS_E_ARG;
    if (!img->type) return RS_E_TYPE;
    rc = rel_scan(img, name, R_ARM_JUMP_SLOT, &count, &s, &sym);
    if (rc) return rc;
    if (!count) {
        k = R_ARM_GLOB_DAT;
        rc = rel_scan(img, name, R_ARM_GLOB_DAT, &count, &s, &sym);
        if (rc) return rc;
    }
    if (!count) return RS_E_NO_IMPORT;
    if (count > 1u) return RS_E_IMPORT_TWICE;
    if (sym.shndx != 0 || (sym.info & 0xFu) != STT_FUNC) return RS_E_IMPORT_DEFINED;
    a = va2a(img, s, &ok);
    r = ok ? region_of(img, a, 4u) : 0;
    if (!r) return RS_E_BOUNDS;
    if (!(r->flags & RS_W) || (s >= img->relro_lo && s < img->relro_hi)) return RS_E_GOT_RO;
    *slot = s;
    *plt = sym.value;
    *kind = k;
    return RS_OK;
}

uint32_t rs_got_word(const rs_image *img, uint32_t slot, uint32_t lib_lo, uint32_t lib_hi,
                     uint32_t *word, uint32_t *state) {
    uint32_t rc, w;
    const rs_region *r;
    if (!img || !word || !state) return RS_E_ARG;
    rc = vread32(img, slot, &w);
    if (rc) return rc;
    *word = w;
    r = region_of(img, w & ~1u, 2u);
    if (r && (r->flags & RS_X)) {
        *state = RS_GOT_LAZY;
        return RS_OK;
    }
    if (lib_lo < lib_hi && w >= lib_lo && w < lib_hi) {
        *state = RS_GOT_BOUND;
        return RS_OK;
    }
    return RS_E_GOT_WORD;
}

/* ------------------------------------------------------------ strings and references */

uint32_t rs_find_string(const rs_image *img, const uint8_t *s, uint32_t len, uint32_t *vaddr) {
    uint32_t i, count = 0, at = 0;
    if (!img || !s || !len || !vaddr) return RS_E_ARG;
    if (!img->type) return RS_E_TYPE;
    for (i = 0; i < img->nload; i++) {
        const rs_load *l = &img->load[i];
        const uint8_t *p;
        uint32_t k;
        if (l->flags & PF_W) continue;
        if (l->filesz < len) continue;
        p = vspan(img, l->vaddr, l->filesz);
        if (!p) return RS_E_BOUNDS;
        for (k = 0; k + len <= l->filesz; k++) {
            uint32_t j = 0;
            while (j < len && p[k + j] == s[j]) j++;
            if (j == len) {
                if (++count == 1u) at = l->vaddr + k;
            }
        }
    }
    if (!count) return RS_E_STR_NONE;
    if (count > 1u) return RS_E_STR_MANY;
    *vaddr = at;
    return RS_OK;
}

/* Thumb literal loads at halfword offsets of the executable file bytes whose word is at
 * virtual address w: LDR Rt, [PC, #imm8 * 4] (T1) and LDR.W Rt, [PC, #+-imm12] (T2). */
static uint32_t ldr_scan(const rs_image *img, uint32_t w, uint32_t *count, uint32_t *at) {
    uint32_t i;
    *count = 0;
    for (i = 0; i < img->nload; i++) {
        const rs_load *l = &img->load[i];
        const uint8_t *p;
        uint32_t k;
        if (!(l->flags & PF_X) || l->filesz < 2u) continue;
        p = vspan(img, l->vaddr, l->filesz);
        if (!p) return RS_E_BOUNDS;
        for (k = (l->vaddr & 1u); k + 2u <= l->filesz; k += 2u) {
            uint32_t va = l->vaddr + k, hw = le16(p + k), pc = (va + 4u) & ~3u, target;
            int hit = 0;
            if ((hw & 0xF800u) == 0x4800u) {
                target = pc + (hw & 0xFFu) * 4u;
                hit = target == w;
            } else if ((hw & 0xFF7Fu) == 0xF85Fu && k + 4u <= l->filesz) {
                uint32_t imm = le16(p + k + 2u) & 0xFFFu;
                target = (hw & 0x80u) ? pc + imm : pc - imm;
                hit = target == w;
            }
            if (hit && ++*count == 1u) *at = va;
        }
    }
    return RS_OK;
}

uint32_t rs_find_code_ref(const rs_image *img, uint32_t value, uint32_t *word_at, uint32_t *ldr_at) {
    uint32_t i, count = 0, at = 0, in_x = 0, rc, n_ldr, ldr = 0;
    if (!img || !word_at || !ldr_at) return RS_E_ARG;
    if (!img->type) return RS_E_TYPE;
    for (i = 0; i < img->nload; i++) {
        const rs_load *l = &img->load[i];
        const uint8_t *p;
        uint32_t k;
        if (l->filesz < 4u) continue;
        p = vspan(img, l->vaddr, l->filesz);
        if (!p) return RS_E_BOUNDS;
        for (k = (4u - (l->vaddr & 3u)) & 3u; k + 4u <= l->filesz; k += 4u) {
            if (le32(p + k) != value) continue;
            if (++count == 1u) {
                at = l->vaddr + k;
                in_x = (l->flags & PF_X) != 0;
            }
        }
    }
    if (!count) return RS_E_XREF_NONE;
    if (count > 1u) return RS_E_XREF_MANY;
    if (!in_x) return RS_E_XREF_DATA;
    rc = ldr_scan(img, at, &n_ldr, &ldr);
    if (rc) return rc;
    if (!n_ldr) return RS_E_LDR_NONE;
    if (n_ldr > 1u) return RS_E_LDR_MANY;
    *word_at = at;
    *ldr_at = ldr;
    return RS_OK;
}

/* ------------------------------------------------------------ masked signatures */

uint32_t rs_sig_count(void) { return RS_SIG_COUNT; }
const char *rs_sig_name(uint32_t i) { return i < RS_SIG_COUNT ? rs_sigs[i].name : "?"; }
uint32_t rs_sig_size(uint32_t i) { return i < RS_SIG_COUNT ? rs_sigs[i].size : 0u; }

uint32_t rs_masked_fnv(const rs_image *img, uint32_t at, uint32_t size, uint32_t sig_index,
                       const uint8_t *orig, const uint8_t *alt, uint32_t alt_len,
                       uint32_t *fnv, uint32_t *alt_seen) {
    const rs_sig *sig;
    const uint8_t *p;
    uint32_t h = 2166136261u, pos = 0, r, fixed = 0, i;
    int use_orig = 0;
    if (!img || !fnv || !alt_seen || sig_index >= RS_SIG_COUNT) return RS_E_ARG;
    sig = &rs_sigs[sig_index];
    if (size != sig->size || !size) return RS_E_SYM_SIZE;
    if (sig->run_first > RS_SIG_RUNS || sig->run_count > RS_SIG_RUNS - sig->run_first) return RS_E_SIG_TABLE;
    p = vspan(img, at, size);
    if (!p) return RS_E_BOUNDS;
    *alt_seen = 0;
    if (alt && orig && alt_len && alt_len <= size) {
        use_orig = 1;
        for (i = 0; i < alt_len; i++)
            if (p[i] != alt[i]) { use_orig = 0; break; }
    }
    for (r = 0; r < sig->run_count; r++) {
        const rs_sig_run *run = &rs_sig_runs[sig->run_first + r];
        if (run->off < pos || !run->len || run->len > size || run->off > size - run->len) return RS_E_SIG_TABLE;
        while (pos < run->off) { h *= 16777619u; pos++; }               /* (h ^ 0) * prime */
        for (i = 0; i < run->len; i++, pos++) {
            uint8_t b = (use_orig && pos < alt_len) ? orig[pos] : p[pos];
            h = (h ^ b) * 16777619u;
        }
        fixed += run->len;
    }
    while (pos < size) { h *= 16777619u; pos++; }
    if (fixed != sig->fixed) return RS_E_SIG_TABLE;
    *fnv = h;
    *alt_seen = (uint32_t)use_orig;
    return RS_OK;
}

static int sig_hash_is(const rs_sig *sig, uint32_t h) {
    return (h & 0xFFFFu) == sig->fnv_lo && (h >> 16) == sig->fnv_hi;
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* 1 when virtual address t holds the log text the signature table names. */
static int conput_text_at(const rs_image *img, uint32_t t) {
    const uint8_t *txt;
    uint32_t h;
    if (!in_load_file(img, t, RS_CONPUT_TEXT_LEN)) return 0;
    txt = vspan(img, t, RS_CONPUT_TEXT_LEN);
    if (!txt) return 0;
    h = rs_fnv1a(txt, RS_CONPUT_TEXT_LEN);
    return (h & 0xFFFFu) == RS_CONPUT_TEXT_FNV_LO && (h >> 16) == RS_CONPUT_TEXT_FNV_HI;
}

/* ------------------------------------------------------------ WiFiSync's lookups */

uint32_t rs_conput_resolve(const rs_image *img, const uint8_t *orig, const uint8_t *jump, rs_conput *out) {
    const rs_sig *sig = &rs_sigs[RS_SIG_CONPUT];
    rs_sym s;
    uint32_t rc, site, w, seen, fnv;
    int as_relocated, as_file;
    const uint8_t *head;
    if (!img || !orig || !out) return RS_E_ARG;
    if (img->type != RS_ET_DYN) return RS_E_TYPE;
    out->site = out->size = out->site_state = out->literal_word = out->literal_form = 0;
    out->literal_target = out->fnv = out->steps = 0;
    rc = rs_func(img, sig->name, sig->size, 4u, &s);
    out->steps = s.steps;
    if (rc) return rc;
    site = s.value & ~1u;
    out->site = site;
    out->size = s.size;
    head = vspan(img, site, RS_CONPUT_HEAD);
    if (!head) return RS_E_BOUNDS;
    if (bytes_eq(head, orig, RS_CONPUT_HEAD)) out->site_state = RS_SITE_ORIGINAL;
    else if (jump && bytes_eq(head, jump, RS_CONPUT_HEAD)) out->site_state = RS_SITE_OURS;
    else return RS_E_SITE;
    rc = rs_masked_fnv(img, site, s.size, RS_SIG_CONPUT, orig,
                       out->site_state == RS_SITE_OURS ? jump : 0, RS_CONPUT_HEAD, &fnv, &seen);
    if (rc) return rc;
    out->fnv = fnv;
    if (!sig_hash_is(sig, fnv)) return RS_E_SIG;
    rc = vread32(img, site + RS_CONPUT_LITERAL, &w);
    if (rc) return rc;
    out->literal_word = w;
    /* The word is R_ARM_RELATIVE (libmpr.so has DT_TEXTREL): in memory it holds bias + the
     * text's address; read in a file it holds the address alone. Exactly one reading may
     * fit (with bias 0 the two readings are one). */
    if (img->bias == 0) {
        if (!conput_text_at(img, w)) return RS_E_LITERAL;
        out->literal_form = RS_DYN_SAME;
        out->literal_target = w;
        return RS_OK;
    }
    as_relocated = w >= img->bias && conput_text_at(img, w - img->bias);
    as_file = conput_text_at(img, w);
    if (as_relocated == as_file) return RS_E_LITERAL;           /* neither, or both: refuse */
    out->literal_form = as_relocated ? RS_DYN_RELOCATED : RS_DYN_FILE;
    out->literal_target = as_relocated ? w - img->bias : w;
    return RS_OK;
}

/* Additional family B cohort hashes over the rs_sigs[RS_SIG_FSYS_B..] runs
 * (ILCE-7RM4 FW 1.20 libInfraFsys.so, 421,980 B, Fsys family B, proven offline
 * by mods/wifisync/test_fsys_family_unicorn.py): all six entries have the
 * family B sizes and Fsys_FindNext matches the 7C/ZV-E10 masked FNV, differing
 * only in PC-relative branch/literal offsets that happened to agree between
 * ILCE-7C and ZV-E10 when rs_sigs was generated. Stored as 16-bit halves so no
 * word looks like a library address to pack_mod_v2. */
static const uint32_t rs_fsys_b_7rm4_fnv[RS_FSYS_FNS][2] = {
    { 0xddeau, 0x0bbau },   /* Fsys_Open */
    { 0x0f5cu, 0x8b49u },   /* Fsys_Read */
    { 0x2032u, 0xf3d2u },   /* Fsys_Close */
    { 0x0c11u, 0x3934u },   /* Fsys_Stat */
    { 0x0868u, 0xa7bau },   /* Fsys_FindFirst */
    { 0xc2dbu, 0x91c4u },   /* Fsys_FindNext */
};

/* The six entries against one family's signatures (first: RS_SIG_FSYS_A or _B): RS_OK, or
 * RS_E_FAMILY with *fn the entry and *why the reason (RS_E_SYM_SIZE, RS_E_SIG, a read).
 * When alt_fnv is non-null, each entry must match alt_fnv[k] (lo, hi) instead of sig->fnv. */
static uint32_t fsys_family_is(const rs_image *img, const rs_fsys *f, uint32_t first,
                               const uint32_t (*alt_fnv)[2], uint32_t *fn, uint32_t *why) {
    uint32_t k, rc;
    for (k = 0; k < RS_FSYS_FNS; k++) {
        const rs_sig *sig = &rs_sigs[first + k];
        uint32_t fnv, seen;
        *fn = k;
        if (f->size[k] != sig->size) {
            *why = RS_E_SYM_SIZE;
            return RS_E_FAMILY;
        }
        rc = rs_masked_fnv(img, f->addr[k], f->size[k], first + k, 0, 0, 0, &fnv, &seen);
        if (rc) {
            *why = rc;
            return rc == RS_E_SIG_TABLE ? rc : RS_E_FAMILY;
        }
        if (alt_fnv ? ((fnv & 0xFFFFu) != alt_fnv[k][0] || (fnv >> 16) != alt_fnv[k][1])
                    : !sig_hash_is(sig, fnv)) {
            *why = RS_E_SIG;
            return RS_E_FAMILY;
        }
    }
    *fn = 0;
    *why = 0;
    return RS_OK;
}

uint32_t rs_fsys_resolve(const rs_image *img, rs_fsys *out) {
    uint32_t k, rc, rb, fn_b = 0, why_b = 0, fn_b2 = 0, why_b2 = 0;
    if (!img || !out) return RS_E_ARG;
    for (k = 0; k < RS_FSYS_FNS; k++) out->addr[k] = out->size[k] = 0;
    out->family = 0;
    out->fn = 0;
    out->why = 0;
    if (img->type != RS_ET_DYN) return RS_E_TYPE;
    for (k = 0; k < RS_FSYS_FNS; k++) {
        rs_sym s;
        rc = rs_func(img, rs_sigs[RS_SIG_FSYS_A + k].name, 0, 2u, &s);
        if (rc) {
            out->fn = k;
            out->why = rc;
            return rc;
        }
        out->addr[k] = s.value & ~1u;
        out->size[k] = s.size;
    }
    /* Family A, else family B: all six of one family, never a mix. */
    rc = fsys_family_is(img, out, RS_SIG_FSYS_A, 0, &out->fn, &out->why);
    if (rc == RS_OK) {
        out->family = RS_FAMILY_A;
        return RS_OK;
    }
    if (rc == RS_E_SIG_TABLE) return rc;
    rb = fsys_family_is(img, out, RS_SIG_FSYS_B, 0, &fn_b, &why_b);
    if (rb == RS_OK) {
        out->fn = out->why = 0;
        out->family = RS_FAMILY_B;
        return RS_OK;
    }
    if (rb == RS_E_SIG_TABLE) return rb;
    rb = fsys_family_is(img, out, RS_SIG_FSYS_B, rs_fsys_b_7rm4_fnv, &fn_b2, &why_b2);
    if (rb == RS_OK) {
        out->fn = out->why = 0;
        out->family = RS_FAMILY_B;
        return RS_OK;
    }
    if (rb == RS_E_SIG_TABLE) return rb;
    if (2u * fn_b2 + (why_b2 != RS_E_SYM_SIZE) > 2u * fn_b + (why_b != RS_E_SYM_SIZE)) {
        fn_b = fn_b2;
        why_b = why_b2;
    }
    /* Neither: the refusal of the family that came closer: more entries passed, then an
     * entry of its size (a signature refusal) before one of another size (A when even). */
    if (2u * fn_b + (why_b != RS_E_SYM_SIZE) > 2u * out->fn + (out->why != RS_E_SYM_SIZE)) {
        out->fn = fn_b;
        out->why = why_b;
    }
    return RS_E_FAMILY;
}

static const char rs_power_state[] = "/sys/power/state";

uint32_t rs_suspend_resolve(const rs_image *img, uint32_t libc_lo, uint32_t libc_hi, rs_suspend *out) {
    uint32_t rc, kind, word, a;
    int ok;
    if (!img || !out) return RS_E_ARG;
    out->path = out->literal = out->ldr = 0;
    out->open_slot = out->close_slot = out->write_slot = 0;
    out->open_plt = out->close_plt = out->write_plt = 0;
    out->open_state = out->close_state = 0;
    out->step = 1;
    if (img->type != RS_ET_EXEC) return RS_E_TYPE;
    rc = rs_got_slot(img, "open", &out->open_slot, &out->open_plt, &kind);
    if (!rc) rc = rs_got_slot(img, "close", &out->close_slot, &out->close_plt, &kind);
    if (!rc) rc = rs_got_slot(img, "write", &out->write_slot, &out->write_plt, &kind);
    if (rc) return rc;
    out->step = 2;
    rc = rs_got_word(img, out->open_slot, libc_lo, libc_hi, &word, &out->open_state);
    if (!rc) rc = rs_got_word(img, out->close_slot, libc_lo, libc_hi, &word, &out->close_state);
    if (rc) return rc;
    out->step = 3;
    rc = rs_find_string(img, (const uint8_t *)rs_power_state, (uint32_t)sizeof(rs_power_state), &out->path);
    if (rc) return rc;
    out->step = 4;
    a = va2a(img, out->path, &ok);
    if (!ok) return RS_E_BOUNDS;
    rc = rs_find_code_ref(img, a, &out->literal, &out->ldr);
    if (rc) return rc;
    out->step = 0;
    return RS_OK;
}

static const char rs_backup_name[] = "Backup_read_4Byte";

uint32_t rs_backup_resolve(const rs_image *img, rs_sym *out) {
    if (!img || !out) return RS_E_ARG;
    if (img->type != RS_ET_DYN) return RS_E_TYPE;
    return rs_func(img, rs_backup_name, 0, 2u, out);
}

/* ------------------------------------------------------------ reason names */

static const char rs_names[RS_E_COUNT][20] = {
    "ok", "arg", "maps_line", "maps_order", "maps_full", "maps_base_twice", "no_base", "bounds",
    "magic", "class", "data", "version", "machine", "type", "phdr", "load", "dynamic",
    "dyn_unterminated", "dyn_dup", "dyn_form", "dyn_ptr", "no_symtab", "syment", "no_hash",
    "gnu_hash", "hash", "chain", "not_found", "duplicate", "string", "sym_undef", "sym_bind",
    "sym_type", "sym_thumb", "sym_align", "sym_exec", "sym_size", "reltab", "no_import",
    "import_twice", "import_defined", "got_ro", "got_word", "str_none", "str_many", "xref_none",
    "xref_many", "xref_data", "ldr_none", "ldr_many", "sig", "site", "literal", "family", "sig_table",
};

const char *rs_reason_name(uint32_t code) {
    return code < RS_E_COUNT ? rs_names[code] : "?";
}
