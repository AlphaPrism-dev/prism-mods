/* Cortex-A5 Thumb entry for test_resolver_unicorn.py: the resolver as the mod would run it
 * on the camera. The test maps a library's segments at their load address in Unicorn
 * (so every pointer the resolver follows is a real address, as in im.elf's process),
 * fills one rs_box with the /proc/self/maps text of that layout and the query, and calls
 * rs_arm_entry(box). Built with the mod's flags:
 *
 *   arm-linux-gnueabi-gcc <build_wsl.sh flags> -Imods/wifisync -c wifisync_resolver.c test_resolver_arm.c
 *   arm-linux-gnueabi-ld --build-id=none -Ttext=0x40000000 -e rs_arm_entry *.o -o resolver_arm.elf
 */
#include "wifisync_resolver.h"

#define RS_BOX_MAPS 8192u

typedef struct {
    uint32_t kind;                 /* 1 libmpr.so, 2 libInfraFsys.so, 3 im.elf, 4 libbackup.so */
    uint32_t maps_len;
    uint32_t has_jump, libc_lo, libc_hi;
    uint8_t  orig[12], jump[12];
    char     path[64];
    uint32_t out[32];              /* rc_open, rc, dyn_form, bias, then per kind (see below) */
    char     maps[RS_BOX_MAPS];
} rs_box;

__attribute__((used)) uint32_t rs_arm_entry(rs_box *b) {
    rs_image img;
    uint32_t s = 0, e, rc, k;
    for (k = 0; k < 32u; k++) b->out[k] = 0;
    rs_image_init(&img);
    for (e = 0; e <= b->maps_len && e <= RS_BOX_MAPS; e++) {
        if (e == b->maps_len || e == RS_BOX_MAPS || b->maps[e] == '\n') {
            if (e > s) {
                rc = rs_maps_line(&img, b->maps + s, e - s, b->path);
                if (rc) {
                    b->out[0] = b->out[1] = rc;
                    return rc;
                }
            }
            s = e + 1u;
        }
    }
    rc = rs_elf_open(&img, b->kind == 3u ? RS_ET_EXEC : RS_ET_DYN);
    b->out[0] = rc;
    b->out[2] = img.dyn_form;
    b->out[3] = img.bias;
    if (rc) {
        b->out[1] = rc;
        return rc;
    }
    if (b->kind == 1u) {
        rs_conput cp;
        rc = rs_conput_resolve(&img, b->orig, b->has_jump ? b->jump : 0, &cp);
        b->out[4] = cp.site;
        b->out[5] = cp.size;
        b->out[6] = cp.site_state;
        b->out[7] = cp.literal_word;
        b->out[8] = cp.literal_form;
        b->out[9] = cp.literal_target;
        b->out[10] = cp.fnv;
    } else if (b->kind == 2u) {
        rs_fsys fs;
        rc = rs_fsys_resolve(&img, &fs);
        for (k = 0; k < RS_FSYS_FNS; k++) b->out[4 + k] = fs.addr[k];
        b->out[10] = fs.family;
        b->out[11] = fs.fn;
        b->out[12] = fs.why;
    } else if (b->kind == 3u) {
        rs_suspend sp;
        rc = rs_suspend_resolve(&img, b->libc_lo, b->libc_hi, &sp);
        b->out[4] = sp.path;
        b->out[5] = sp.literal;
        b->out[6] = sp.ldr;
        b->out[7] = sp.open_slot;
        b->out[8] = sp.close_slot;
        b->out[9] = sp.write_slot;
        b->out[10] = sp.open_plt;
        b->out[11] = sp.close_plt;
        b->out[12] = sp.open_state;
        b->out[13] = sp.close_state;
        b->out[14] = sp.step;
    } else if (b->kind == 4u) {
        rs_sym sym;
        rc = rs_backup_resolve(&img, &sym);
        b->out[4] = sym.value;
        b->out[5] = sym.size;
    } else {
        rc = RS_E_ARG;
    }
    b->out[1] = rc;
    return rc;
}
