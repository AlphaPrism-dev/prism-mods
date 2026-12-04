/* WiFiSync: the Wi-Fi power pin (WL_REG_ON) read from the running camera.
 *
 * Sony's libWlanResource.so (initializePort_bcm4339, setPortToStartWlan_bcm4339,
 * setPortToStopWlan_bcm4339, the same on the seven 32-bit firmware sets read) takes
 * the pin from two Backup properties: the GPIO group is the low byte of
 * Backup_read_4Byte(0x00F905ED), the bit the low byte of Backup_read_4Byte(0x00F905EE);
 * it skips the GPIO ioctl when either byte is 0xFF. This unit does the same, with
 * stricter checks: any doubt is a reason code, never a guess.
 *
 * Only those two IDs are ever read: they are compile-time constants here and no
 * function takes an ID.
 *
 * Backup_read_4Byte (libbackup.so, exported, 48 bytes, Thumb; im.elf links
 * libbackup.so directly): uint32_t Backup_read_4Byte(uint32_t id), AAPCS. It sends one
 * synchronous message to Sony's backup service (backup_sync_msg: an OSAL message
 * allocated with wait, sent with osal_snd_sync_msg, freed) and returns the 4-byte
 * value of the reply, or 0xFFFFFFFF when the message could not be allocated or sent.
 * There is no timeout: the caller blocks until the service answers. Call it once per
 * ON, from the thread ws_on() runs on, never from the worker thread.
 *
 * No libc, no heap, no division, no pointer in a static table: it builds into the
 * mod with the mod's flags. The resolver (wifisync_resolver.[ch]) is reached only
 * through ws_pin_lookup (wifisync_pin_rs.c adapts it). Design notes:
 * mods/wifisync/README.md, "Wi-Fi power pin from the camera".
 */
#ifndef WIFISYNC_PIN_H
#define WIFISYNC_PIN_H

#include <stdint.h>

/* The two Backup properties Sony reads for WL_REG_ON, and nothing else. */
#define WS_PIN_ID_GROUP 0x00F905EDu
#define WS_PIN_ID_BIT   0x00F905EEu

/* What the mod drives today on every profile (wifisync_mod.c WLAN_GPIO_GROUP/BIT). */
#define WS_PIN_KNOWN_GROUP 9u
#define WS_PIN_KNOWN_BIT   18u

/* The code that runs when the mod calls Backup_read_4Byte: the function and the
 * helper it calls, by exact name, size and 32-bit FNV-1a of all their bytes. Equal on
 * the seven 32-bit sets read (ILCE-6400 8.2.5.7 and 8.2.6.0, ILCE-6100, ILCE-6400A,
 * ILCE-7RM3A, ILCE-7C, ZV-E10); test_wifisync_pin_unicorn.py recomputes them from the
 * firmware files. Any other code is refused before the first call. */
#define WS_PIN_FN_NAME      "Backup_read_4Byte"
#define WS_PIN_FN_SIZE      48u
#define WS_PIN_HELPER_NAME  "backup_sync_msg"
#define WS_PIN_HELPER_SIZE  228u
#ifndef WS_PIN_FN_FNV        /* the host test sets its own, for synthetic bytes */
#define WS_PIN_FN_FNV       0x5dd7bef0u
#endif
#ifndef WS_PIN_HELPER_FNV
#define WS_PIN_HELPER_FNV   0x893e0a16u
#endif
/* The value Backup_read_4Byte returns when the service did not answer. */
#define WS_PIN_NO_ANSWER    0xFFFFFFFFu

/* ------------------------------------------------------------ reason codes */
#define WS_PIN_OK                 0u
#define WS_PIN_E_ARG              1u   /* null pointer or unknown mode */
#define WS_PIN_E_LOOKUP           2u   /* the lookup refused Backup_read_4Byte (its own reason: lookup_why) */
#define WS_PIN_E_FN_SIZE          3u   /* Backup_read_4Byte is not 48 bytes */
#define WS_PIN_E_FN_CODE          4u   /* no Thumb bit, bytes not readable, or not the known code */
#define WS_PIN_E_HELPER           5u   /* backup_sync_msg: refused by the lookup, other size or other code */
#define WS_PIN_E_NO_ANSWER        6u   /* a word is 0xFFFFFFFF: the service did not answer */
#define WS_PIN_E_UNSET            7u   /* a low byte is 0xFF: Sony leaves the pin alone then */
#define WS_PIN_E_WIDE             8u   /* a word above 0xFF: Sony would keep the low byte, we do not guess */
#define WS_PIN_E_BIT_RANGE        9u   /* bit above 31: no such bit in a 32-bit port */
#define WS_PIN_E_ZERO            10u   /* group 0 and bit 0: an empty value, not a pin */
#define WS_PIN_E_CFG_ABSENT      11u   /* no wl_reg_on= line (not an error by itself) */
#define WS_PIN_E_CFG_FORM        12u   /* wl_reg_on= is not a valid "group,bit" in decimal */
#define WS_PIN_E_CFG_TWICE       13u   /* two wl_reg_on= lines */
#define WS_PIN_E_CFG_DIFFERS     14u   /* wl_reg_on= differs from the camera's pin (CAMERA) or the profile's (SHADOW) */
#define WS_PIN_E_PROFILE_DIFFERS 15u   /* the profile's pin differs from the camera's, or from the card's in use */
#define WS_PIN_E_NONE            16u   /* no usable pin: ON refused */
#define WS_PIN_E_NOT_READ        17u   /* the camera was not asked (no lookup given) */
#define WS_PIN_E_COUNT           18u

/* ------------------------------------------------------------ values */
typedef struct {
    uint32_t group, bit;     /* valid when why == WS_PIN_OK */
    uint32_t why;
} ws_pin_value;

/* Backup_read_4Byte as libbackup.so exports it. */
typedef uint32_t (*ws_pin_read_fn)(uint32_t id);

typedef struct {
    uint32_t fn;             /* camera address of Backup_read_4Byte, Thumb bit set (0: not found) */
    uint32_t lookup_why;     /* the lookup's own reason when v.why is E_LOOKUP or E_HELPER */
    uint32_t reads;          /* calls made: 0, or 2 (group then bit) */
    uint32_t raw_group;      /* the two words as returned */
    uint32_t raw_bit;
    ws_pin_value v;          /* the derived pin, or the reason there is none */
} ws_pin_camera;

/* How the unit finds Sony's functions in the mapped libbackup.so. `func`: an exported
 * function by exact name, its camera address (Thumb bit set) and st_size; returns 0,
 * or the lookup's reason (never 0 on a refusal). `bytes`: n bytes readable at camera
 * address addr, or 0. wifisync_pin_rs.c fills it from the resolver. */
typedef struct {
    void *ctx;
    uint32_t (*func)(void *ctx, const char *name, uint32_t *addr, uint32_t *size);
    const uint8_t *(*bytes)(void *ctx, uint32_t addr, uint32_t n);
} ws_pin_lookup;

/* ------------------------------------------------------------ the camera's pin */
/* Sony's derivation, stricter: group = raw_group, bit = raw_bit when both are a byte,
 * not 0xFF, bit <= 31 and not both 0. Checked in that order: E_NO_ANSWER, E_WIDE,
 * E_UNSET, E_BIT_RANGE, E_ZERO. */
uint32_t ws_pin_derive(uint32_t raw_group, uint32_t raw_bit, ws_pin_value *out);
/* Backup_read_4Byte by name, 48 bytes of the known code, and backup_sync_msg by name,
 * 228 bytes of the known code. *fn: its camera address with the Thumb bit. Calls nothing. */
uint32_t ws_pin_find(const ws_pin_lookup *lk, uint32_t *fn, uint32_t *lookup_why);
/* Not read yet: v.why = WS_PIN_E_NOT_READ, everything else 0. */
void ws_pin_camera_init(ws_pin_camera *c);
/* Exactly two calls, fn(WS_PIN_ID_GROUP) then fn(WS_PIN_ID_BIT), then ws_pin_derive.
 * Leaves fn and lookup_why as they are. */
uint32_t ws_pin_read(ws_pin_read_fn fn, ws_pin_camera *out);

/* ------------------------------------------------------------ the card's pin */
/* One wl_reg_on= value: "group,bit" in decimal (e.g. "9,18"), nothing else; the same
 * checks as the camera's (group a byte not 0xFF, bit <= 31, not both 0). Any refusal
 * is E_CFG_FORM, so a log line never mixes up the card's value with the camera's. */
uint32_t ws_pin_cfg_value(const char *v, uint32_t n, ws_pin_value *out);
/* The wl_reg_on= line of a wifisync.cfg text, read with ws_parse_cfg's line rules
 * (leading blanks, '#' comments, trailing '\r' and spaces); E_CFG_ABSENT when there is
 * none, E_CFG_TWICE when there are two. */
uint32_t ws_pin_cfg_scan(const char *text, uint32_t len, ws_pin_value *out);

/* ------------------------------------------------------------ the decision */
/* SHADOW: the profile's pin is used, as today; the camera's is read, compared and
 * logged; a valid camera pin that differs refuses ON (a camera that gives none does
 * not). CAMERA: the camera's pin is used; wl_reg_on= when the camera gives none; else
 * ON refused. In both, a wl_reg_on= line that is malformed, doubled or differs from the
 * pin in use refuses ON, and so does a profile that differs from it. */
#define WS_PIN_MODE_SHADOW 1u
#define WS_PIN_MODE_CAMERA 2u

#define WS_PIN_SRC_NONE    0u
#define WS_PIN_SRC_CAMERA  1u
#define WS_PIN_SRC_CFG     2u
#define WS_PIN_SRC_PROFILE 3u

#define WS_PIN_SHADOW_SAME       0u
#define WS_PIN_SHADOW_DIFFERS    1u
#define WS_PIN_SHADOW_NO_CAMERA  2u   /* the camera gave no pin */
#define WS_PIN_SHADOW_NO_PROFILE 3u   /* the camera gave one, there is no profile to compare */

typedef struct {
    uint32_t mode;
    uint32_t group, bit;     /* the pin to drive, when why == WS_PIN_OK */
    uint32_t source;         /* WS_PIN_SRC_* */
    uint32_t why;            /* WS_PIN_OK, or why ON is refused */
    uint32_t shadow;         /* WS_PIN_SHADOW_*: the camera's pin against the profile's */
} ws_pin_decision;

/* cam, cfg and profile may be 0 (absent); a profile with why != OK counts as absent. */
uint32_t ws_pin_decide(uint32_t mode, const ws_pin_camera *cam, const ws_pin_value *cfg,
                       const ws_pin_value *profile, ws_pin_decision *out);

/* One log line per fact (platform_log's shape: a name and a decimal value):
 * pin_camera (reason), pin_raw_group, pin_raw_bit (the two words, when read),
 * pin_lookup (the lookup's reason, when it refused), pin_cfg (reason),
 * pin_cfg_group, pin_cfg_bit, pin_profile_group, pin_profile_bit, pin_shadow,
 * then pin_group, pin_bit, pin_source, or pin_refused (reason). */
typedef void (*ws_pin_log_fn)(void *ctx, const char *name, uint32_t value);
void ws_pin_log(const ws_pin_camera *cam, const ws_pin_value *cfg, const ws_pin_value *profile,
                const ws_pin_decision *d, ws_pin_log_fn log, void *ctx);

/* Short names for logs and tests, "?" when unknown. */
const char *ws_pin_reason_name(uint32_t why);
uint32_t ws_pin_fnv1a(const uint8_t *p, uint32_t n);

#endif
