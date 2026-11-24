/* PPUnlock: RAM-only SMOD v2 Picture Profile unlock for ILCE-6100 (Ver.1.00).
 *
 * Replaces Soft Skin Effect on Camera Settings 1, Page 9/11 with Picture Profile
 * by redirecting cmnViewSettingNodeRootSoftSkin -> cmnViewSettingNodeRootPictureProfile
 * in viewUnified2.so's .data table, cloning cmnViewSettingNodeRootPictureProfile into
 * the live orig_root menu tree, and setting setPictureProfileValidInfo(1).
 */
#include <stdint.h>
#include "../../tools/native_camera/mlv2/mlv2.h"

#define VIEW_SCAN_LO  0x15f38000u
#define VIEW_SCAN_HI  0x15f42000u
#define VIEW_SOFTSKIN 0x15f388b4u /* viewUnified2 R_ARM_ABS32 -> SoftSkin */
#define VIEW_PICPROF  0x15f385b4u /* viewUnified2 R_ARM_ABS32 -> PictureProfile */
#define SET_PP_VALID  0x159f9941u /* viewUnified2 + 0x413940 | 1 */
#define CTX_MAGIC     0x58544332u

static uint32_t g_softskin __attribute__((section(".text"))) = 0;
static uint32_t g_picprof  __attribute__((section(".text"))) = 0;
static void    *g_orig_row __attribute__((section(".text"))) = 0;
static void    *g_pp_clone __attribute__((section(".text"))) = 0;
static void   (*g_orig_after_refresh)(uint32_t) __attribute__((section(".text"))) = 0;
static int      g_pending_on __attribute__((section(".text"))) = 0;

typedef struct PNode {
    void   **vtable;
    void   **children;
    int32_t  child_count;
    void    *props;
    void    *parent;
    uint32_t layer_depth;
    int32_t  selected_idx;
    uint32_t s1c, s20, s24;
} PNode;

typedef struct {
    uint32_t magic, version, mod_count, page_count, vtable_ready;
    PNode *orig_root;
} PCtx;

static ShimState *get_shim(void) {
    uint32_t magic = MLV2_SHIM_MAGIC;
    __asm__ volatile("" : "+r"(magic));
    ShimState *sh = *(ShimState * volatile *)MLV2_SHIM_SLOT;
    return (sh && sh->magic == magic) ? sh : 0;
}

static int apply_to_orig_root(int on) {
    ShimState *sh = get_shim();
    if (!sh || !sh->ctx) return 0;
    uint32_t ctx_magic = CTX_MAGIC;
    __asm__ volatile("" : "+r"(ctx_magic));
    const PCtx *ctx = (const PCtx *)sh->ctx;
    if (ctx->magic != ctx_magic || (ctx->version != 2u && ctx->version != 3u) || !ctx->orig_root)
        return 0;

    PNode *tab1 = (PNode *)ctx->orig_root->children[0];
    if (!tab1 || (uintptr_t)tab1 < 0x00100000u || !tab1->children || tab1->child_count <= 0 || tab1->child_count > 32)
        return 1;

    PNode *pp = (PNode *)g_picprof;
    void *fprops = ((PNode *)g_softskin)->props;
    for (int32_t p = 0; p < tab1->child_count; p++) {
        PNode *pg = (PNode *)tab1->children[p];
        if (!pg || (uintptr_t)pg < 0x00100000u || !pg->children || pg->child_count <= 0 || pg->child_count > 32)
            continue;
        for (int32_t r = 0; r < pg->child_count; r++) {
            PNode *rn = (PNode *)pg->children[r];
            if (!rn || (uintptr_t)rn < 0x00100000u) continue;
            if (on) {
                if ((fprops && rn->props == fprops) || rn == g_orig_row) {
                    if (!g_orig_row) g_orig_row = rn;
                    if (!g_pp_clone) {
                        PNode *(*clone_fn)(PNode *) = (PNode *(*)(PNode *))pp->vtable[57];
                        PNode *cl = clone_fn(pp);
                        if (!cl) return 1;
                        cl->parent = pg;
                        cl->layer_depth = rn->layer_depth;
                        cl->s1c = rn->s1c;
                        cl->s20 = rn->s20;
                        cl->s24 = 1;
                        ((int (*)(PNode *, PNode **, int, int))cl->vtable[62])(cl, 0, 0, (int)rn->layer_depth);
                        g_pp_clone = cl;
                    }
                    pg->children[r] = g_pp_clone;
                    return 1;
                }
            } else if (rn == g_pp_clone && g_orig_row) {
                pg->children[r] = g_orig_row;
                return 1;
            }
        }
    }
    return 1;
}

static void pp_after_refresh(uint32_t menu) {
    if (g_orig_after_refresh) g_orig_after_refresh(menu);
    if (g_pending_on && g_softskin && g_picprof) {
        if (apply_to_orig_root(1)) {
            g_pending_on = 0;
            ShimState *sh = get_shim();
            if (sh) sh->after_refresh = g_orig_after_refresh;
        }
    }
}

void pp_unlock_life(int on) {
    if (!g_softskin) g_softskin = *(volatile uint32_t *)VIEW_SOFTSKIN;
    if (!g_picprof)  g_picprof  = *(volatile uint32_t *)VIEW_PICPROF;
    if (!g_softskin || !g_picprof) return;
    uint32_t from = on ? g_softskin : g_picprof;
    uint32_t to   = on ? g_picprof  : g_softskin;

    volatile uint32_t *p = (volatile uint32_t *)VIEW_SCAN_LO;
    volatile uint32_t *end = (volatile uint32_t *)VIEW_SCAN_HI;
    while (p < end) {
        if (p != (volatile uint32_t *)VIEW_PICPROF && *p == from) *p = to;
        p++;
    }

    if (!apply_to_orig_root(on) && on) {
        ShimState *sh = get_shim();
        if (sh && sh->after_refresh != pp_after_refresh) {
            g_orig_after_refresh = sh->after_refresh;
            sh->after_refresh = pp_after_refresh;
        }
        g_pending_on = 1;
    } else {
        g_pending_on = 0;
    }

    ((void (*)(int))SET_PP_VALID)(on ? 1 : 0);
}
