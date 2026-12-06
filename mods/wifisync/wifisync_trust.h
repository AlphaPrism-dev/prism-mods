/* WiFiSync body identity, validated list and run mode.
 *
 * Pure logic, no I/O. The adapter reads /version.txt and /proc/version and
 * passes their bytes in, then passes what it resolved at ON (WS_RES_* bits)
 * and wifisync.cfg's allow_untested; this unit says how far ON may go:
 *
 *   trust     the (body code, build) pair
 *     camera    passed a supervised session on a real camera
 *     offline   has a profile verified offline: behaves as the profile build
 *     unknown   any other pair, an unreadable body code or build included
 *
 *   mode      what ON does
 *     hooks     the capture hook (a code patch) and, when resolved, the
 *               suspend hook (GOT words) may be written; camera and offline
 *     watcher   no code patch, no GOT write: the card watcher finds new
 *               photos; the Wi-Fi pin and the access point still act
 *     dry_run   unknown pair without allow_untested=1: resolve, verify, log,
 *               write nothing, refuse ON
 *     refused   something ON needs (Fsys, the pin, a radio file) is missing
 *
 * The validated list is one small table keyed by (body code, build), never
 * by addresses. Identity never picks an address or the Wi-Fi power pin.
 *
 * Freestanding, like the core: built into the mod with the same flags.
 */
#ifndef WIFISYNC_TRUST_H
#define WIFISYNC_TRUST_H

#include "wifisync_core.h"

/* Trust levels (ws_trust_decision.trust). */
#define WS_TRUST_UNKNOWN 0u
#define WS_TRUST_OFFLINE 1u
#define WS_TRUST_CAMERA  2u

/* Run modes (ws_trust_decision.mode). */
#define WS_MODE_REFUSED  0u
#define WS_MODE_DRY_RUN  1u
#define WS_MODE_WATCHER  2u
#define WS_MODE_HOOKS    3u

/* Why ON was refused or degraded (ws_trust_decision.reason). */
#define WS_WHY_NONE            0u
#define WS_WHY_DRY_RUN         1u   /* unknown pair, allow_untested not 1 */
#define WS_WHY_ALLOW_UNTESTED  2u   /* unknown pair started by the owner's setting: watcher */
#define WS_WHY_NO_CAPTURE_HOOK 3u   /* trusted pair, capture site not resolved: watcher */
#define WS_WHY_NO_SUSPEND_HOOK 4u   /* trusted pair, suspend writer not resolved */
#define WS_WHY_FSYS            5u   /* refused: the six Fsys entries not resolved */
#define WS_WHY_PIN             6u   /* refused: Wi-Fi power pin not known */
#define WS_WHY_RADIO           7u   /* refused: no radio settings file */

/* What the adapter resolved and verified at ON, before writing anything. */
#define WS_RES_FSYS     0x01u       /* the six Fsys entries (needed by any ON) */
#define WS_RES_CAPTURE  0x02u       /* ConPutWriteStill: the capture hook could be written */
#define WS_RES_SUSPEND  0x04u       /* the /sys/power/state writer: the suspend hook could be */
#define WS_RES_PIN      0x08u       /* the Wi-Fi power pin (needed by any ON) */
#define WS_RES_RADIO    0x10u       /* a radio settings file (needed by any ON) */
#define WS_RES_NEEDED   (WS_RES_FSYS | WS_RES_PIN | WS_RES_RADIO)

/* /version.txt as read (ws_identity.sys_state). */
#define WS_SYS_MISSING  0u          /* not readable */
#define WS_SYS_OK       1u          /* <digits>_<letters, digits, '.', '_', '-'>, under WS_ID_SYSVER */
#define WS_SYS_ODD      2u          /* readable, another shape (the body code may still be set) */

/* Where the build came from (ws_identity.build_src). */
#define WS_BUILD_NONE   0u
#define WS_BUILD_KERNEL 1u          /* "Sony CE Linux <build>" in /proc/version */
#define WS_BUILD_SYSVER 2u          /* the banner gave none; /version.txt is a listed firmware's */

/* Why /proc/version gave no build (ws_identity.build_why; 0 = it gave one). */
#define WS_KVER_UNREADABLE 1u
#define WS_KVER_NO_TAG     2u       /* no "Sony CE Linux " in the bytes read */
#define WS_KVER_CUT        3u       /* the build runs to the end of the bytes read, or is not N.N[.N[.N]] */
#define WS_KVER_CONFLICT   4u       /* two "Sony CE Linux" builds that differ */

/* Bytes to read: the banner names the build about 100 bytes in. */
#define WS_ID_SYS_READ   64u
#define WS_ID_KVER_READ  256u

typedef struct ws_identity {
    uint32_t body_code;                      /* 0 unknown */
    uint32_t sys_state;                      /* WS_SYS_* */
    uint32_t sys_len;                        /* length of /version.txt's first line */
    uint32_t build_src;                      /* WS_BUILD_* */
    uint32_t build_why;                      /* WS_KVER_*, 0 when the banner gave the build */
    char     system_version[WS_ID_SYSVER];   /* "" unless WS_SYS_OK */
    char     build[WS_ID_BUILD];             /* "" unknown */
    char     name[WS_ID_NAME];               /* display only, "" not in the table */
} ws_identity;

typedef struct ws_trust_decision {
    uint32_t trust;          /* WS_TRUST_* */
    uint32_t mode;           /* WS_MODE_* */
    uint32_t reason;         /* WS_WHY_* */
    uint32_t on_allowed;     /* 1: ON goes on (worker, Wi-Fi pin, access point) */
    uint32_t capture_hook;   /* 1: the ConPutWriteStill patch may be written */
    uint32_t suspend_hook;   /* 1: im.elf's open/close GOT words may be written */
    uint32_t card_watcher;   /* 1: no capture hook; the card watcher finds new photos */
} ws_trust_decision;

/* Parse the identity. `sys` holds sys_len bytes read from /version.txt,
 * `kver` kver_len bytes of /proc/version; NULL for a file that could not be
 * read. Never reads past a length or a NUL. */
void ws_identity_parse(ws_identity *id, const char *sys, uint32_t sys_len,
                       const char *kver, uint32_t kver_len);

/* The trust level of a (body code, build) pair; unknown for 0 or "". */
uint32_t ws_trust_lookup(uint32_t body_code, const char *build);

/* Display name of a body code ("ILCE-6400"), "" when not in the table. */
const char *ws_body_name(uint32_t body_code);

/* The decision for a trust level, allow_untested (only 1 enables) and the
 * WS_RES_* bits. ws_trust_decide() looks the identity up first. */
void ws_trust_mode(ws_trust_decision *d, uint32_t trust, uint32_t allow_untested, uint32_t resolved);
void ws_trust_decide(ws_trust_decision *d, const ws_identity *id, uint32_t allow_untested,
                     uint32_t resolved);

/* 1 when the BLE provisioning helper may start: ble_prov=1 in wifisync.cfg
 * and a (body, build) pair that passed a supervised session on a real camera
 * (WS_TRUST_CAMERA). The helper calls Sony's Bluetooth library by symbol name
 * with structure layouts taken on trust, and replaces Sony's GATT callback:
 * an offline-verified profile says nothing about those. */
uint32_t ws_ble_prov_allowed(uint32_t ble_prov, uint32_t trust);

/* Names as /status and the log write them. */
const char *ws_trust_name(uint32_t trust);
const char *ws_mode_name(uint32_t mode);
const char *ws_reason_name(uint32_t reason);   /* "" for WS_WHY_NONE */

/* The /status fields (ws_server.ident), after ws_init(). */
void ws_trust_status_fill(ws_trust_status *st, const ws_identity *id, const ws_trust_decision *d,
                          uint32_t allow_untested);

/* The ON log, through `log` (the adapter's platform log): at most six lines,
 * nothing an owner would not send back (no MAC, serial number or SSID):
 *   sys_<system version> <body code>     or sys_missing 0, sys_odd <line length>
 *   os_build_unknown <why>               only when no build was found
 *   os_build_from_sys <why>              only when the build came from /version.txt
 *   resolved <WS_RES_* bits>
 *   allow_untested <0|1>
 *   <trust>_<mode>_<build or none> <body code>    the summary line
 *   why_<reason> <WS_RES_* bits>         only when refused or degraded */
void ws_trust_log(const ws_identity *id, const ws_trust_decision *d, uint32_t allow_untested,
                  uint32_t resolved, void (*log)(void *ctx, const char *msg, uint32_t value),
                  void *ctx);

/* The validated list, for tests and tools: row i's pair and level, 0 past the end. */
uint32_t ws_trust_rows(void);
uint32_t ws_trust_row(uint32_t i, uint32_t *body_code, const char **build, const char **system_version);

#endif /* WIFISYNC_TRUST_H */
