/* Cortex-A5 Thumb driver for test_wifisync_pin_unicorn.py: the pin unit, its resolver
 * adapter and the resolver, built with the mod's flags, run in Unicorn against a real
 * libbackup.so mapped as the dynamic linker would. The test writes ws_pin_io (the
 * mappings of libbackup.so, the mode, the profile's pin, a wifisync.cfg text), calls
 * ws_pin_arm_main, and reads the results back. Not part of the mod. */
#include "wifisync_pin_rs.h"

#define PIN_IO_MAGIC 0x50494e31u   /* "PIN1" */
#define PIN_IO_MAPS  8u
#define PIN_IO_LOGS  32u

typedef struct {
    uint32_t magic;
    uint32_t nmaps;
    struct { uint32_t addr, len, flags, off; } map[PIN_IO_MAPS];
    uint32_t mode;
    uint32_t prof_group, prof_bit, prof_why;
    uint32_t cfg_len;
    char cfg[256];
    /* results */
    uint32_t add_rc, open_rc, dyn_form, bias;
    uint32_t cam_why, cam_fn, cam_lookup_why, cam_reads, cam_raw_group, cam_raw_bit, cam_group, cam_bit;
    uint32_t cfg_why, cfg_group, cfg_bit;
    uint32_t d_why, d_group, d_bit, d_source, d_shadow;
    uint32_t log_count;
    struct { char name[24]; uint32_t value; } log[PIN_IO_LOGS];
} pin_io;

pin_io ws_pin_io __attribute__((used));

static void log_cb(void *ctx, const char *name, uint32_t value) {
    pin_io *io = (pin_io *)ctx;
    uint32_t i = io->log_count, k;
    if (i < PIN_IO_LOGS) {
        for (k = 0; k + 1u < sizeof(io->log[0].name) && name[k]; k++) io->log[i].name[k] = name[k];
        io->log[i].name[k] = 0;
        io->log[i].value = value;
    }
    io->log_count = i + 1u;
}

__attribute__((used)) uint32_t ws_pin_arm_main(void) {
    pin_io *io = &ws_pin_io;
    rs_image img;
    ws_pin_camera cam;
    ws_pin_value cfg, prof;
    ws_pin_decision d;
    uint32_t i, rc = RS_OK;
    if (io->magic != PIN_IO_MAGIC) return 0xDEADu;
    rs_image_init(&img);
    for (i = 0; i < io->nmaps && i < PIN_IO_MAPS && rc == RS_OK; i++)
        rc = rs_image_add_region(&img, io->map[i].addr, io->map[i].len, io->map[i].flags, io->map[i].off,
                                 (const uint8_t *)(uintptr_t)io->map[i].addr);
    io->add_rc = rc;
    if (rc == RS_OK) rc = rs_elf_open(&img, RS_ET_DYN);
    io->open_rc = rc;
    io->dyn_form = img.dyn_form;
    io->bias = img.bias;
    (void)ws_pin_rs_read(&img, rc, &cam, log_cb, io);
    (void)ws_pin_cfg_scan(io->cfg, io->cfg_len, &cfg);
    prof.group = io->prof_group;
    prof.bit = io->prof_bit;
    prof.why = io->prof_why;
    (void)ws_pin_decide(io->mode, &cam, &cfg, &prof, &d);
    ws_pin_log(&cam, &cfg, &prof, &d, log_cb, io);
    io->cam_why = cam.v.why;
    io->cam_fn = cam.fn;
    io->cam_lookup_why = cam.lookup_why;
    io->cam_reads = cam.reads;
    io->cam_raw_group = cam.raw_group;
    io->cam_raw_bit = cam.raw_bit;
    io->cam_group = cam.v.group;
    io->cam_bit = cam.v.bit;
    io->cfg_why = cfg.why;
    io->cfg_group = cfg.group;
    io->cfg_bit = cfg.bit;
    io->d_why = d.why;
    io->d_group = d.group;
    io->d_bit = d.bit;
    io->d_source = d.source;
    io->d_shadow = d.shadow;
    return 0x600Du;
}
