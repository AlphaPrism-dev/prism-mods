/* Layout of the hookless SMNU dual-mode MovieFilmSims payload (SMOD v2, "MVS2").
 *
 * Supports both (flat single-list radio SMNU + auto-close, no Group row):
 *   - sub_vals[0] (radio 1..n_looks): flat category-ordered look index mapped via group_map[0..17]
 *   - sub_vals[1] (toggle 0..1):
 *       0 (default): S-Log3 (PP8)      — BT.709-remapped Record-31 EC + composed B8 + RefAdr[0] + MOV/MON LutMode
 *       1:           Standard (PP Off) — Photo/Standard EC_REC28 + FC + A0/A1/B2 + RefAdr[0] + MOV/MON LutMode
 *
 * `movie_smnu_template.c` keeps one `struct movie_smnu_payload` in `.rodata.movie_payload`;
 * the Rust emitter (`bionz-preset::smod_v2::emit_movie_live_smod_v2`) clones the compiled
 * template `.mod`, fills this struct, appends the radio `SMNU` trailer (`flags=3`), and updates
 * the FNV-1a checksum.
 */
#ifndef MOVIE_SMNU_PAYLOAD_H
#define MOVIE_SMNU_PAYLOAD_H

#include <stdint.h>

#define MOVIE_SMNU_PAYLOAD_MAGIC 0x4D565332u /* "MVS2" */
#define MOVIE_SMNU_MAX_LOOKS     16u
#define MOVIE_SMNU_GROUPS        3u
#define MOVIE_SMNU_MAX_PER_GROUP 6u

struct movie_smnu_payload {
    uint32_t magic;
    uint32_t oril_b8;
    uint32_t oril_bc;
    /* Mode 0: Standard (PP Off) PAs */
    uint32_t std_ec_pa;
    uint32_t std_fc_pa;
    uint32_t color_a0_pa;
    uint32_t color_a1_pa;
    uint32_t color_b2_pa;
    /* Mode 1: S-Log3 (PP8) & shared Movie LutMode/RefAdr PAs */
    uint32_t record31_ec_pa;
    uint32_t color_b8_pa;
    uint32_t movie_cc_pa;
    uint32_t refadr0_pa;
    uint32_t n_looks;
    char     log_path[64];
    int8_t   std_lut_enabled[MOVIE_SMNU_MAX_LOOKS];
    int8_t   slog3_lut_enabled[MOVIE_SMNU_MAX_LOOKS];
    int8_t   group_map[MOVIE_SMNU_GROUPS][MOVIE_SMNU_MAX_PER_GROUP];
    uint8_t  _pad[2];
    /* Mode 0 stock tables */
    uint32_t std_ec_stock[96];
    uint16_t std_fc_stock[96];
    int16_t  a0_stock[9];
    int16_t  a1_stock[9];
    int16_t  b2_stock[9];
    uint16_t _pad2;
    /* Mode 1 stock tables */
    uint32_t slog3_ec_stock[96];
    int16_t  b8_stock[9];
    uint16_t _pad3;
    /* Mode 0 look tables */
    uint32_t std_ec[MOVIE_SMNU_MAX_LOOKS][96];
    uint16_t std_fc[MOVIE_SMNU_MAX_LOOKS][96];
    int16_t  a0[MOVIE_SMNU_MAX_LOOKS][9];
    int16_t  a1[MOVIE_SMNU_MAX_LOOKS][9];
    int16_t  b2[MOVIE_SMNU_MAX_LOOKS][9];
    uint8_t  std_refadr[MOVIE_SMNU_MAX_LOOKS][1215];
    /* Mode 1 look tables */
    uint32_t slog3_ec[MOVIE_SMNU_MAX_LOOKS][96];
    int16_t  b8[MOVIE_SMNU_MAX_LOOKS][9];
    uint8_t  slog3_refadr[MOVIE_SMNU_MAX_LOOKS][1215];
};

#endif /* MOVIE_SMNU_PAYLOAD_H */
