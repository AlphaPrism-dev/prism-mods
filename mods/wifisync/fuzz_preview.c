/* Fuzz harness for ws_preview_find() (the /preview TIFF walker). Not run by
 * default: it is a tool, not a test of the suite.
 *
 *   clang -std=c11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
 *     -Imods/wifisync -o /tmp/fuzz_preview \
 *     mods/wifisync/wifisync_core.c mods/wifisync/fuzz_preview.c
 *   /tmp/fuzz_preview 2000000
 *
 * Each case mutates a valid ARW-like header and hands the walker a heap
 * buffer of exactly head_len bytes, so AddressSanitizer catches any read past
 * what it was given. A result is also checked to lie inside the file. Exit 0
 * and a count per answer when every case passed. */
#include "wifisync_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rng = 0x12345678u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

int main(int argc, char **argv) {
    unsigned long iters = argc > 1 ? strtoul(argv[1], 0, 10) : 2000000ul;
    unsigned long counts[8] = {0};
    uint8_t seed[4096];
    memset(seed, 0, sizeof(seed));
    seed[0] = seed[1] = 'I'; put16(seed + 2, 42); put32(seed + 4, 8);
    put16(seed + 8, 4);
    put16(seed + 10, 0x0201); put16(seed + 12, 4); put32(seed + 14, 1); put32(seed + 18, 3000);
    put16(seed + 22, 0x0202); put16(seed + 24, 4); put32(seed + 26, 1); put32(seed + 30, 900);
    put16(seed + 34, 0x014A); put16(seed + 36, 4); put32(seed + 38, 2); put32(seed + 42, 200);
    put16(seed + 46, 0x0100); put16(seed + 48, 3); put32(seed + 50, 1); put32(seed + 54, 7);
    put32(seed + 58, 100);                       /* next IFD */
    put32(seed + 200, 300); put32(seed + 204, 400);
    for (unsigned long it = 0; it < iters; it++) {
        uint32_t head_len = 1u + rnd() % sizeof(seed);
        uint32_t file_size = (rnd() & 1u) ? head_len + rnd() % 100000u : rnd();
        uint8_t *buf = malloc(head_len);
        ws_preview_loc loc;
        int rc;
        memcpy(buf, seed, head_len);
        for (uint32_t m = rnd() % 24u; m; m--) {     /* mutate bytes, prefer the IFD area */
            uint32_t at = (rnd() & 3u) ? rnd() % (head_len < 512u ? head_len : 512u) : rnd() % head_len;
            buf[at] = (uint8_t)rnd();
        }
        rc = ws_preview_find(buf, head_len, file_size, &loc);
        if (rc == WS_PV_OK) {
            if (loc.length < WS_PREVIEW_MIN || loc.length > WS_PREVIEW_MAX || loc.offset < 8u ||
                loc.offset > file_size || loc.length > file_size - loc.offset) {
                printf("BAD RESULT it=%lu off=%u len=%u size=%u\n", it, loc.offset, loc.length, file_size);
                return 1;
            }
        }
        counts[-rc < 8 ? -rc : 7]++;
        free(buf);
    }
    printf("iters=%lu ok=%lu none=%lu not_tiff=%lu bad_ifd=%lu too_many=%lu loop=%lu out_of_range=%lu too_large=%lu\n",
           iters, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], counts[6], counts[7]);
    return 0;
}
