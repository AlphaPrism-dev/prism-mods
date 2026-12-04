/* WiFiSync resolver: the mod finds its own addresses in the running camera.
 *
 * A freestanding reader of an ARM ELF image as the dynamic linker mapped it: the
 * mappings of one file, taken from /proc/self/maps on the camera (or a file buffer
 * laid out the same way in tests), each read checked against those mappings. It
 * looks up exported functions by name (DT_GNU_HASH, DT_HASH as fallback), finds the
 * GOT slot of an imported function (R_ARM_JUMP_SLOT, R_ARM_GLOB_DAT), finds a unique
 * string and the code that loads its address, and checks a function's bytes against
 * a masked signature (wifisync_resolver_sigs.h) before anything uses it.
 *
 * No libc, no heap, no division helper, no pointer in a static table: it builds into
 * the mod with the mod's flags. Every refusal returns its own reason code (RS_E_*);
 * nothing is guessed. Design notes: mods/wifisync/README.md, "Resolver".
 */
#ifndef WIFISYNC_RESOLVER_H
#define WIFISYNC_RESOLVER_H

#include <stdint.h>

/* ------------------------------------------------------------ reason codes */
#define RS_OK                  0u
#define RS_E_ARG               1u   /* null pointer, empty name or zero length */
#define RS_E_MAPS_LINE         2u   /* a /proc/self/maps line of the file that does not parse */
#define RS_E_MAPS_ORDER        3u   /* mappings not in increasing address order, or overlapping */
#define RS_E_MAPS_FULL         4u   /* more readable mappings of the file than RS_MAX_REGIONS */
#define RS_E_MAPS_BASE_TWICE   5u   /* two mappings of the file at file offset 0 */
#define RS_E_NO_BASE           6u   /* no readable mapping of the file at file offset 0 */
#define RS_E_BOUNDS            7u   /* a read would leave the readable mappings */
#define RS_E_MAGIC             8u   /* not an ELF header */
#define RS_E_CLASS             9u   /* not ELFCLASS32 (the ILCE-6700's libraries are 64-bit) */
#define RS_E_DATA             10u   /* not little-endian */
#define RS_E_VERSION          11u   /* not EV_CURRENT */
#define RS_E_MACHINE          12u   /* not EM_ARM */
#define RS_E_TYPE             13u   /* not the e_type asked for (ET_DYN library, ET_EXEC im.elf) */
#define RS_E_PHDR             14u   /* program headers: entry size, count or place unusable */
#define RS_E_LOAD             15u   /* PT_LOAD segments unusable, or the base does not fit them */
#define RS_E_DYNAMIC          16u   /* not exactly one PT_DYNAMIC, or it lies outside a PT_LOAD */
#define RS_E_DYN_UNTERMINATED 17u   /* .dynamic has no DT_NULL inside its segment */
#define RS_E_DYN_DUP          18u   /* a tag the reader uses appears twice */
#define RS_E_DYN_FORM         19u   /* d_ptr values neither all as in the file nor all relocated */
#define RS_E_DYN_PTR          20u   /* a d_ptr value lies in no PT_LOAD, in either form */
#define RS_E_NO_SYMTAB        21u   /* DT_SYMTAB, DT_STRTAB or DT_STRSZ missing */
#define RS_E_SYMENT           22u   /* DT_SYMENT missing or not 16 */
#define RS_E_NO_HASH          23u   /* neither DT_GNU_HASH nor DT_HASH */
#define RS_E_GNU_HASH         24u   /* GNU hash header unusable (no bucket, bloom not a power of 2...) */
#define RS_E_HASH             25u   /* SysV hash header unusable */
#define RS_E_CHAIN            26u   /* hash chain too long, looping, or below the first hashed symbol */
#define RS_E_NOT_FOUND        27u   /* no symbol of that name */
#define RS_E_DUPLICATE        28u   /* the name is defined twice */
#define RS_E_STRING           29u   /* a name past DT_STRSZ or without its NUL */
#define RS_E_SYM_UNDEF        30u   /* the name exists but is not defined in this file */
#define RS_E_SYM_BIND         31u   /* not STB_GLOBAL */
#define RS_E_SYM_TYPE         32u   /* not STT_FUNC */
#define RS_E_SYM_THUMB        33u   /* the Thumb bit is missing */
#define RS_E_SYM_ALIGN        34u   /* the address is not aligned as required */
#define RS_E_SYM_EXEC         35u   /* its bytes are not in one readable, executable mapping */
#define RS_E_SYM_SIZE         36u   /* st_size differs from the size required */
#define RS_E_RELTAB           37u   /* DT_JMPREL/DT_PLTRELSZ/DT_PLTREL or DT_REL/DT_RELSZ/DT_RELENT unusable */
#define RS_E_NO_IMPORT        38u   /* no JUMP_SLOT or GLOB_DAT relocation names it */
#define RS_E_IMPORT_TWICE     39u   /* two relocations of the chosen kind name it */
#define RS_E_IMPORT_DEFINED   40u   /* the relocation's symbol is defined here, or not a function */
#define RS_E_GOT_RO           41u   /* the GOT slot is not writable, or inside PT_GNU_RELRO */
#define RS_E_GOT_WORD         42u   /* the slot holds neither a stub of this file nor an address in the library given */
#define RS_E_STR_NONE         43u   /* the string is in no read-only segment */
#define RS_E_STR_MANY         44u   /* more than one copy of the string */
#define RS_E_XREF_NONE        45u   /* no aligned word holds the string's address */
#define RS_E_XREF_MANY        46u   /* more than one aligned word holds it */
#define RS_E_XREF_DATA        47u   /* that word is not in an executable segment */
#define RS_E_LDR_NONE         48u   /* no Thumb literal load reads that word */
#define RS_E_LDR_MANY         49u   /* more than one Thumb literal load reads it */
#define RS_E_SIG              50u   /* the masked signature differs */
#define RS_E_SITE             51u   /* the hooked bytes are neither the original ones nor the given jump */
#define RS_E_LITERAL          52u   /* the word at +0x10C does not point at the expected log text */
#define RS_E_FAMILY           53u   /* Fsys: the six functions are not all of a known, enabled family */
#define RS_E_SIG_TABLE        54u   /* the compiled signature table is inconsistent */
#define RS_E_COUNT            55u

/* ------------------------------------------------------------ the image */
#define RS_MAX_REGIONS  8u
#define RS_MAX_LOADS    4u
#define RS_R  1u
#define RS_W  2u
#define RS_X  4u

#define RS_ET_EXEC 2u
#define RS_ET_DYN  3u

/* How the in-memory .dynamic holds its d_ptr values (DT_GNU_HASH, DT_HASH, DT_SYMTAB,
 * DT_STRTAB, DT_JMPREL, DT_REL): as in the file (virtual addresses), or relocated by
 * the dynamic linker (load bias added; glibc does so on ARM for a library loaded at a
 * non-zero bias). SAME: bias 0 (im.elf, ET_EXEC), both forms are one. */
#define RS_DYN_SAME       1u
#define RS_DYN_FILE       2u
#define RS_DYN_RELOCATED  3u

typedef struct {
    uint32_t addr, len;      /* address in the camera process, bytes */
    uint32_t flags;          /* RS_R | RS_W | RS_X, from the maps permissions */
    uint32_t off;            /* file offset of addr */
    const uint8_t *mem;      /* where those bytes are readable here: addr on the camera, a buffer in tests */
} rs_region;

typedef struct {
    uint32_t vaddr, filesz, memsz, flags;   /* PT_LOAD, flags PF_X 1, PF_W 2, PF_R 4 */
} rs_load;

typedef struct {
    uint32_t nregions;
    rs_region region[RS_MAX_REGIONS];
    uint32_t base, has_base;     /* the mapping at file offset 0 */
    /* rs_elf_open() */
    uint32_t type;               /* RS_ET_DYN or RS_ET_EXEC */
    uint32_t bias;               /* camera address = bias + ELF virtual address */
    uint32_t nload;
    rs_load  load[RS_MAX_LOADS];
    uint32_t relro_lo, relro_hi; /* PT_GNU_RELRO, 0 0 if none */
    uint32_t dyn_vaddr, dyn_form;
    uint32_t symtab, strtab, strsz;          /* virtual addresses (d_ptr made relative) */
    uint32_t gnu_hash, hash;                 /* 0 if absent */
    uint32_t jmprel, pltrelsz, rel, relsz;   /* 0 if absent */
    uint32_t textrel;                        /* DT_TEXTREL or DF_TEXTREL seen */
} rs_image;

typedef struct {
    uint32_t value;      /* st_value: virtual address, Thumb bit included */
    uint32_t size, info, other, shndx, index;
    uint32_t steps;      /* chain entries looked at (lookups by name) */
    uint32_t via_gnu;    /* 1 DT_GNU_HASH, 0 DT_HASH */
} rs_sym;

/* ------------------------------------------------------------ building an image */
void     rs_image_init(rs_image *img);
/* Add one readable mapping (tests, or a caller that parsed maps itself). */
uint32_t rs_image_add_region(rs_image *img, uint32_t addr, uint32_t len, uint32_t flags,
                             uint32_t file_off, const uint8_t *mem);
/* One /proc/self/maps line (with or without its '\n'): added when its path is exactly
 * `path` and it is readable; other lines return RS_OK and change nothing. The bytes are
 * taken as readable at their own address (the camera). */
uint32_t rs_maps_line(rs_image *img, const char *line, uint32_t len, const char *path);
/* The header, program headers and .dynamic. want_type: RS_ET_DYN or RS_ET_EXEC. */
uint32_t rs_elf_open(rs_image *img, uint32_t want_type);

/* ------------------------------------------------------------ generic lookups */
/* A symbol by exact name through DT_GNU_HASH (else DT_HASH); refuses a second
 * definition of the name. Undefined matches are reported as RS_E_SYM_UNDEF. */
uint32_t rs_sym_lookup(const rs_image *img, const char *name, rs_sym *out);
/* rs_sym_lookup, then: defined, STB_GLOBAL, STT_FUNC, Thumb bit, address aligned to
 * `align` (2 or 4) and [address, address + size) in one readable, executable mapping.
 * want_size 0 accepts any size. */
uint32_t rs_func(const rs_image *img, const char *name, uint32_t want_size, uint32_t align, rs_sym *out);
/* The GOT slot (virtual address) of the imported function `name`: its one
 * R_ARM_JUMP_SLOT, else its one R_ARM_GLOB_DAT. The symbol must be an undefined
 * STT_FUNC; *plt gets its st_value (the PLT stub of an ET_EXEC, 0 if none). The slot
 * must be writable and outside PT_GNU_RELRO. *kind: 22 JUMP_SLOT or 21 GLOB_DAT. */
uint32_t rs_got_slot(const rs_image *img, const char *name, uint32_t *slot, uint32_t *plt, uint32_t *kind);
/* What a GOT slot holds now: RS_GOT_LAZY (an address in an executable mapping of this
 * file: the lazy-binding stub) or RS_GOT_BOUND (inside [lib_lo, lib_hi)). */
#define RS_GOT_LAZY  1u
#define RS_GOT_BOUND 2u
uint32_t rs_got_word(const rs_image *img, uint32_t slot, uint32_t lib_lo, uint32_t lib_hi,
                     uint32_t *word, uint32_t *state);
/* The one copy of the `len` bytes `s` (NUL included if wanted) in the file bytes of the
 * read-only PT_LOAD segments: its virtual address. */
uint32_t rs_find_string(const rs_image *img, const uint8_t *s, uint32_t len, uint32_t *vaddr);
/* The one 4-aligned word of the loaded file bytes that holds camera address `value`,
 * which must lie in an executable segment (a literal pool), and the one Thumb literal
 * load (LDR T1, or LDR.W T2) that reads it: their virtual addresses. */
uint32_t rs_find_code_ref(const rs_image *img, uint32_t value, uint32_t *word_at, uint32_t *ldr_at);
/* Masked signature: FNV-1a 32 of `size` bytes at virtual address `at`, every byte
 * outside the runs counted as 0. When the first `alt_len` bytes equal `alt`, `orig` is
 * hashed in their place (*alt_seen = 1). */
uint32_t rs_masked_fnv(const rs_image *img, uint32_t at, uint32_t size, uint32_t sig_index,
                       const uint8_t *orig, const uint8_t *alt, uint32_t alt_len,
                       uint32_t *fnv, uint32_t *alt_seen);

/* ------------------------------------------------------------ WiFiSync's lookups */
/* MprMonCtrl::ConPutWriteStill in libmpr.so (study 2.5): exact name, defined global
 * STT_FUNC of the signature's size with the Thumb bit, 4-aligned, in one r-x mapping;
 * its masked signature; the relocated word at +0x10C pointing at the log text the
 * signature table names. The first 12 bytes may be `orig` or `jump` (the mod's own
 * jump, an ON whose OFF did not run); `jump` may be 0. */
#define RS_CONPUT_HEAD     12u
#define RS_CONPUT_RESUME   0x0Cu
#define RS_CONPUT_LITERAL  0x10Cu
#define RS_SITE_ORIGINAL 1u
#define RS_SITE_OURS     2u
typedef struct {
    uint32_t site;           /* virtual address, Thumb bit cleared */
    uint32_t size;
    uint32_t site_state;     /* RS_SITE_ORIGINAL or RS_SITE_OURS */
    uint32_t literal_word;   /* the word at +0x10C as it is in memory */
    uint32_t literal_form;   /* RS_DYN_RELOCATED (word - bias), RS_DYN_FILE (word), RS_DYN_SAME */
    uint32_t literal_target; /* virtual address it points at */
    uint32_t fnv;            /* masked FNV-1a computed */
    uint32_t steps;
} rs_conput;
uint32_t rs_conput_resolve(const rs_image *img, const uint8_t *orig, const uint8_t *jump, rs_conput *out);

/* The six Fsys entries in libInfraFsys.so: each by name (defined global STT_FUNC with
 * the Thumb bit), then all six must match the masked signatures of one family: A
 * (ILCE-6400, ILCE-6100, ILCE-6400A, ILCE-7RM3A) or B (ILCE-7C, ZV-E10; its calling
 * contract proven offline only). Any other code refuses (RS_E_FAMILY, with fn and why
 * from the family that came closer: more entries passed, then the entry's size). The
 * addresses found by name are filled
 * even when the family check refuses. */
#define RS_FSYS_OPEN      0u
#define RS_FSYS_READ      1u
#define RS_FSYS_CLOSE     2u
#define RS_FSYS_STAT      3u
#define RS_FSYS_FINDFIRST 4u
#define RS_FSYS_FINDNEXT  5u
#define RS_FSYS_FNS       6u
#define RS_FAMILY_A 1u
#define RS_FAMILY_B 2u
typedef struct {
    uint32_t addr[RS_FSYS_FNS];   /* virtual addresses, Thumb bit cleared (0: not found) */
    uint32_t size[RS_FSYS_FNS];
    uint32_t family;              /* RS_FAMILY_A or RS_FAMILY_B, 0 refused */
    uint32_t fn;                  /* the entry a refusal is about */
    uint32_t why;                 /* the reason for that entry (RS_E_SYM_SIZE, RS_E_SIG, a lookup code) */
} rs_fsys;
uint32_t rs_fsys_resolve(const rs_image *img, rs_fsys *out);

/* The /sys/power/state writer of im.elf (study 4.2): GOT slots of open, close and write
 * by name, writable, holding the lazy stub or an address in [libc_lo, libc_hi); the one
 * "/sys/power/state" string of the read-only segment, the one literal word holding its
 * address and the one Thumb load of that word. */
typedef struct {
    uint32_t path;                         /* virtual address of the string */
    uint32_t literal, ldr;                 /* the word holding it, the load reading that word */
    uint32_t open_slot, close_slot, write_slot;
    uint32_t open_plt, close_plt, write_plt;
    uint32_t open_state, close_state;      /* RS_GOT_LAZY or RS_GOT_BOUND */
    uint32_t step;                         /* which check a refusal is about: 1 GOT, 2 words, 3 string, 4 reference */
} rs_suspend;
uint32_t rs_suspend_resolve(const rs_image *img, uint32_t libc_lo, uint32_t libc_hi, rs_suspend *out);

/* Backup_read_4Byte in libbackup.so: by name, defined global STT_FUNC with the Thumb bit. */
uint32_t rs_backup_resolve(const rs_image *img, rs_sym *out);

/* ------------------------------------------------------------ helpers */
uint32_t rs_gnu_hash(const char *name);
uint32_t rs_sysv_hash(const char *name);
uint32_t rs_fnv1a(const uint8_t *p, uint32_t n);
/* A short name for a reason code (for logs), "?" when unknown. */
const char *rs_reason_name(uint32_t code);
/* The signature table compiled in: count, and the name and size of entry i. */
uint32_t rs_sig_count(void);
const char *rs_sig_name(uint32_t i);
uint32_t rs_sig_size(uint32_t i);

#endif
