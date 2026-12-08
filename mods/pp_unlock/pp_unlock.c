/* PictureProfileUnlock (SMOD v2, plain ON/OFF) -- ILCE-6100 FW 1.00
 *
 * RAM-only unlock for Picture Profile on Sony ILCE-6100 (FW 1.00).
 *
 * On ILCE-6100, CautionConfig.so and viewUnified2.so already contain the full
 * Picture Profile UI and av-cam.bin contains the ISP pipeline (E9101).
 * The firmware hides the menu entry at runtime via
 * `CmnForUseMultipleViewStatus::setPictureProfileValidInfo(bool)`
 * (viewUnified2.so +0x413940, ref VA 0x159f9940).
 *
 * This mod:
 *   1. Resolves the live `s_pictureProfileValidInfo` byte in viewUnified2.so's
 *      .bss directly through the function's GOT literal words (+0x10, +0x14),
 *      failing closed if those literals do not match ILCE-6100 FW 1.00.
 *   2. On ON: saves the original flag byte, enables the hook, and sets the
 *      live flag byte to 1.
 *   3. While ON: any subsequent call to `setPictureProfileValidInfo(val)`
 *      records `last_arg = val & 1` and stores 1 instead.
 *   4. On OFF (or battery pull): restores the saved flag byte and removes the
 *      override. No files on /usr, /setting, or Backup.bin are ever touched.
 *
 * Log: /tmp_bt/mods/pp_unlock.log
 */
#include <stdint.h>

#define PP_MAGIC        0x55505041u /* "APPU" */

#if defined(TARGET_A6100)
#define PP_SET_VALID_VA 0x159f9940u /* viewUnified2.so + 0x413940 */
#define PP_W50_EXP      0x00531d60u
#define PP_W54_EXP      0x00003e30u
#else
#error "PictureProfileUnlock currently targets TARGET_A6100 (ILCE-6100 FW 1.00)"
#endif

struct pp_state {
    uint32_t magic;
    uint32_t enabled;
    uint32_t saved_valid;
    uint32_t orig_val;
    uint32_t last_arg;
    uint32_t hook_calls;
    uint32_t apply_count;
    uint32_t last_error;
};

_Static_assert(sizeof(struct pp_state) == 32u, "pp_state must match --bss 32");

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((volatile struct pp_state *)__smod_bss)

/* Reference-layout pointer relocated by MLV2 RLC1 to live viewUnified2.so. */
__attribute__((section(".rodata.pp_ref"), used))
static volatile const uint32_t pp_set_valid_ref = PP_SET_VALID_VA;

static volatile uint8_t *resolve_flag_ptr(uint32_t *err_out) {
    uint32_t fn = pp_set_valid_ref;
    if (!fn) {
        if (err_out) *err_out = 1u;
        return 0;
    }
    uint32_t w50 = *(volatile uint32_t *)(fn + 0x10u);
    uint32_t w54 = *(volatile uint32_t *)(fn + 0x14u);
    if (w50 != PP_W50_EXP || w54 != PP_W54_EXP) {
        if (err_out) *err_out = 2u;
        return 0;
    }
    uint32_t got_base = (fn + 8u) + w50;
    uint32_t flag_addr = *(volatile uint32_t *)(got_base + w54);
    if (!flag_addr) {
        if (err_out) *err_out = 3u;
        return 0;
    }
    return (volatile uint8_t *)flag_addr;
}

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static char *put_str(char *p, const char *s) {
    while (*s) *p++ = *s++;
    return p;
}

static char *put_u32(char *p, uint32_t v) {
    static const char hex[] = "0123456789abcdef";
    int started = 0;
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint32_t nib = (v >> shift) & 0xfu;
        if (nib || started || shift == 0) {
            *p++ = hex[nib];
            started = 1;
        }
    }
    return p;
}

static void write_log(uint32_t on, uint32_t err, uint32_t orig_val) {
    static const char path[] = "/tmp_bt/mods/pp_unlock.log";
    char buf[96];
    char *p = buf;
    p = put_str(p, "pp_unlock on=");
    p = put_u32(p, on);
    p = put_str(p, " err=");
    p = put_u32(p, err);
    p = put_str(p, " orig=");
    p = put_u32(p, orig_val);
    p = put_str(p, " calls=");
    p = put_u32(p, ST->hook_calls);
    *p++ = '\n';
    long fd = sc3(5, (long)path, 0x241, 0644); /* SYS_open O_WRONLY|O_CREAT|O_TRUNC */
    if (fd >= 0) {
        sc3(4, fd, (long)buf, (long)(p - buf)); /* SYS_write */
        sc3(6, fd, 0, 0);                       /* SYS_close */
    }
}

__attribute__((visibility("default")))
void pp_hook(uint32_t val) {
    uint32_t v = val & 1u;
    ST->hook_calls++;
    ST->last_arg = v;
    volatile uint8_t *flag = resolve_flag_ptr(0);
    if (!flag) return;
    if (ST->enabled) {
        *flag = 1u;
    } else {
        *flag = (uint8_t)v;
    }
}

__attribute__((visibility("default")))
int pp_on(void) {
    if (ST->magic != PP_MAGIC) {
        ST->magic = PP_MAGIC;
        ST->enabled = 0u;
        ST->saved_valid = 0u;
        ST->orig_val = 0u;
        ST->last_arg = 0u;
        ST->hook_calls = 0u;
        ST->apply_count = 0u;
        ST->last_error = 0u;
    }
    uint32_t err = 0u;
    volatile uint8_t *flag = resolve_flag_ptr(&err);
    if (!flag) {
        ST->last_error = err;
        write_log(1u, err, 0u);
        return -1;
    }
    if (!ST->saved_valid) {
        ST->orig_val = (uint32_t)(*flag);
        ST->last_arg = ST->orig_val;
        ST->saved_valid = 1u;
    }
    ST->enabled = 1u;
    ST->apply_count++;
    ST->last_error = 0u;
    *flag = 1u;
    write_log(1u, 0u, ST->orig_val);
    return 0;
}

__attribute__((visibility("default")))
int pp_off(void) {
    ST->enabled = 0u;
    uint32_t err = 0u;
    volatile uint8_t *flag = resolve_flag_ptr(&err);
    if (!flag) {
        ST->last_error = err;
        write_log(0u, err, ST->orig_val);
        return -1;
    }
    if (ST->saved_valid) {
        *flag = (uint8_t)(ST->hook_calls ? ST->last_arg : ST->orig_val);
    }
    ST->last_error = 0u;
    write_log(0u, 0u, ST->orig_val);
    return 0;
}
