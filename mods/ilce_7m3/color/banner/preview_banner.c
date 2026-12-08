/* Host-side preview: renders a7_banner.h into raw 640x480 RGBA4444 planes (same code as on the camera). */
#include <stdio.h>
#include <string.h>
#include "a7_banner.h"
static uint16_t fb[640 * 480];
static void dump(const char *path, const a7_banner_t *b) {
    memset(fb, 0, sizeof fb);
    a7_banner_draw(fb, b);
    FILE *f = fopen(path, "wb"); fwrite(fb, 1, sizeof fb, f); fclose(f);
    printf("%s intact=%d\n", path, a7_banner_intact(fb));
}
int main(int argc, char **argv) {
    char p[512];
    const a7_banner_t v[] = {
        {"FILM SIMS 3D \x04 FUJIFILM \x04 16 / 56", "Classic Chrome", 16, 56, A7B_ORANGE},
        {"RECIPE LAB \x04 FUJI SIM \x04 12 / 77", "Kodachrome 64 (Fuji Classic Chrome)", 12, 77, A7B_ORANGE},
        {"FILM SIMS 3D \x04 SONY CREATIVE LOOK \x04 1 / 56", "Standard (ST)", 1, 56, A7B_ORANGE},
        {"FILM SIMS 3D \x04 NO INSTALADO", "Error 25: RAM ocupada", 0, 56, A7B_RED},
    };
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        snprintf(p, sizeof p, "%s/v%u.raw", argv[1], i);
        dump(p, &v[i]);
    }
    memset(fb, 0x5a, sizeof fb); a7_banner_draw(fb, &v[0]); a7_banner_clear(fb);
    printf("clear leaves intact=%d\n", a7_banner_intact(fb));
    return argc < 2;
}
