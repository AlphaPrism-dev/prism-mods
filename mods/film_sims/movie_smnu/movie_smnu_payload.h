/* Layout of the hookless SMNU S-Log3 MovieFilmSims payload (SMOD v2).
 *
 * `movie_smnu_template.c` keeps one `struct movie_smnu_payload` in `.rodata.movie_payload`;
 * the Rust emitter (`bionz-preset::smod_v2::emit_movie_live_smod_v2`) clones the compiled
 * template `.mod`, fills this struct, appends the `SMNU` trailer with real look names, and
 * updates the FNV-1a checksum.
 */
#ifndef MOVIE_SMNU_PAYLOAD_H
#define MOVIE_SMNU_PAYLOAD_H

#include <stdint.h>

#define MOVIE_SMNU_PAYLOAD_MAGIC 0x4D565331u /* "MVS1" */
#define MOVIE_SMNU_MAX_LOOKS     16u
#define MOVIE_SMNU_GROUPS        3u
#define MOVIE_SMNU_MAX_PER_GROUP 6u

struct movie_smnu_payload {
    uint32_t magic;
    uint32_t oril_b8;
    uint32_t oril_bc;
    uint32_t record31_ec_pa;
    uint32_t color_b8_pa;
    uint32_t movie_cc_pa;
    uint32_t refadr0_pa;
    uint32_t n_looks;
    char     log_path[64];
    int8_t   lut_enabled[MOVIE_SMNU_MAX_LOOKS];
    int8_t   group_map[MOVIE_SMNU_GROUPS][MOVIE_SMNU_MAX_PER_GROUP];
    uint8_t  _pad[2];
    uint32_t ec_stock[96];
    int16_t  b8_stock[9];
    uint16_t _pad2;
    uint32_t ec[MOVIE_SMNU_MAX_LOOKS][96];
    int16_t  b8[MOVIE_SMNU_MAX_LOOKS][9];
    uint8_t  refadr[MOVIE_SMNU_MAX_LOOKS][1215];
};

#endif /* MOVIE_SMNU_PAYLOAD_H */
