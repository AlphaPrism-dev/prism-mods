/* Test-only ARM probe for the shared Fuji recipe IPC header (M4).
 *
 * The Unicorn test compiles this file with the same freestanding flags as the two mods and runs it
 * against an emulated file system. It exposes the exact `static inline` helpers the Live Picker
 * producer and FilmPost consumer include, plus the generated `fuji_grain[4]` table, so the test
 * exercises compiled code rather than a Python re-implementation. Nothing here ships inside a mod.
 */
#include <stdint.h>

#include "fuji_recipe_state.h"
#include "../film_post_mod/film_post_luts.h"

int probe_load(const char *path, uint32_t *slot, uint8_t *cfg) {
    struct frs_state st;
    if (frs_load(path, &st) != 0) return 0;
    *slot = st.slot_idx;
    for (int i = 0; i < 4; i++) cfg[i] = st.film_post_cfg[i];
    return 1;
}

int probe_parse(const uint8_t *buf, uint32_t *slot, uint8_t *cfg) {
    struct frs_state st;
    if (frs_parse(buf, &st) != 0) return 0;
    *slot = st.slot_idx;
    for (int i = 0; i < 4; i++) cfg[i] = st.film_post_cfg[i];
    return 1;
}

int probe_pack(uint32_t seq, uint32_t slot, const uint8_t *cfg, uint8_t *out) {
    struct frs_state st;
    if (frs_pack(&st, seq, slot, cfg) != 0) return 0;
    const uint8_t *src = (const uint8_t *)&st;
    for (uint32_t i = 0; i < FRS_SIZE; i++) out[i] = src[i];
    return 1;
}

void probe_default_cfg(uint8_t *out) {
    frs_default_cfg(out);
}

/* The shipped Live Picker no longer publishes (its payload carries no per-recipe cfg), so the
 * atomic write/fsync/close/rename contract is exercised directly from this compiled probe. */
int probe_publish(const char *path, uint32_t slot, const uint8_t *cfg) {
    return frs_publish(path, slot, cfg);
}

uint32_t probe_cfg_valid(const uint8_t *cfg) {
    return (uint32_t)frs_cfg_valid(cfg);
}

uint32_t probe_grain_index(uint32_t mode) {
    return (uint32_t)frs_grain_index(mode);
}

uint32_t probe_grain_count(void) {
    return (uint32_t)(sizeof(fp_rodata_blob.fuji_grain) / sizeof(fp_rodata_blob.fuji_grain[0]));
}

uint32_t probe_grain_eff(uint32_t i) {
    return (uint32_t)fp_rodata_blob.fuji_grain[i].eff_scale_q8;
}

uint32_t probe_grain_color(uint32_t i) {
    return (uint32_t)fp_rodata_blob.fuji_grain[i].color_u8;
}

uint32_t probe_grain_shd(uint32_t i, uint32_t luma) {
    return (uint32_t)fp_rodata_blob.fuji_grain[i].shd_w[luma & 0xFFu];
}

uint32_t probe_grain_mid(uint32_t i, uint32_t luma) {
    return (uint32_t)fp_rodata_blob.fuji_grain[i].mid_w[luma & 0xFFu];
}

uint32_t probe_grain_hi(uint32_t i, uint32_t luma) {
    return (uint32_t)fp_rodata_blob.fuji_grain[i].hi_w[luma & 0xFFu];
}

uint32_t probe_frs_size(void) {
    return (uint32_t)sizeof(struct frs_state);
}
