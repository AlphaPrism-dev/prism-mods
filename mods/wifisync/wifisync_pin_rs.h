/* WiFiSync: the pin unit (wifisync_pin.[ch]) over the resolver (wifisync_resolver.[ch]).
 * The only file of the pin unit that knows the resolver's types; built only together
 * with it. */
#ifndef WIFISYNC_PIN_RS_H
#define WIFISYNC_PIN_RS_H

#include "wifisync_pin.h"
#include "wifisync_resolver.h"

/* The mapped libbackup.so, as the mod sees it in /proc/self/maps. */
#define WS_PIN_LIB_PATH "/usr/lib/libbackup.so"

/* A ws_pin_lookup over `img`: libbackup.so, opened with rs_elf_open(img, RS_ET_DYN).
 * Names go through rs_func (defined global STT_FUNC, Thumb bit, 2-aligned, in one
 * readable executable mapping); bytes are read only inside one readable mapping. */
void ws_pin_rs_lookup(const rs_image *img, ws_pin_lookup *out);

/* The camera's pin. open_rc is what building `img` returned (rs_maps_line for each
 * line of /proc/self/maps with WS_PIN_LIB_PATH, then rs_elf_open(img, RS_ET_DYN)): not
 * RS_OK gives WS_PIN_E_LOOKUP with that reason, and nothing is called. Else ws_pin_find
 * on `img`, then, only when both functions are the known code, ws_pin_read through
 * Backup_read_4Byte. `log` (may be 0) gets "pin_read_start" just before the first call,
 * so a call that never returns shows in the log. Run once per ON, from the thread
 * ws_on() runs on. img 0: WS_PIN_E_NOT_READ. */
uint32_t ws_pin_rs_read(const rs_image *img, uint32_t open_rc, ws_pin_camera *out,
                        ws_pin_log_fn log, void *ctx);

#endif
