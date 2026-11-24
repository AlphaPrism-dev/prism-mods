/* ModTagger: SMOD v2 debug mod for ILCE-6100 (Ver.1.00).
 *
 * Hooks libObj.so SetArtistAndCopyRightTags wrapper (libObj + 0x9a1454):
 * - EXIF Copyright: active SMOD v2 mod names from Mod Loader v2 Ctx.
 * - EXIF Artist:    active FilmSimLive preset read from /tmp_bt/mods/exif_artist.
 * - On OFF:         clears both tags so Sony does not persist them to Backup.bin.
 */
#include <stdint.h>
#include "../../tools/native_camera/mlv2/mlv2.h"

#define CTX_MAGIC   0x58544332u
#define CTX_VERSION 3u
#define MAX_MODS    16u
#define MAX_PAGES   3u
#define MAX_FOLDERS 4u
#define TAG_MAX     47u

typedef struct {
    const char *ptr;
    uint32_t size;
} MprBuf;

/* Minimal mirror of Ctx from tools/native_camera/mlv2/core.c (CTX_VERSION 3). */
typedef struct {
    uint32_t words[10];
} TNode;

typedef struct {
    uint32_t target;
    uint8_t  size, fixup, pad[2];
    uint8_t  orig[SMOD_MAX_PATCH];
    uint8_t  patch[SMOD_MAX_PATCH];
} THook;

typedef struct {
    char     name[32];
    char     path[80];
    char     folder[24];
    uint32_t fnv;
    uint8_t  kind, enabled, invalid, flags;
    uint8_t  hook_count, present, stale, off_called;
    uint32_t code_size, extra_size, addr, map_size, state_addr;
    uint32_t on_off, off_off, data_off;
    THook    hooks[SMOD_MAX_HOOKS];
} TMod;

typedef struct {
    uint32_t magic, version;
    uint32_t mod_count, page_count, vtable_ready;
    void    *orig_root, *orig_tab5;
    uint32_t last_menu;
    void    *vtable[72];
    void    *root_children[8];
    TNode    tab_node;
    TNode    pages[MAX_PAGES];
    TNode    items[MAX_MODS];
    TNode    opts[2];
    void    *page_ptrs[MAX_PAGES];
    void    *item_ptrs[MAX_MODS];
    void    *opt_ptrs[2];
    TMod     mods[MAX_MODS];
} TCtx;

struct tagger_state {
    void *rec_this;
    char  artist[48];
    char  copyright[48];
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define TAGGER_STATE ((struct tagger_state *)__smod_bss)

extern int tagger_orig_set_tags(void *self, int artist_valid, MprBuf *artist,
                                int copyright_valid, MprBuf *copyright)
    __attribute__((visibility("hidden")));

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static int str_eq(const char *a, const char *b) {
    for (int i = 0; i < 32; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 1;
}

static uint32_t build_copyright(char *out) {
    ShimState *sh = *(ShimState * volatile *)MLV2_SHIM_SLOT;
    uint32_t pos = 0u;
    if (sh && sh->magic == MLV2_SHIM_MAGIC && sh->ctx) {
        const TCtx *ctx = (const TCtx *)sh->ctx;
        if (ctx->magic == CTX_MAGIC && ctx->version == CTX_VERSION) {
            uint32_t n = ctx->mod_count;
            if (n > MAX_MODS) n = MAX_MODS;
            for (uint32_t i = 0u; i < n; i++) {
                if (!ctx->mods[i].enabled) continue;
                const char *nm = ctx->mods[i].name;
                if (str_eq(nm, "Mod Tagger")) continue;
                if (pos > 0u && pos < TAG_MAX) out[pos++] = ',';
                for (uint32_t j = 0u; j < 31u && nm[j] && pos < TAG_MAX; j++) {
                    out[pos++] = nm[j];
                }
            }
        }
    }
    if (pos == 0u) {
        const char *fb = "Stock";
        while (fb[pos]) { out[pos] = fb[pos]; pos++; }
    }
    out[pos] = '\0';
    return pos + 1u;
}

static uint32_t read_small_file(const char *path, char *out, uint32_t cap) {
    long fd = sc3(5, (long)path, 0 /* O_RDONLY */, 0);
    if (fd < 0) return 0u;
    long r = sc3(3, fd, (long)out, cap);
    sc3(6, fd, 0, 0);
    if (r <= 0) return 0u;
    uint32_t n = (uint32_t)r;
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r' || out[n - 1u] == '\0')) {
        n--;
    }
    if (n == 0u) return 0u;
    out[n] = '\0';
    return n;
}

static uint32_t read_artist_file(char *out) {
    uint32_t n = read_small_file("/tmp_bt/mods/exif_artist", out, TAG_MAX);
    char tex[16];
    uint32_t tn = read_small_file("/tmp_bt/mods/exif_texture", tex, 15u);
    if (tn > 0u) {
        if (n > 0u && n < TAG_MAX) out[n++] = '+';
        for (uint32_t i = 0u; i < tn && n < TAG_MAX; i++) out[n++] = tex[i];
        out[n] = '\0';
    }
    return n > 0u ? (n + 1u) : 0u;
}

int tagger_hook(void *self, int artist_valid, MprBuf *artist,
                int copyright_valid, MprBuf *copyright) {
    struct tagger_state *s = TAGGER_STATE;
    (void)copyright_valid;
    (void)copyright;
    int synthetic = 0;
    if (self) {
        s->rec_this = self;
    } else if (s->rec_this) {
        self = s->rec_this;
        synthetic = 1;
    } else {
        return 0;
    }

    MprBuf artist_buf;
    uint32_t alen = read_artist_file(s->artist);
    if (alen > 0u) {
        artist_buf.ptr = s->artist;
        artist_buf.size = alen;
        artist_valid = 1;
        artist = &artist_buf;
    } else if (synthetic) {
        artist_valid = 0;
        artist = (MprBuf *)0;
    }

    MprBuf copy_buf;
    copy_buf.ptr = s->copyright;
    copy_buf.size = build_copyright(s->copyright);
    return tagger_orig_set_tags(self, artist_valid, artist, 1, &copy_buf);
}

void tagger_on(int on) {
    (void)on;
    if (TAGGER_STATE->rec_this) {
        tagger_hook((void *)0, 0, (MprBuf *)0, 0, (MprBuf *)0);
    }
}

void tagger_off(int on) {
    (void)on;
    if (TAGGER_STATE->rec_this) {
        tagger_orig_set_tags(TAGGER_STATE->rec_this, 0, (MprBuf *)0, 0, (MprBuf *)0);
    }
}
