/* WiFiSync: 5 GHz background .JPG/.ARW transfer in Sony's im.elf. One package for every
 * camera profile (camera_profiles/: ILCE-6400 8.2.5.7 and 8.2.6.0, ILCE-6400A, ILCE-6100,
 * ILCE-6600, ILCE-7M3, ILCE-7RM3A, and the ILCE-7C and ZV-E10 on offline proof only).
 *
 * SMOD v2 mod (RAM-only). Responsibilities:
 *   - one ON/OFF row in the MLV2 Mods tab plus a SMNU submenu for the AP
 *     channel/width and standby mode;
 *   - ConPutWriteStill interposition: O(1) capture notification;
 *   - a single worker thread (SYS_clone) that owns the HTTP server, the
 *     read-only Sony Fsys scan/CRC pass and the power state machine;
 *   - 5 GHz AP control through /tmp_bt/wifisync/ap.sh (stock bcmdhd +
 *     wpa_supplicant + dhcpd), with the WL_REG_ON GPIO ioctl done in C.
 *
 * Safety boundaries:
 *   - no /dev/mem, no flash access, no SD mount;
 *   - every written path is under /tmp_bt/wifisync/;
 *   - config and the AP script are read from A:/mods/ read-only;
 *   - one package for several bodies and firmware builds: at ON the body is
 *     read from /version.txt and the running libmpr.so and libInfraFsys.so
 *     are fingerprinted (size + FNV-1a of the first 4 KiB); the first camera
 *     profile of that body with those libraries is used
 *     (camera_profiles/<id>.json -> wifisync_camera_profiles.h); with none,
 *     ON is refused (camera_profile_none);
 *   - Fsys entry points and the ConPutWriteStill site are identity-checked
 *     (profile offsets, FNV-1a of the bytes there) before use;
 *   - the WL_REG_ON GPIO pin is the profile's; a profile without one gets
 *     no ON (on_refused_wl_reg_on);
 *   - any failed check leaves the mod OFF (fail-closed).
 *
 * The universal mod (the universal-mod study, stages 3 to 7), on top:
 *   - at ON the resolver (wifisync_resolver.c) also finds every address
 *     itself in the running camera, by name in the mapped libraries and
 *     im.elf, each checked against a masked signature or its own structure;
 *     the Wi-Fi power pin is read the way Sony reads it (wifisync_pin.c);
 *   - resolver=shadow (default): the camera profile decides as before, and
 *     any difference between it and the resolver refuses ON; resolver=decide:
 *     the resolver's addresses are used (the capture hook through the
 *     generic trampoline, wifisync_trampoline.c), the profile only compared;
 *   - the body identity and the validated list (wifisync_trust.c) say how
 *     far ON may go: hooks, card watcher, a dry run that writes nothing, or
 *     refused.
 */
#include <stdint.h>

#include "wifisync_core.h"
#include "wifisync_camera_profiles.h"
#include "wifisync_resolver.h"      /* before the trampoline: its adapter to the resolver */
#include "wifisync_trampoline.h"
#include "wifisync_trust.h"
#include "wifisync_pin_rs.h"

/* ------------------------------------------------------------ camera profiles */

#ifndef WS_CAMERA_PROFILES              /* the host shim points these at its own copies */
#define WS_CAMERA_PROFILES ws_camera_profiles
#endif
#define WS_CAMERA_PROFILE_N (sizeof(WS_CAMERA_PROFILES) / sizeof(WS_CAMERA_PROFILES[0]))

#define LIBMPR_PATH  "/usr/lib/libmpr.so"
#define LIBFSYS_PATH "/usr/lib/libInfraFsys.so"
/* The root file system's version file, e.g. "38111_03.2019052701": the digits
 * before "_" name the body (38111 ILCE-6400, 38115 ILCE-6100, 38117
 * ILCE-6400A, 37161 ILCE-7RM3A). Two bodies can share library fingerprints
 * (the ILCE-6100 and ILCE-6400 8.2.6.0 do), so a profile is used only on its
 * own body. */
#define VERSION_PATH "/version.txt"

/* The capture trampolines of wifisync_hook.S, one per profile, in table order:
 * ws_capture_hooks[i] is the offset of trampoline i from ws_capture_hooks
 * (the assembler counts the Thumb bit in; | 1u keeps it either way). */
#ifndef WS_CAPTURE_HOOK_ADDR
extern const uint32_t ws_capture_hooks[] __attribute__((visibility("hidden")));
#define WS_CAPTURE_HOOK_ADDR(i) (((uint32_t)ws_capture_hooks + ws_capture_hooks[i]) | 1u)
#endif

/* The 12 bytes of MprMonCtrl::ConPutWriteStill that the capture hook replaces
 * and every trampoline replays: push.w {r4-r8, lr}; mov r5, r1; add r7, sp,
 * #0; mov r4, r0; ldr r1, [pc, #0x100]. A profile is usable only when its
 * capture site hashes as these (the header generator checks it; ON checks the
 * running bytes against them), and OFF writes them back. */
static const uint8_t ws_con_put_orig[12] = {
    0x2d, 0xe9, 0xf0, 0x41, 0x0d, 0x46, 0x00, 0xaf, 0x04, 0x46, 0x40, 0x49 };
/* The jump the capture hook writes there: ldr.w pc, [pc, #4]; nop; nop; then
 * the trampoline's address (Mod Loader v2's 12-byte template, pack_mod_v2). */
static const uint8_t ws_jump_head[8] = { 0xdf, 0xf8, 0x04, 0xf0, 0x00, 0xbf, 0x00, 0xbf };
#define WS_CAPTURE_LEN 12u

/* ------------------------------------------------------------ raw syscalls */

#define SYS_exit        1
#define SYS_fork        2
#define SYS_read        3
#define SYS_write       4
#define SYS_open        5
#define SYS_close       6
#define SYS_unlink      10
#define SYS_rename      38
#define SYS_kill        37
#define SYS_setpgid     57
#define SYS_sched_setscheduler 156
#define SYS_sched_getscheduler 157
#define SYS_sched_getparam     155
#define SYS_setpriority 97
#define SYS_lseek       19
#define SYS_ioctl       54
#define SYS_chmod       15
#define SYS_mkdir       39
#define SYS_wait4       114
#define SYS_clone       120
#define SYS_execve      11
#define SYS_nanosleep   162
#define SYS_poll        168
#define SYS_mmap2       192
#define SYS_clock_gettime 263
#define SYS_prctl       172
#define SYS_syslog      103
#define SYS_socket      281
#define SYS_bind        282
#define SYS_listen      284
#define SYS_accept      285
#define SYS_sendto      290
#define SYS_recvfrom    292
#define SYS_setsockopt  294
#define SYS_getsockopt  295
#define SYS_mprotect    125
#define SYS_sched_setaffinity 241
#define SYS_sched_getaffinity 242
#define ARM_cacheflush  0x0F0002

#define O_RDONLY        0
#define O_WR_APPEND     0x441
#define O_WR_TRUNC      0x241

#define AF_INET         2
#define SOCK_STREAM     1
#define SOL_SOCKET      1
#define SO_REUSEADDR    2
#define POLLIN          1
#define MSG_NOSIGNAL    0x4000
#define MSG_DONTWAIT    0x40
#define POLLOUT         4

#define CLONE_VM        0x00000100
#define CLONE_FS        0x00000200
#define CLONE_FILES     0x00000400
#define CLONE_SIGHAND   0x00000800
#define CLONE_THREAD    0x00010000
#define CLONE_SYSVSEM   0x00040000
#define CLONE_FLAGS     (CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM)

struct sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;      /* network order */
    uint32_t sin_addr;      /* network order */
    uint8_t  pad[8];
};

struct pollfd_ {
    int fd;
    short events;
    short revents;
};

struct timespec_ {
    int32_t tv_sec;
    int32_t tv_nsec;
};

#ifdef WS_ADAPTER_SHIM
/* Host shim build (mods/wifisync/test_adapter_shim*.c): every raw syscall,
 * the clone and the barriers go to the shim's emulator instead. */
int  ws_shim_svc(int n, int a, int b, int c, int d, int e, int f);
int  ws_shim_clone(void (*fn)(void), uint32_t stack_top);
void ws_shim_dmb(void);
static int sc3(int n, int a, int b, int c) { return ws_shim_svc(n, a, b, c, 0, 0, 0); }
static int sc4(int n, int a, int b, int c, int d) { return ws_shim_svc(n, a, b, c, d, 0, 0); }
static int sc6(int n, int a, int b, int c, int d, int e, int f) { return ws_shim_svc(n, a, b, c, d, e, f); }
#define WS_DMB() ws_shim_dmb()
#else
#define WS_DMB() __asm__ volatile("dmb" ::: "memory")
static inline int sc3(int n, int a, int b, int c) {
    register int r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register int r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static inline int sc4(int n, int a, int b, int c, int d) {
    register int r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register int r3 __asm__("r3") = d, r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r7) : "memory");
    return r0;
}

static inline int sc6(int n, int a, int b, int c, int d, int e, int f) {
    register int r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register int r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register int r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7)
                     : "memory");
    return r0;
}
#endif

static int ml_open(const char *path, int flags) { return sc3(SYS_open, (int)path, flags, 0); }
static int ml_read(int fd, void *buf, uint32_t n) { return sc3(SYS_read, fd, (int)buf, (int)n); }
static int ml_write(int fd, const void *buf, uint32_t n) { return sc3(SYS_write, fd, (int)buf, (int)n); }
static int ml_close(int fd) { return sc3(SYS_close, fd, 0, 0); }
static void ml_exit(int code) { (void)sc3(SYS_exit, code, 0, 0); for (;;) {} }
static int ml_mkdir(const char *path) { return sc3(SYS_mkdir, (int)path, 0755, 0); }

static uint32_t ml_mmap(uint32_t len) {
    int r = sc6(SYS_mmap2, 0, (int)((len + 0xFFFu) & ~0xFFFu), 3 /*RW: a stack, never code*/,
                0x22 /*ANON|PRIV*/, -1, 0);
    return (r < 0) ? 0u : (uint32_t)r;
}

static int ml_write_all(int fd, const void *buf, uint32_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len) {
        int n = ml_write(fd, p, len);
        if (n <= 0) return -1;
        p += n;
        len -= (uint32_t)n;
    }
    return 0;
}

static int write_file(const char *path, const char *data, uint32_t len, int mode) {
    int fd = ml_open(path, O_WR_TRUNC);
    if (fd < 0) return -1;
    if (ml_write_all(fd, data, len) != 0) { ml_close(fd); return -1; }
    ml_close(fd);
    if (mode) (void)sc3(SYS_chmod, (int)path, 0755, 0);
    return 0;
}

static int read_file(const char *path, char *buf, uint32_t cap, uint32_t *out_len) {
    int fd = ml_open(path, O_RDONLY);
    uint32_t len = 0;
    int n;
    if (fd < 0) return -1;
    while (len + 1u < cap) {
        n = ml_read(fd, buf + len, cap - 1u - len);
        if (n <= 0) break;
        len += (uint32_t)n;
    }
    ml_close(fd);
    buf[len] = 0;
    if (out_len) *out_len = len;
    return 0;
}

static uint32_t file_len(const char *path) {
    int fd = ml_open(path, O_RDONLY);
    int r;
    if (fd < 0) return 0;
    r = sc3(SYS_lseek, fd, 0, 2 /*SEEK_END*/);
    ml_close(fd);
    return r < 0 ? 0u : (uint32_t)r;
}

/* /tmp_bt is a 1 MiB tmpfs shared with Sony: the logs the AP writes there
 * (ap.sh's ap.log, wpa_supplicant's wpa.log) are emptied once past 32 KiB.
 * Their writers append (O_APPEND), so they go on at the new end. No fork. */
#ifndef WS_AP_LOG_MAX                      /* the host shim's files are small */
#define WS_AP_LOG_MAX 32768u
#endif
static void ap_log_cap(const char *path) {
    static const char note[] = "[wifisync] log emptied at 32 KiB\n";
    if (file_len(path) > WS_AP_LOG_MAX) {
        int fd = ml_open(path, O_WR_TRUNC);
        if (fd >= 0) {
            (void)ml_write_all(fd, note, (uint32_t)(sizeof(note) - 1u));
            ml_close(fd);
        }
    }
}

static void ap_logs_cap(void) {
    ap_log_cap("/tmp_bt/wifisync/ap.log");
    ap_log_cap("/tmp_bt/wifisync/wpa.log");
}

/* ---- thread creation ---------------------------------------------------- */

static int ml_clone(void (*fn)(void), uint32_t stack_top) {
#ifdef WS_ADAPTER_SHIM
    return ws_shim_clone(fn, stack_top);
#else
    register int r0 __asm__("r0") = CLONE_FLAGS;
    register int r1 __asm__("r1") = (int)stack_top;
    register int r2 __asm__("r2") = 0;
    register int r3 __asm__("r3") = 0;
    register int r4 __asm__("r4") = (int)fn;
    register int r7 __asm__("r7") = SYS_clone;
    __asm__ volatile(
        "svc #0\n\t"
        "cmp r0, #0\n\t"
        "bne 1f\n\t"
        "mov r0, r4\n\t"
        "blx r0\n\t"
        "mov r7, #1\n\t"
        "mov r0, #0\n\t"
        "svc #0\n\t"
        "1:\n\t"
        : "+r"(r0)
        : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7)
        : "memory", "lr", "cc");
    return r0;
#endif
}

/* ---- clock/log ---------------------------------------------------------- */

static uint32_t clock_ms(int id, int *err) {
    struct timespec_ ts;
#ifdef WS_ADAPTER_SHIM
    int r0 = ws_shim_svc(SYS_clock_gettime, id, (int)&ts, 0, 0, 0, 0);
#else
    register int r0 __asm__("r0") = id;
    register int r1 __asm__("r1") = (int)&ts;
    register int r7 __asm__("r7") = SYS_clock_gettime;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r7) : "memory");
#endif
    if (err) *err = r0;
    if (r0 != 0) return 0;
    return (uint32_t)((uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static uint32_t platform_now(void) { return clock_ms(1 /*CLOCK_MONOTONIC*/, 0); }

/* Time that keeps running while the camera sleeps, unlike CLOCK_MONOTONIC:
 * CLOCK_BOOTTIME, or CLOCK_REALTIME on a kernel without it. */
static uint32_t platform_sleep_clock_ms(void) {
    int err = 0;
    uint32_t t = clock_ms(7 /*CLOCK_BOOTTIME*/, &err);
    return err ? clock_ms(0 /*CLOCK_REALTIME*/, 0) : t;
}

static uint32_t platform_now_cb(void *ctx) { (void)ctx; return platform_now(); }

static void log_ring_push(const char *msg, uint32_t value);   /* after WS_STATE below */

/* wifisync.log (tmpfs) stops growing near 64 KiB: one "log_full" line, then
 * nothing more until the file is removed. The RAM ring (/log) keeps going. */
#define WS_LOG_FILE_MAX  65536u
#define WS_LOG_FILE_STOP (WS_LOG_FILE_MAX - 128u)
static uint32_t *log_full_said(void);   /* in the mod state, defined below it */

/* `force`: the line goes to the file even past WS_LOG_FILE_STOP (never past
 * WS_LOG_FILE_MAX): the one just before a call that may not return. */
static void platform_log_line(const char *msg, uint32_t value, int force) {
    char line[96];
    uint32_t i = 0, v = value;
    char digits[10];
    int d = 0;
    int fd;
    log_ring_push(msg, value);                 /* RAM ring, GET /log */
    while (*msg && i + 12 < sizeof(line)) line[i++] = *msg++;
    line[i++] = ' ';
    if (!v) digits[d++] = '0';
    while (v) { digits[d++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (d) line[i++] = digits[--d];
    line[i++] = '\n';
    fd = ml_open("/tmp_bt/mods/wifisync.log", O_WR_APPEND);
    if (fd < 0) return;
    {
        int size = sc3(SYS_lseek, fd, 0, 2 /* SEEK_END */);
        if (size >= 0 && (uint32_t)size >= WS_LOG_FILE_STOP && !(force && (uint32_t)size + i <= WS_LOG_FILE_MAX)) {
            if (!*log_full_said()) (void)ml_write_all(fd, "log_full 0\n", 11u);
            *log_full_said() = 1;
        } else {
            (void)ml_write_all(fd, line, i);
            *log_full_said() = 0;
        }
    }
    ml_close(fd);
}

static void platform_log_raw(const char *msg, uint32_t value) { platform_log_line(msg, value, 0); }
static void platform_log(const char *msg, uint32_t value) { platform_log_raw(msg, value); }
static void platform_log_cb(void *ctx, const char *msg, uint32_t value) {
    (void)ctx;
    platform_log_raw(msg, value);
}

/* ---- Sony Fsys read-only backend --------------------------------------- */

typedef int  (*fsys_open_t)(const char *path, uint32_t *handle, int flags);
typedef int  (*fsys_read_t)(int handle, void *buf, int32_t len);
typedef int  (*fsys_close_t)(int handle);
typedef int  (*fsys_stat_t)(const char *path, void *statbuf);
typedef int  (*fsys_findfirst_t)(const char *pattern, uint32_t attr_mask, void *find_info);
typedef int  (*fsys_findnext_t)(void *find_info);

/* Every writable byte lives in the SMOD v2 bss region mapped after the code,
 * so the mod file stays small and the loader's --bss budget is explicit.
 * Declared as words: the region starts at code_size bytes into a page-aligned
 * mapping, and Mod Loader v2 refuses a code_size that is not a multiple of 4,
 * so it is word-aligned. As bytes, the compiler read and wrote every field
 * byte by byte, and a word shared with another thread (a pgid, a stamp)
 * could be seen half written. */
extern uint32_t __smod_bss[] __attribute__((visibility("hidden")));

/* The images the resolver reads at ON (struct ws_found). */
#define WS_IMG_MPR     0u
#define WS_IMG_FSYS    1u
#define WS_IMG_IM      2u
#define WS_IMG_BACKUP  3u
#define WS_IMG_COUNT   4u

struct ws_mod_state {
    uint32_t   magic;
    uint8_t    cfg[8];              /* SMNU values: [0] standby, [1] width, [2] channel */
    ws_server  srv;
    uint8_t    io[WS_CHUNK_DEFAULT];
    struct {
        fsys_open_t      open;
        fsys_read_t      read;
        fsys_close_t     close;
        fsys_stat_t      stat;
        fsys_findfirst_t find_first;
        fsys_findnext_t  find_next;
        uint32_t         ready;
    } fsys;
    int32_t    listen_fd;
    uint32_t   worker_stack;
    uint32_t   stop_flag;
    uint32_t   worker_running;
    uint32_t   ready;
    uint32_t   saved_ack;
    uint32_t   log_full_said;       /* "log_full" written to wifisync.log */
    uint32_t   saved_acks;          /* srv.acks when state was last saved */
    uint32_t   ap_up;
    uint32_t   standby_deep;
    uint32_t   custom_folder;
    uint32_t   hook_unavail;        /* this ON runs without the suspend hook (another im.elf) */
    uint32_t   relist_left;         /* folder mode: worker listings still to try (ON's was cut) */
    uint32_t   relist_at;           /* platform ms of the next one */
    uint32_t   walk_run_ms;         /* platform ms of the last card-walk pause (any thread) */
    uint32_t   walk_end_said;       /* 1: the code that ended a FindNext walk was logged this ON */
    uint32_t   alive_mono, alive_boot, alive_real;   /* the clocks at the worker's last look
                                    * that saw no sleep (without the hook; see off_sleep_why) */
    uint32_t   disc_max_idx;
    uint32_t   last_cap_seen;
    uint32_t   last_cap_event_ms;
    uint32_t   rediscover_pending;
    uint32_t   worker_tid;
    uint32_t   kmsg_seen;           /* newest kernel SDIO failure stamp already handled */
    volatile uint32_t ap_busy;      /* an ap.sh call is being waited for */
    volatile uint32_t resumed;      /* susp_gen of the suspend im.elf just ended (it closed
                                     * /sys/power/state), 0 none */
    volatile uint32_t susp_gen;     /* pre-suspend teardowns begun, counted on im.elf's thread */
    volatile uint32_t susp_fd;      /* fd + 1 of im.elf's open /sys/power/state, 0 none */
    uint32_t   got_open_orig;       /* im.elf GOT words before our interposition */
    uint32_t   got_close_orig;
    uint32_t   hook_profile;        /* 1 + index of the camera profile whose suspend-hook
                                     * section is in use, 0 none */
    uint32_t   cam_profile;         /* 1 + index of the camera profile chosen at ON, 0 none */
    uint32_t   mpr_base;            /* libmpr.so load base, set with the Fsys entry points */
    uint32_t   capture_hook;        /* 1: our jump is at ConPutWriteStill (this ON wrote or found it) */
    uint32_t   capture_written;     /* this ON wrote at the site but did not read its jump back:
                                     * OFF writes the original bytes back */
    uint32_t   no_capture_site;     /* 1: the profile has no capture site the hook can use: the
                                     * card watcher, the site is never read again nor written */
    uint32_t   capture_plan;        /* the capture hook ON decided: 0 none (card watcher),
                                     * 1 the profile's trampoline, 2 the generic one; written
                                     * last, once everything else of ON went through */
    /* The universal mod: what ON found and decided (zeroed with the rest). */
    uint32_t   site_jump;           /* our jump found at the capture site at ON: 0 none,
                                     * 1 the profile's trampoline, 2 the generic one */
    ws_tramp_plan tplan;            /* resolver=decide: the generic trampoline's site and words
                                     * (tplan.site 0: not prepared) */
    uint32_t   susp_path;           /* the suspend writer in use: its "/sys/power/state", */
    uint32_t   susp_open_got;       /* im.elf's GOT words of open and close (0: no suspend hook) */
    uint32_t   susp_close_got;
    uint32_t   susp_from_profile;   /* 1: those came from the camera profile (resolver=shadow) */
    uint32_t   pin_group, pin_bit;  /* WL_REG_ON in use; 0, 0: none, gpio_mode() refuses */
    char       fw_line[24];         /* the first line of /proc/version as read at ON (/status fw) */
    ws_pin_value pin_cfg;           /* wl_reg_on= of wifisync.cfg */
    ws_pin_camera pin_cam;          /* the pin as the camera gave it */
    ws_pin_decision pin;            /* the pin decided at ON */
    ws_identity ident;              /* /version.txt and /proc/version */
    ws_trust_decision trust;
    ws_resolver_status rsv;         /* copied into srv.rsv after ws_init */
    struct ws_found {               /* the resolver at ON (kept here, off the menu thread's stack) */
        rs_image   img[WS_IMG_COUNT];   /* WS_IMG_*: libmpr.so, libInfraFsys.so, im.elf, libbackup.so */
        uint32_t   open_rc[WS_IMG_COUNT];   /* RS_OK, or why that image could not be read */
        uint32_t   libc_lo, libc_hi;   /* libc's executable mapping (bound GOT words point there) */
        uint32_t   pthread_lo, pthread_hi;   /* libpthread's: its cancellable open and close too */
        rs_fsys    fsys;
        uint32_t   fsys_rc;
        uint32_t   fsys_fn[6];      /* camera addresses of the six entries, as called */
        rs_conput  conput;
        uint32_t   conput_rc;
        uint32_t   site;            /* camera address of ConPutWriteStill */
        rs_suspend susp;
        uint32_t   susp_rc;
        uint32_t   susp_ours;       /* both GOT words already hold our hooks (an ON whose OFF did not run) */
        uint32_t   susp_mixed;      /* only one of them does: not ours to repair */
    } found;
    /* Set by ON once it may start. Mod Loader v2 zeroes this whole state at
     * every ON (load_code), also under a worker that outlived the last OFF:
     * that worker sees session 0 and ends at its next stop check. */
    volatile uint32_t session;
};

#define WS_STATE ((struct ws_mod_state *)__smod_bss)
#define WS_BSS_MAGIC 0x53595357u   /* "WSYS" */

static uint32_t *log_full_said(void) { return &WS_STATE->log_full_said; }

static void log_ring_push(const char *msg, uint32_t value) {
    ws_log_push(&WS_STATE->srv, platform_now(), msg, value);
}

/* The build script reads this 4-byte rodata value to pass the exact --bss
 * budget (linked at 0, so the symbol value is also the file offset). */
__attribute__((used, visibility("hidden")))
const uint32_t ws_bss_size_bytes = (uint32_t)sizeof(struct ws_mod_state);

static int ends_with(const char *s, const char *suffix) {
    uint32_t sl = 0, pl = 0;
    while (s[sl]) sl++;
    while (suffix[pl]) pl++;
    if (sl < pl) return 0;
    for (uint32_t i = 0; i < pl; i++)
        if (s[sl - pl + i] != suffix[i]) return 0;
    return 1;
}

static uint32_t parse_hex_u32(const char *s, uint32_t *advance) {
    uint32_t v = 0, n = 0;
    while (*s) {
        char c = *s++;
        int h;
        if (c >= '0' && c <= '9') h = c - '0';
        else if (c >= 'a' && c <= 'f') h = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') h = c - 'A' + 10;
        else break;
        v = (v << 4) | (uint32_t)h;
        n++;
    }
    if (advance) *advance = n;
    return v;
}

/* Parse one /proc/self/maps line: return the mapping start when the file
 * offset is 0 and the path ends with `suffix`, else 0. */
static uint32_t parse_maps_line(const char *line, const char *suffix) {
    const char *p = line;
    uint32_t adv = 0;
    uint32_t start;
    if (!ends_with(line, suffix)) return 0;
    start = parse_hex_u32(p, &adv);
    p += adv;
    while (*p == '-') p++;
    (void)parse_hex_u32(p, &adv);
    p += adv;
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;       /* perms */
    while (*p == ' ') p++;
    if (*p == '0' && p[1] == '0' && p[2] == '0' && p[3] == '0' &&
        p[4] == '0' && p[5] == '0' && p[6] == '0' && p[7] == '0' &&
        (p[8] == ' ' || p[8] == '\n' || p[8] == 0))
        return start;
    return 0;
}

/* First mapping at file offset 0 of `suffix` in /proc/self/maps. */
static uint32_t find_lib_base(const char *suffix) {
    int fd = ml_open("/proc/self/maps", O_RDONLY);
    char buf[512];
    char line[256];
    uint32_t lp = 0, found = 0;
    int n, i;
    if (fd < 0) return 0;
    while (!found && (n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (i = 0; i < n && !found; i++) {
            char ch = buf[i];
            if (ch == '\n') {
                line[lp] = 0;
                found = parse_maps_line(line, suffix);
                lp = 0;
            } else if (lp + 1u < sizeof(line)) {
                line[lp++] = ch;
            }
        }
    }
    ml_close(fd);
    return found;
}

/* ---- the worker stack, one mapping for the whole camera session ---------
 * Mod Loader v2 zeroes this state at every ON, worker_stack included, so a
 * stack mapped at each ON was never found again (64 KiB of address space per
 * ON, never unmapped). Its address is kept in a file instead, and the
 * mapping carries a cookie in its lowest word (the stack grows down from the
 * top; the deepest worker chain uses about 10 KiB). An ON reuses it only when
 * no worker is alive (checked before), /proc/self/maps still shows a
 * read-write mapping over the whole range, and the cookie is there. */
#define STACK_FILE       "/tmp_bt/wifisync/stack"
#define WS_STACK_SIZE    (64u * 1024u)
#define WS_STACK_COOKIE  0x4B545357u   /* "WSTK", xored with the address */

/* 1 when /proc/self/maps has a readable mapping covering [a, a + len),
 * writable too when `w`. */
static int maps_covers(uint32_t a, uint32_t len, int w) {
    int fd = ml_open("/proc/self/maps", O_RDONLY);
    char buf[512], line[128];
    uint32_t lp = 0;
    int n, i, found = 0;
    if (fd < 0) return 0;
    while (!found && (n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (i = 0; i < n && !found; i++) {
            if (buf[i] != '\n') {
                if (lp + 1u < sizeof(line)) line[lp++] = buf[i];
                continue;
            }
            line[lp] = 0;
            lp = 0;
            {
                uint32_t adv = 0, lo, hi;
                const char *q = line;
                lo = parse_hex_u32(q, &adv);
                if (!adv || q[adv] != '-') continue;
                q += adv + 1u;
                hi = parse_hex_u32(q, &adv);
                if (!adv || q[adv] != ' ') continue;
                q += adv + 1u;
                if (q[0] == 'r' && (!w || q[1] == 'w') && lo <= a && a + len <= hi && a + len > a) found = 1;
            }
        }
    }
    ml_close(fd);
    return found;
}

/* Not inlined (as kmsg_sdio_fail_ms): ws_on() calls Sony's Fsys from its own
 * frame on the camera's menu thread, and the 640 bytes of maps_covers()'s
 * buffers would sit under every one of those calls. */
static __attribute__((noinline)) uint32_t worker_stack_get(void) {
    char b[16];
    uint32_t n = 0, a = 0, adv = 0;
    if (read_file(STACK_FILE, b, sizeof(b), &n) == 0) {
        a = parse_hex_u32(b, &adv);
        if (adv && a && !(a & 0xFFFu) && maps_covers(a, WS_STACK_SIZE, 1) &&
            *(volatile const uint32_t *)a == (WS_STACK_COOKIE ^ a)) {
            platform_log("stack_reused", 0);
            return a;
        }
    }
    a = ml_mmap(WS_STACK_SIZE);
    if (a) {
        char out[12];
        uint32_t i = 0, v = a;
        int k;
        *(volatile uint32_t *)a = WS_STACK_COOKIE ^ a;
        for (k = 7; k >= 0; k--) {
            uint32_t d = (v >> (k * 4)) & 0xFu;
            out[i++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
        }
        out[i++] = '\n';
        (void)write_file(STACK_FILE, out, i, 0);
    }
    return a;
}

static uint32_t fnv_file_prefix(const char *path, uint32_t bytes) {
    int fd = ml_open(path, O_RDONLY);
    char buf[256];
    uint32_t h = 2166136261u, total = 0;
    if (fd < 0) return 0;
    while (total < bytes) {
        uint32_t want = bytes - total;
        int n;
        if (want > sizeof(buf)) want = sizeof(buf);
        n = ml_read(fd, buf, want);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) h = (h ^ (uint8_t)buf[i]) * 16777619u;
        total += (uint32_t)n;
    }
    ml_close(fd);
    return total == bytes ? h : 0;
}

/* FNV-1a 32 of n bytes of this process at a; the caller knows them mapped. */
static uint32_t fnv_mem(uint32_t a, uint32_t n) {
    const volatile uint8_t *b = (const volatile uint8_t *)a;
    uint32_t h = 2166136261u, i;
    for (i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static int hash_is(uint32_t h, uint32_t lo, uint32_t hi) {
    return (h & 0xFFFFu) == lo && (h >> 16) == hi;
}

/* The camera profile in use (chosen at ON), or 0. */
static const ws_camera_profile *camera_profile(void) {
    uint32_t i = WS_STATE->cam_profile;
    return (i && i <= WS_CAMERA_PROFILE_N) ? &WS_CAMERA_PROFILES[i - 1u] : 0;
}

/* 1 + index of the first profile of body `body_code` whose libInfraFsys.so
 * and libmpr.so have these sizes and FNV-1a of their first 4096 bytes, 0
 * none. A real function (noipa): the Unicorn check runs it on each
 * firmware's own values. */
static __attribute__((noipa, used)) uint32_t camera_profile_pick(uint32_t fsys_len, uint32_t fsys_fnv,
                                                                  uint32_t mpr_len, uint32_t mpr_fnv,
                                                                  uint32_t body_code) {
    uint32_t i;
    for (i = 0; i < WS_CAMERA_PROFILE_N; i++) {
        const ws_camera_profile *p = &WS_CAMERA_PROFILES[i];
        if (p->body_code == body_code && body_code &&
            p->fsys.len == fsys_len && hash_is(fsys_fnv, p->fsys.fnv_lo, p->fsys.fnv_hi) &&
            p->mpr.len == mpr_len && hash_is(mpr_fnv, p->mpr.fnv_lo, p->mpr.fnv_hi))
            return i + 1u;
    }
    return 0;
}

/* The body code of /version.txt (its 1 to 7 leading digits, followed by
 * "_"), 0 when the file cannot be read or does not look so. Read-only. */
static __attribute__((noinline)) uint32_t body_code_read(void) {
    char b[32];
    uint32_t n = 0, i, code = 0;
    if (read_file(VERSION_PATH, b, sizeof(b), &n) != 0) return 0;
    for (i = 0; i < n && i < 8u && b[i] >= '0' && b[i] <= '9'; i++) code = code * 10u + (uint32_t)(b[i] - '0');
    return (i >= 1u && i <= 7u && i < n && b[i] == '_') ? code : 0u;
}

/* The 12 bytes at a capture site: 0 ConPutWriteStill's own (the ones the
 * trampolines replay), 1 our jump to the trampoline at `tramp`, 2 other. */
static int capture_site_state(uint32_t site, uint32_t tramp) {
    const volatile uint8_t *b = (const volatile uint8_t *)site;
    uint32_t i;
    int orig = 1, ours = 1;
    for (i = 0; i < WS_CAPTURE_LEN; i++) {
        uint8_t jump = i < 8u ? ws_jump_head[i] : (uint8_t)(tramp >> ((i - 8u) * 8u));
        if (b[i] != ws_con_put_orig[i]) orig = 0;
        if (b[i] != jump) ours = 0;
    }
    if (orig) return 0;
    if (ours) return 1;
    return 2;
}

/* The running code against profile p, its libraries at these bases: 0 each
 * Fsys entry hashes as p says and ConPutWriteStill holds its own 12 bytes;
 * 1 the same, with our jump to `tramp` there (an ON whose OFF did not run);
 * 2 an Fsys entry differs; 3 the capture site holds something else; 4 p's
 * capture site is not the 12 bytes the trampolines replay. Reads only at the
 * profile's offsets, inside libraries whose size and first 4 KiB it matched.
 * A real function (noipa): the Unicorn check runs it on the real libraries. */
static __attribute__((noipa, used)) uint32_t camera_code_check(const ws_camera_profile *p, uint32_t fsys_base,
                                                               uint32_t mpr_base, uint32_t tramp) {
    uint32_t k;
    for (k = 0; k < WS_FSYS_FNS; k++) {
        const ws_lib_code *c = &p->fsys_fn[k];
        if (!hash_is(fnv_mem(fsys_base + c->off, c->len), c->fnv_lo, c->fnv_hi)) return 2u;
    }
    if (p->capture.len != WS_CAPTURE_LEN || (p->capture.off & 3u) ||
        !hash_is(fnv_mem((uint32_t)ws_con_put_orig, WS_CAPTURE_LEN), p->capture.fnv_lo, p->capture.fnv_hi))
        return 4u;
    switch (capture_site_state(mpr_base + p->capture.off, tramp)) {
    case 0: return 0u;
    case 1: return 1u;
    default: return 3u;
    }
}

/* Choose the camera profile (once per ON: the loader zeroes the state) and
 * resolve the Fsys entry points from it. -2: no profile has these libraries
 * (their fingerprint is logged for a new one, docs/WIFISYNC_PORTING.md);
 * -1: a profile matched but its code checks failed; 0 ready. */
static int fsys_resolve(void) {
    const ws_camera_profile *p;
    uint32_t base, mpr_base, why;
    if (WS_STATE->fsys.ready) return 0;
    if (!camera_profile()) {
        uint32_t fl = file_len(LIBFSYS_PATH), ml = file_len(LIBMPR_PATH);
        uint32_t ff = fnv_file_prefix(LIBFSYS_PATH, 4096), mf = fnv_file_prefix(LIBMPR_PATH, 4096);
        uint32_t body = body_code_read();
        WS_STATE->cam_profile = camera_profile_pick(fl, ff, ml, mf, body);
        if (!WS_STATE->cam_profile) {
            platform_log("body_code", body);      /* 0: /version.txt unreadable or not as expected */
            platform_log("lib_fsys_len", fl);
            platform_log("lib_fsys_fnv", ff);
            platform_log("lib_mpr_len", ml);
            platform_log("lib_mpr_fnv", mf);
            platform_log("camera_profile_none", (uint32_t)WS_CAMERA_PROFILE_N);
            return -2;
        }
        platform_log("body_code", body);
    }
    p = camera_profile();
    platform_log("camera_profile", p->camera_id_lo | p->camera_id_hi << 16);
    base = find_lib_base(LIBFSYS_PATH);
    mpr_base = find_lib_base(LIBMPR_PATH);
    platform_log("fsys_base", base);
    platform_log("mpr_base", mpr_base);
    if (!base || !mpr_base) return -1;
    why = camera_code_check(p, base, mpr_base, WS_CAPTURE_HOOK_ADDR(WS_STATE->cam_profile - 1u));
    if (why == 2u) {
        platform_log("fsys_prologue_refused", 0);
        return -1;
    }
    if (why == 3u && capture_site_state(mpr_base + p->capture.off, ws_tramp_entry_addr()) == 1) {
        /* The generic trampoline's jump (resolver=decide, an ON whose OFF did
         * not run): ours. Only resolver=decide may go on over it. */
        platform_log("mpr_hook_installed", 2);
        WS_STATE->site_jump = 2;
        why = 0u;
    }
    if (why == 4u) {
        /* The profile names no capture site the trampolines can replay (the
         * Fsys entries passed, they are checked first): ON goes on with the
         * card watcher, and the site is left alone. */
        platform_log("capture_site_unusable", why);
        WS_STATE->no_capture_site = 1;
    } else if (why > 2u) {
        platform_log("mpr_hook_refused", why);  /* other bytes at the site: fail closed */
        return -1;
    }
    if (why == 1u) {
        platform_log("mpr_hook_installed", 0);
        WS_STATE->site_jump = 1;
    }
    WS_STATE->mpr_base = mpr_base;
    WS_STATE->fsys.open       = (fsys_open_t)((base + p->fsys_fn[WS_FSYS_OPEN].off) | 1u);
    WS_STATE->fsys.read       = (fsys_read_t)((base + p->fsys_fn[WS_FSYS_READ].off) | 1u);
    WS_STATE->fsys.close      = (fsys_close_t)((base + p->fsys_fn[WS_FSYS_CLOSE].off) | 1u);
    WS_STATE->fsys.stat       = (fsys_stat_t)((base + p->fsys_fn[WS_FSYS_STAT].off) | 1u);
    WS_STATE->fsys.find_first = (fsys_findfirst_t)((base + p->fsys_fn[WS_FSYS_FINDFIRST].off) | 1u);
    WS_STATE->fsys.find_next  = (fsys_findnext_t)((base + p->fsys_fn[WS_FSYS_FINDNEXT].off) | 1u);
    WS_STATE->fsys.ready = 1;
    return 0;
}

/* ---- the capture hook: ConPutWriteStill -> this profile's trampoline ------
 * Single-build packages had Mod Loader v2 write it from their hook record
 * before ON. One package for several builds cannot name one address, so the
 * mod writes the same 12 bytes itself at ON, once fsys_resolve() has checked
 * the site (page RWX, left so as the loader leaves it), and OFF writes the
 * original bytes back.
 *
 * Other im.elf threads may enter ConPutWriteStill while the 12 bytes change
 * (each still write calls it), and a core may still hold the old bytes in its
 * instruction cache. So the bytes never change in one go (the loader writes
 * its hooks byte by byte): see site_change(). */

/* cacheflush maintains only the calling CPU on this kernel (4x Cortex-A5,
 * 3.0.27): flush on each, as tools/native_camera/mlv2/mlv2_sys.h does.
 * Returns the CPUs it flushed on (bit k = CPU k). The thread's affinity is
 * put back as it was, or on all four CPUs when it could not be read: the
 * menu thread is never left pinned to the last one. */
#define WS_ALL_CPUS 0xFu
static uint32_t flush_all_cpus(uint32_t beg, uint32_t end) {
    uint32_t old = 0, mask, cpu, done = 0;
    int got = sc3(SYS_sched_getaffinity, 0, 4, (int)&old) > 0 && old;
    for (cpu = 0; cpu < 4u; cpu++) {
        mask = 1u << cpu;
        if (sc3(SYS_sched_setaffinity, 0, 4, (int)&mask) == 0 &&
            sc3(ARM_cacheflush, (int)beg, (int)end, 0) == 0)
            done |= mask;
    }
    mask = got ? old : WS_ALL_CPUS;
    (void)sc3(SYS_sched_setaffinity, 0, 4, (int)&mask);
    return done;
}

static void delay_ms(uint32_t ms);

/* "bx lr; nop" as one word: a thread entering ConPutWriteStill returns to its
 * caller at once. Harmless there, read in the five profiles' libmpr.so files:
 * ConPutWriteStill only prints a write-still callback to Sony's monitor
 * console (it prints nothing while the console is off), it has one caller
 * (one BL in libmpr.so, no other module imports it, no pointer to it), and
 * that caller ignores r0 and uses only callee-saved registers after the call.
 * A capture that falls in that moment is not noted by the hook; the worker's
 * card scan still finds it. */
#define WS_STUB_WORD       0xBF004770u
#define WS_PATCH_GRACE_MS  30u   /* for a thread inside the old first 12 bytes to leave them */

static uint32_t le32(const uint8_t *b) {
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* One step: the words of `w` that `mask` names (bit k = bytes 4k..4k+3), each
 * as one aligned 32-bit store, a barrier, then every CPU's caches. */
static void site_step(uint32_t site, const uint32_t *w, uint32_t mask) {
    uint32_t k, done;
    for (k = 0; k < 3u; k++)
        if (mask & (1u << k)) ((volatile uint32_t *)site)[k] = w[k];
    WS_DMB();
    done = flush_all_cpus(site, site + WS_CAPTURE_LEN);
    /* A CPU it could not run on (offline, or refused): said, the write goes
     * on (an offline CPU runs nothing; the next step flushes again). */
    if (done != WS_ALL_CPUS) platform_log("site_flush_missed_cpus", WS_ALL_CPUS & ~done);
}

/* At least `ms` by the monotonic clock: a nanosleep may return early. Ten
 * tries at most, so a clock that does not move cannot hold the thread. */
static void pause_at_least_ms(uint32_t ms) {
    uint32_t t0 = platform_now(), spent, k;
    for (k = 0; k < 10u; k++) {
        spent = platform_now() - t0;
        if (spent >= ms) return;
        delay_ms(ms - spent);
    }
}

/* The 12 bytes at `site` (4-aligned) become `to`, in three steps, so that a
 * thread entering at any moment runs either the old code, the new code, or
 * the stub (a return), never a mix:
 *   1. the first word becomes the stub; every core's caches are flushed, so
 *      none still runs the old first word; then a pause (WS_PATCH_GRACE_MS)
 *      for a thread already past the entry to leave the 12 bytes;
 *   2. the words at +4 and +8 become the new ones: behind the stub nobody
 *      runs them (the jump reads +8 as data, which is coherent); flushed;
 *   3. the first word becomes the new one; flushed.
 * ON goes original -> jump, OFF jump -> original, the same way. Left: a
 * thread preempted inside the old 12 bytes for longer than the pause, at ON
 * (the original prologue) or at OFF (none: the jump is one instruction that
 * leaves the site), and the architecture's rule that changing code other
 * threads run is only defined for a few instructions (ARMv7 ARM, concurrent
 * modification and execution); each step changes whole aligned words. */
static int site_change(uint32_t site, const uint8_t *to) {
    uint32_t beg = site & ~0xFFFu, end = (site + WS_CAPTURE_LEN + 0xFFFu) & ~0xFFFu;
    uint32_t w[3], stub[3];
    if (sc3(SYS_mprotect, (int)beg, (int)(end - beg), 7 /* RWX */) < 0) return -1;
    w[0] = le32(to); w[1] = le32(to + 4); w[2] = le32(to + 8);
    stub[0] = WS_STUB_WORD; stub[1] = stub[2] = 0;
    site_step(site, stub, 1u);
    /* Not done: waiting until no thread's PC is inside the 12 bytes. Linux
     * 3.0 (fs/proc/array.c) reports another task's PC in /proc/<pid>/task/
     * <tid>/stat only while it dumps core, so the mod cannot see them. */
    pause_at_least_ms(WS_PATCH_GRACE_MS);
    site_step(site, w, 6u);
    site_step(site, w, 1u);
    return 0;
}

/* The chosen profile's capture site in the running libmpr.so, and the address
 * of its trampoline; 0 before fsys_resolve() has checked them. */
static uint32_t capture_site(uint32_t *tramp) {
    const ws_camera_profile *p = camera_profile();
    if (!p || !WS_STATE->mpr_base || WS_STATE->no_capture_site) return 0;
    *tramp = WS_CAPTURE_HOOK_ADDR(WS_STATE->cam_profile - 1u);
    return WS_STATE->mpr_base + p->capture.off;
}

/* 0 the hook is in place, -1 refused (nothing written, or the write did not
 * read back as ours). */
static int capture_hook_install(void) {
    uint8_t jump[WS_CAPTURE_LEN];
    uint32_t tramp = 0, site = capture_site(&tramp), i;
    int st;
    if (!site) return -1;
    st = capture_site_state(site, tramp);
    if (st == 1) {                          /* still ours from an ON whose OFF did not run */
        WS_STATE->capture_hook = 1;
        platform_log("capture_hook", 2);
        return 0;
    }
    if (st != 0) {
        platform_log("capture_hook_refused", 1);
        return -1;
    }
    for (i = 0; i < 8u; i++) jump[i] = ws_jump_head[i];
    for (i = 0; i < 4u; i++) jump[8u + i] = (uint8_t)(tramp >> (i * 8u));
    if (site_change(site, jump) != 0) {
        platform_log("capture_hook_refused", 2);
        return -1;
    }
    if (capture_site_state(site, tramp) != 1) {
        WS_STATE->capture_written = 1;          /* OFF writes the original bytes back */
        platform_log("capture_hook_refused", 3);
        return -1;
    }
    WS_STATE->capture_hook = 1;
    platform_log("capture_hook", 1);
    return 0;
}

/* resolver=decide: the site the resolver found and verified, and the
 * generic trampoline's two words for it (in the mod's own memory), so that
 * OFF can take back a jump of ours found there. Writes no camera byte. */
static int capture_generic_prepare(void) {
    uint32_t rc;
    if (WS_STATE->found.conput_rc != RS_OK) return -1;
    rc = ws_tramp_prepare(WS_STATE->found.site, ws_con_put_orig, &WS_STATE->tplan);
    if (rc != WS_TRAMP_OK) {
        WS_STATE->tplan.site = 0;
        platform_log("capture_generic_refused", rc);
        return -1;
    }
    return 0;
}

/* resolver=decide: the generic trampoline's jump at the resolved site (the
 * same three-step write as the profile's). 0 in place, -1 refused. */
static __attribute__((noinline)) int capture_generic_install(void) {
    uint32_t rc;
    if (!WS_STATE->tplan.site && capture_generic_prepare() != 0) {
        platform_log("capture_hook_refused", 4);
        return -1;
    }
    rc = ws_tramp_install(&WS_STATE->tplan, (volatile uint8_t *)WS_STATE->tplan.site, site_change);
    _Static_assert(WS_TRAMP_OK == 0u && WS_TRAMP_KEPT == 1u && WS_TRAMP_E_WRITE == WS_TRAMP_E_SITE + 1u &&
                   WS_TRAMP_E_READBACK == WS_TRAMP_E_SITE + 2u, "the log values below");
    if (rc <= WS_TRAMP_KEPT) {
        WS_STATE->capture_hook = 1;
        platform_log("capture_generic", 1);
        platform_log("capture_hook", rc + 1u);        /* 1 written, 2 already ours (as the profile's) */
        return 0;
    }
    /* As the profile's: 1 other bytes, 2 the write failed, 3 not read back as
     * written; 10 + the trampoline's code otherwise. (Arithmetic, not a chain
     * of tests: GCC would make a TBB jump table of that.) A write not read
     * back: OFF writes the original bytes back. */
    if (rc == WS_TRAMP_E_READBACK) WS_STATE->capture_written = 1;
    platform_log("capture_hook_refused", (rc >= WS_TRAMP_E_SITE && rc <= WS_TRAMP_E_READBACK)
                                         ? rc - WS_TRAMP_E_SITE + 1u : 10u + rc);
    return -1;
}

/* OFF: the original bytes back, only over our own jump. */
static void capture_hook_remove(void) {
    uint32_t tramp = 0, site, rc;
    int st;
    if (WS_STATE->tplan.site) {
        /* resolver=decide: the generic trampoline's jump; its words are left
         * as they are (a thread may still be inside it). */
        site = WS_STATE->tplan.site;
        if (!maps_covers(site, WS_CAPTURE_LEN, 0)) {    /* libmpr.so no longer there */
            platform_log("capture_site_unmapped", 0);
            WS_STATE->capture_hook = WS_STATE->capture_written = 0;
            return;
        }
        rc = ws_tramp_restore(&WS_STATE->tplan, (volatile uint8_t *)site, site_change);
        if (rc == WS_TRAMP_E_SITE && WS_STATE->capture_written) {
            /* This ON's own write that did not read back: the original bytes. */
            rc = site_change(site, WS_STATE->tplan.orig) != 0 ? WS_TRAMP_E_WRITE
               : ws_tramp_site_state(&WS_STATE->tplan, (volatile uint8_t *)site) != WS_TRAMP_SITE_ORIGINAL
                 ? WS_TRAMP_E_READBACK : WS_TRAMP_OK;
            if (rc == WS_TRAMP_OK) platform_log("capture_hook_removed", 3);
        } else if (rc == WS_TRAMP_OK) {
            platform_log("capture_hook_removed", 0);
        }
        if (rc == WS_TRAMP_E_SITE) {
            if (WS_STATE->capture_hook) platform_log("capture_hook_lost", 0);
        } else if (rc != WS_TRAMP_KEPT && rc != WS_TRAMP_OK) {
            platform_log("capture_hook_restore_failed", rc);
            return;
        }
        WS_STATE->capture_hook = WS_STATE->capture_written = 0;
        return;
    }
    site = capture_site(&tramp);
    if (!site) return;
    if (!maps_covers(site, WS_CAPTURE_LEN, 0)) {        /* libmpr.so no longer there */
        platform_log("capture_site_unmapped", 0);
        WS_STATE->capture_hook = WS_STATE->capture_written = 0;
        return;
    }
    st = capture_site_state(site, tramp);
    if (st == 1 || (st == 2 && WS_STATE->capture_written)) {
        /* Our jump, or this ON's own write that did not read back (3). */
        if (site_change(site, ws_con_put_orig) != 0 || capture_site_state(site, tramp) != 0) {
            platform_log("capture_hook_restore_failed", 0);
            return;
        }
        platform_log("capture_hook_removed", st == 1 ? 0u : 3u);
    } else if (st == 2 && WS_STATE->capture_hook) {
        platform_log("capture_hook_lost", 0);   /* not ours any more: left as it is */
    }
    WS_STATE->capture_hook = WS_STATE->capture_written = 0;
}

/* Each Fsys entry point is read once: Mod Loader v2 zeroes this state at
 * every ON, also under a worker that outlived OFF; a zeroed entry point then
 * fails the call instead of being read again and called at address 0. */
#define WS_ONCE(x) (*(__typeof__(x) volatile *)&(x))

static int wfs_stat(void *ctx, const char *path, uint32_t *size, uint32_t *mtime) {
    uint8_t st[32];
    fsys_stat_t f = WS_ONCE(WS_STATE->fsys.stat);
    (void)ctx;
    if (!f || f(path, st) != 0) return -1;
    *size = (uint32_t)st[0] | ((uint32_t)st[1] << 8) | ((uint32_t)st[2] << 16) |
            ((uint32_t)st[3] << 24);
    *mtime = (uint32_t)st[0x18] | ((uint32_t)st[0x19] << 8) |
             ((uint32_t)st[0x1a] << 16) | ((uint32_t)st[0x1b] << 24);
    return 0;
}

static int wfs_open(void *ctx, const char *path, void **handle) {
    uint32_t h = 0;
    fsys_open_t f = WS_ONCE(WS_STATE->fsys.open);
    (void)ctx;
    if (!f) return -1;
    if (f(path, &h, 1 /* read-only: bit0 */) != 0) return -2;
    *handle = (void *)h;
    return 0;
}

static int wfs_read(void *ctx, void *handle, void *buf, uint32_t len) {
    fsys_read_t f = WS_ONCE(WS_STATE->fsys.read);
    (void)ctx;
    return f ? f((int)(uint32_t)handle, buf, (int32_t)len) : -1;
}

static int wfs_close(void *ctx, void *handle) {
    fsys_close_t f = WS_ONCE(WS_STATE->fsys.close);
    (void)ctx;
    return f ? f((int)(uint32_t)handle) : -1;
}

/* ---- GPIO (WL_REG_ON) --------------------------------------------------- */
/* /dev/gpio ioctl 0xC0104702 (GPIO_CMD_SET_MODE) on the WL_REG_ON pin decided
 * at ON (wifisync_pin.c: read from the camera the way Sony's
 * initializePort_bcm4339 does, from Backup 0x00F905ED/0x00F905EE, compared
 * with the camera profile's; group 9 bit 18 on the ILCE-6400): mode 9 =
 * output high, 17 = output low. Same contract as the physically verified
 * custom_os/launcher/wlan_gpio.c helper; no /dev/mem. With no pin decided
 * (0, 0) nothing is driven. */
struct sony_gpio_req {
    uint32_t reserved0;
    uint8_t group;
    uint8_t pad1[3];
    uint8_t bit;
    uint8_t pad2[3];
    uint32_t mode;
};

#define SONY_GPIO_CMD_SET_MODE 0xC0104702u
#define GPIO_MODE_OUT_HIGH 9u
#define GPIO_MODE_OUT_LOW  17u

/* The profile's WL_REG_ON pin, or 0 when no profile is chosen or the profile
 * does not know it: then no pin is ever driven (ON refuses such a profile). */
static int wl_reg_pin(const ws_camera_profile *p, uint32_t *group, uint32_t *bit) {
    if (!p || p->wl_reg_group > WS_WL_REG_GROUP_MAX || p->wl_reg_bit > WS_WL_REG_BIT_MAX) return 0;
    *group = p->wl_reg_group;
    *bit = p->wl_reg_bit;
    return 1;
}

static int gpio_mode(uint32_t mode) {
    uint32_t group = WS_STATE->pin_group, bit = WS_STATE->pin_bit;
    struct sony_gpio_req req;
    int fd, rc;
    if ((!group && !bit) || group > WS_WL_REG_GROUP_MAX || bit > WS_WL_REG_BIT_MAX) return -1;   /* no pin decided at ON */
    fd = sc3(SYS_open, (int)"/dev/gpio", 2 /*O_RDWR*/, 0);
    if (fd < 0) return -1;
    req.reserved0 = 0;
    req.group = (uint8_t)group;
    req.pad1[0] = req.pad1[1] = req.pad1[2] = 0;
    req.bit = (uint8_t)bit;
    req.pad2[0] = req.pad2[1] = req.pad2[2] = 0;
    req.mode = mode;
    rc = sc3(SYS_ioctl, fd, (int)SONY_GPIO_CMD_SET_MODE, (int)&req);
    ml_close(fd);
    return rc;
}

static void delay_ms(uint32_t ms) {
    struct timespec_ ts;
    ts.tv_sec = (int32_t)(ms / 1000u);
    ts.tv_nsec = (int32_t)((ms % 1000u) * 1000000u);
    (void)sc3(SYS_nanosleep, (int)&ts, 0, 0);
}

/* ws_platform.yield: a real sleep (2 ms asked, up to one tick at HZ=100)
 * between chunks of the worker's file and card work, so its Fsys calls come
 * in bursts of at most WS_YIELD_MS. */
static void alive_stamp(void);
static int clocks_jumped(void);
static void platform_yield(void *ctx) {
    (void)ctx;
    /* Without the hook a long request or sweep still counts as a look by
     * the worker (see off_sleep_why): OFF in the middle of a long send is
     * not a stalled worker. */
    if (WS_STATE->hook_unavail && !clocks_jumped()) alive_stamp();
    delay_ms(2);
}

/* ---- AP script -----------------------------------------------------------
 * The canonical script lives in mods/wifisync/wifisync_ap.sh; the build
 * regenerates this header so the embedded fallback cannot drift. */
#include "wifisync_ap_script.h"

/* ---- AP control --------------------------------------------------------- */

/* Bounded child wait (ws_wait_bounded) over raw syscalls. */
static int child_poll_exit(void *ctx, int pid, int *status) {
    (void)ctx;
    return sc4(SYS_wait4, pid, (int)status, 1 /*WNOHANG*/, 0);
}

static void child_kill_group(void *ctx, int pid) {
    (void)ctx;
    (void)sc3(SYS_kill, -pid, 9 /*SIGKILL*/, 0);   /* the group: the shell and its children */
    (void)sc3(SYS_kill, pid, 9, 0);
}

static void child_sleep_ms(void *ctx, uint32_t ms) {
    (void)ctx;
    /* An ap.sh call on the worker (a recovery: up to 40 s) is the worker
     * looking too, without the hook (see off_sleep_why); not OFF's own waits
     * on the menu thread. */
    if (WS_STATE->hook_unavail && (uint32_t)sc3(224 /*SYS_gettid*/, 0, 0, 0) == WS_STATE->worker_tid &&
        !clocks_jumped()) alive_stamp();
    delay_ms(ms);
}

/* One result file per action (/tmp_bt/wifisync/ap.<action>.rc), so a call
 * from the menu thread and one from the worker never share it. */
static void ap_rc_path(char *out, uint32_t cap, const char *action) {
    const char *pre = "/tmp_bt/wifisync/ap.", *suf = ".rc";
    uint32_t i = 0;
    while (*pre && i + 1u < cap) out[i++] = *pre++;
    while (*action && i + 1u < cap) out[i++] = *action++;
    while (*suf && i + 1u < cap) out[i++] = *suf++;
    out[i] = 0;
}

/* The worker gives up an ap.sh wait at once when OFF is requested; the menu
 * thread (ON/OFF themselves) never does. */
static int child_stop(void *ctx) {
    (void)ctx;
    return (WS_STATE->stop_flag || WS_STATE->srv.suspending) &&
           sc3(224 /*SYS_gettid*/, 0, 0, 0) == (int)WS_STATE->worker_tid;
}

/* The wrapper writes "<rc>\n" with a shell builtin; only a complete line counts. */
static int child_read_rc(void *ctx, uint32_t *rc) {
    char buf[8];
    uint32_t n = 0, v = 0;
    if (read_file((const char *)ctx, buf, sizeof(buf), &n) != 0 || n < 2u || buf[n - 1u] != '\n') return 0;
    if (ws_parse_u32(buf, &v) != 0 || v > 255u) return 0;
    *rc = v;
    return 1;
}

/* Caps: `up` loads modules and waits for wlan0 (3 s) and the AP (5 s);
 * the others are a few commands. A blocked driver can make any of them hang,
 * and ws_on() runs on the camera's real-time menu thread: never wait forever. */
static uint32_t ap_cap_ms(const char *action) {
    if (action[0] == 'u') return 30000u;        /* up */
    if (action[0] == 'd') return 10000u;        /* down */
    return 4000u;                               /* standby, active */
}

/* Fork ap.sh <action> in its own process group (pid = pgid), out of the
 * real-time class, through a wrapper that leaves its exit code in
 * ap.<action>.rc: im.elf's SIGCHLD handler may reap the child before wait4
 * sees it. Builtins only (echo, exit): this BusyBox lacks some applets. */
static int ap_spawn(const char *action, char *rc_path, uint32_t rc_cap) {
    const char *argv[6];
    char env0[] = "PATH=/usr/bin:/bin:/usr/sbin:/sbin";
    char *envp[2];
    int pid;
    argv[0] = "/bin/sh";
    argv[1] = "-c";
    argv[2] = "/bin/sh /tmp_bt/wifisync/ap.sh \"$1\"; r=$?; echo $r > /tmp_bt/wifisync/ap.$1.rc; exit $r";
    argv[3] = "sh";
    argv[4] = action;
    argv[5] = 0;
    ap_rc_path(rc_path, rc_cap, action);
    (void)sc3(SYS_unlink, (int)rc_path, 0, 0);
    envp[0] = env0;
    envp[1] = 0;
    pid = sc3(SYS_fork, 0, 0, 0);
    if (pid == 0) {
        int prio0 = 0;                          /* struct sched_param { int sched_priority; } */
        /* Leave the menu thread's real-time class: ap.sh, wpa_supplicant and
         * dhcpd run as normal tasks (SCHED_OTHER = 0, priority 0). */
        (void)sc3(SYS_sched_setscheduler, 0, 0, (int)&prio0);
        (void)sc3(SYS_setpgid, 0, 0, 0);        /* own group, so a timeout kills it all */
        (void)sc3(SYS_execve, (int)argv[0], (int)argv, (int)envp);
        ml_exit(127);
    }
    return pid;
}

static int wlan_mods_loaded(void);
static void chip_check_kmsg(void);
static void wlan_ops(ws_wlan_ops *o);

/* Our process groups that may outlive their wait, kept in a file as well:
 * the loader zeroes the mod's state at every ON, and a call of ours left in
 * the kernel before OFF must still block the next ON. */
#define AP_PEND_FILE "/tmp_bt/wifisync/pending"
static void pend_save(void) {
    char buf[48];
    uint32_t n = ws_pend_format(WS_STATE->srv.pend_pgid, WS_PEND_MAX, buf, sizeof(buf));
    if (n) (void)write_file(AP_PEND_FILE, buf, n, 0);
    else (void)sc3(SYS_unlink, (int)AP_PEND_FILE, 0, 0);
}

static int run_ap(const char *action) {
    ws_child_ops ops;
    ws_wlan_ops wo;
    int pid, wait_err = 0;
    uint32_t rc;
    char rc_path[48];
    wlan_ops(&wo);
    chip_check_kmsg();                          /* no fork: the kernel log */
    /* Never stack (a timed-out rmmod or wl may sit in D state), never ioctl a
     * chip that may be dead. */
    rc = ws_ap_gate(&WS_STATE->srv, action, &wo);
    if (rc) {
        platform_log(rc == WS_AP_BUSY ? "ap_busy" : "ap_refused", WS_STATE->srv.chip_dead_why);
        return (int)rc;
    }
    {
        char m[16];
        const char *pre = "ap_call_";
        uint32_t i = 0, j = 0;
        while (pre[i]) { m[i] = pre[i]; i++; }
        while (action[j] && i + 1u < sizeof(m)) m[i++] = action[j++];
        m[i] = 0;
        WS_STATE->srv.last_ap_action = action;
        WS_STATE->srv.last_ap_ms = platform_now() - WS_STATE->srv.start_ms;
        platform_log(m, platform_now());        /* before the fork: a hung call is visible */
    }
    WS_STATE->ap_busy = 1;
    pid = ap_spawn(action, rc_path, sizeof(rc_path));
    if (pid < 0) {
        WS_STATE->ap_busy = 0;
        WS_STATE->srv.ap_rc = 255u;
        return 255;
    }
    ops.ctx = rc_path;
    ops.poll_exit = child_poll_exit;
    ops.kill_group = child_kill_group;
    ops.sleep_ms = child_sleep_ms;
    ops.read_rc = child_read_rc;
    ops.stop = child_stop;
    ops.now_ms = platform_now_cb;            /* the cap is time, whatever a sleep lasts */
    rc = ws_wait_bounded(&ops, pid, ap_cap_ms(action), 20u, &wait_err);
    /* Killed or lost: a child in D state may outlive the kill. Track the group
     * so nothing new is spawned until it is gone. */
    if (rc == WS_WAIT_TIMED_OUT || rc == WS_WAIT_STOPPED || rc == WS_WAIT_LOST) {
        ws_child_track(&WS_STATE->srv, (uint32_t)pid);
        pend_save();
    }
    WS_STATE->ap_busy = 0;
    WS_STATE->srv.ap_rc = rc;
    if (rc == WS_WAIT_STOPPED) platform_log("ap_stopped", 0);
    if (wait_err) platform_log("ap_wait_err", (uint32_t)(-wait_err));   /* 10 = ECHILD */
    if (rc == WS_WAIT_TIMED_OUT) platform_log("ap_timeout", ap_cap_ms(action));
    if (rc == WS_WAIT_LOST) platform_log("ap_rc_unknown", 0);
    platform_log("ap_rc", rc);
    return (int)rc;     /* ap.sh's code, 124 timed out, 125 unknown, 126 stopped, 255 no fork */
}

static int wlan_mods_loaded(void) {
    int fd = ml_open("/proc/modules", O_RDONLY);
    char buf[256];
    char line[96];
    uint32_t lp = 0;
    int found = 0;
    int n, i;
    if (fd < 0) return 0;
    while (!found && (n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (i = 0; i < n && !found; i++) {
            char ch = buf[i];
            if (ch == '\n') {
                line[lp] = 0;
                if (ws_strneq(line, "bcmdhd ", 7) ||
                    ws_strneq(line, "mmcioWrapper ", 13)) {
                    found = 1;
                }
                lp = 0;
            } else if (lp + 1u < sizeof(line)) {
                line[lp++] = ch;
            }
        }
    }
    ml_close(fd);
    return found;
}

static int gpio_power_off_safe(void) {
    if (wlan_mods_loaded()) {
        platform_log("gpio_skip_loaded", 1);
        return -1;
    }
    return gpio_mode(GPIO_MODE_OUT_LOW);
}

/* ---- dead chip (ws_dead_restart_step) ----------------------------------- */

#define AP_CHIP_DEAD_MARK "/tmp_bt/wifisync/chip_dead"   /* survives OFF/ON, not a reboot */

static int group_alive_cb(void *ctx, int pgid) {
    (void)ctx;
    return pgid > 0 && sc3(SYS_kill, -pgid, 0, 0) == 0;
}

static int modules_loaded_cb(void *ctx) { (void)ctx; return wlan_mods_loaded(); }

/* ap.sh loaded the modules (not Sony's own Wi-Fi). */
static int ap_owns_modules(void) {
    int fd = ml_open("/tmp_bt/wifisync/owned", O_RDONLY);
    if (fd < 0) return 0;
    ml_close(fd);
    return wlan_mods_loaded();
}

/* /proc/<pid>/comm is `name`: the pid still belongs to the daemon that wrote
 * the pidfile. */
static int pid_is(uint32_t pid, const char *name) {
    char path[32], comm[20], d[10];
    const char *pre = "/proc/", *suf = "/comm";
    uint32_t i = 0, n = 0;
    int k = 0;
    while (*pre) path[i++] = *pre++;
    do { d[k++] = (char)('0' + pid % 10u); pid /= 10u; } while (pid);
    while (k) path[i++] = d[--k];
    while (*suf) path[i++] = *suf++;
    path[i] = 0;
    return read_file(path, comm, sizeof(comm), &n) == 0 && ws_comm_is(comm, n, name);
}

/* SIGKILL, not SIGTERM: a terminating wpa_supplicant would deinit the AP
 * through the driver, which is what must not happen on a dead chip. Only when
 * the pid is still that daemon: a pidfile left by one that died may name a pid
 * reused since, and kill() on a thread id of im.elf would kill the camera. */
static void kill_pidfile_now(const char *path, const char *name) {
    char buf[16];
    uint32_t n = 0, pid = 0;
    if (read_file(path, buf, sizeof(buf), &n) == 0 && ws_parse_u32(buf, &pid) == 0 && pid > 1u) {
        if (pid_is(pid, name)) (void)sc3(SYS_kill, (int)pid, 9 /*SIGKILL*/, 0);
        else platform_log("pidfile_stale", pid);
    }
    (void)sc3(SYS_unlink, (int)path, 0, 0);
}

static void kill_daemons_cb(void *ctx) {
    (void)ctx;
    kill_pidfile_now("/tmp_bt/wifisync/wpa.pid", "wpa_supplicant");
    kill_pidfile_now("/tmp_bt/wifisync/dhcpd.pid", "dhcpd");
}

static void wlan_ops(ws_wlan_ops *o) {
    o->ctx = 0;
    o->modules_loaded = modules_loaded_cb;
    o->kill_daemons = kill_daemons_cb;
    o->group_alive = group_alive_cb;
}

/* Up to cap_ms for our cut or timed-out ap.sh groups to go (they got SIGKILL,
 * but an insmod, rmmod or ifconfig finishes its kernel call first). While one
 * is alive every ap.sh call is refused (123). Returns how many are left. */
static uint32_t ap_groups_settle(uint32_t cap_ms) {
    ws_clock_ops clk;
    ws_wlan_ops wo;
    clk.ctx = 0;
    clk.now_ms = platform_now_cb;
    clk.sleep_ms = child_sleep_ms;
    wlan_ops(&wo);
    return ws_child_wait_gone(&WS_STATE->srv, &wo, cap_ms, 20u, &clk);
}

/* Kernel ms of the newest "mmcio_... failed" line in the last 1 KiB of the
 * kernel log (syslog READ_ALL copies the newest records without consuming;
 * a storm line is about 55 bytes); 0 when none or when the log cannot be
 * read. No fork. Not inlined: it also runs on the camera's menu thread and on
 * im.elf's suspend path, so its buffer stays off their frames. */
static __attribute__((noinline)) uint32_t kmsg_sdio_fail_ms(void) {
    char buf[1024];
    int n = sc3(SYS_syslog, 3 /*SYSLOG_ACTION_READ_ALL*/, (int)buf, (int)sizeof(buf));
    return n > 0 ? ws_kmsg_sdio_fail_ms(buf, (uint32_t)n) : 0u;
}

static void chip_mark_dead(uint32_t why) {
    if (!ws_chip_mark_dead(&WS_STATE->srv, why)) return;
    WS_STATE->ap_up = 0;
    platform_log("chip_dead", why);
    (void)write_file(AP_CHIP_DEAD_MARK, "1\n", 2u, 0);
}

/* A call of ours just proved the chip alive ("ap.sh up" read its bands) or
 * took the driver away: the failure lines logged so far, some of them by that
 * call's own insmod or rmmod, are not a dead chip. A real loss keeps logging,
 * so the next check still sees a new stamp. */
static void kmsg_rebase(void) {
    uint32_t k = kmsg_sdio_fail_ms();
    if (k) WS_STATE->kmsg_seen = k;
}

/* A new failure stamp (not merely a newer one: the stamps may restart). */
static void chip_check_kmsg(void) {
    uint32_t k = kmsg_sdio_fail_ms();
    if (!k || k == WS_STATE->kmsg_seen) return;
    WS_STATE->kmsg_seen = k;
    platform_log("kmsg_sdio_fail", k);
    chip_mark_dead(WS_DEAD_KMSG);
}

/* The AP was asked down and our driver is still loaded ("down" refused, cut
 * or timed out, or an rmmod that failed), and from here nothing watches it:
 * no suspend hook, no worker. A camera sleep then cuts the chip's power under
 * the driver, and a daemon or a later "ap.sh up" that issues an ioctl to it
 * blocks in D state, which makes the following suspend reboot the camera.
 * Leave no daemon (SIGKILL by pidfile, no fork) and mark the chip: ON starts
 * again only once the modules are gone. */
static void guard_modules_left(void) {
    if (!ap_owns_modules()) return;
    kill_daemons_cb(0);
    (void)write_file(AP_CHIP_DEAD_MARK, "1\n", 2u, 0);
    platform_log("modules_left_loaded", WS_STATE->srv.ap_rc);
}

/* One dead-chip pass: SIGKILL the daemons; then the cold start if our
 * modules are already gone, else nothing until the camera restarts (rmmod
 * would block on the dead driver's lock). Returns 1 for the cold start. */
static int dead_chip_step(void) {
    ws_wlan_ops wo;
    uint32_t r;
    wlan_ops(&wo);
    r = ws_dead_restart_step(&WS_STATE->srv, platform_now(), &wo);
    if (r & WS_DR_KILLED) platform_log("dead_daemons_killed", 0);
    if (r & WS_DR_RESTART) platform_log("restart_camera", WS_STATE->srv.chip_dead_why);
    if (!(r & WS_DR_COLD)) return 0;
    (void)sc3(SYS_unlink, (int)AP_CHIP_DEAD_MARK, 0, 0);
    kmsg_rebase();
    platform_log("dead_modules_gone", 0);
    return 1;
}

/* Cold start: reset pulse only when SDIO modules are unloaded, then ap.sh up.
 * Returns ap.sh's code, or 254 when the WLAN chip could not be powered. */
static int ap_cold_start(void) {
    int rc;
    if (wlan_mods_loaded()) {
        platform_log("wlan_mods_present", 1);
        rc = gpio_mode(GPIO_MODE_OUT_HIGH);
    } else {
        rc = gpio_mode(GPIO_MODE_OUT_LOW);
        if (rc == 0) { delay_ms(15); rc = gpio_mode(GPIO_MODE_OUT_HIGH); }
    }
    platform_log("wlan_power_on", (uint32_t)(rc == 0));
    if (rc != 0) return 254;
    delay_ms(150);
    rc = run_ap("up");
    if (rc == 0) {
        WS_STATE->ap_up = 1;
        kmsg_rebase();
    }
    WS_STATE->srv.ap_up = WS_STATE->ap_up;
    return rc;
}

static int platform_set_power(void *ctx, uint32_t state) {
    (void)ctx;
    if (state == WS_POWER_OFF || (state == WS_POWER_STANDBY && WS_STATE->standby_deep)) {
        ws_ap_watch_reset(&WS_STATE->srv);     /* the next ON or wake starts the AP at once */
        if (!WS_STATE->srv.chip_dead) (void)run_ap("down");    /* refused if the chip just died */
        WS_STATE->ap_up = 0;
        WS_STATE->srv.ap_up = 0;
        /* Dead chip: SIGKILL the daemons, nothing else while our modules stay. */
        if (!WS_STATE->srv.chip_dead || dead_chip_step()) (void)gpio_power_off_safe();
        return 0;
    }
    /* The dead-chip pass owns the AP; while suspending nothing may start. */
    if (WS_STATE->srv.chip_dead || WS_STATE->srv.suspending) return 0;
    /* Without the suspend hook a camera sleep may go unseen (in the one mod
     * log captured across a real sleep the clocks showed no gap), and the
     * chip is then dead under the AP: a `wl` call on it is what blocked in D
     * state in the captured crash. No `wl pm`: the AP stays at full power. */
    if (WS_STATE->ap_up && WS_STATE->hook_unavail) return 0;
    if (state == WS_POWER_STANDBY) {
        if (WS_STATE->ap_up) (void)run_ap("standby");
        return 0;
    }
    if (WS_STATE->ap_up) {
        /* Already associated: only leave power save. */
        (void)run_ap("active");
        return 0;
    }
    /* The AP was lost: the worker's paced recovery owns the retries, so a
     * capture does not restart it outside the backoff. */
    if (WS_STATE->srv.ap_attempts) return 0;
    return ap_cold_start();
}

/* ---------------------------------------------------------------- server */

/* OFF, or the camera is suspending (until the worker has handled the wake):
 * a long poll, a transfer or a scan ends at once, so the worker stops reading
 * the card while the camera goes to sleep and is back in its loop for the wake
 * instead of sitting out a 20 s /events poll on a link that is gone. */
static int platform_should_stop(void *ctx) {
    (void)ctx;
    return (WS_STATE->stop_flag || WS_STATE->srv.suspending || !WS_STATE->session) ? 1 : 0;
}

static int is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

static char upper_ascii(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

static int cmp_str(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static uint32_t pack4(const char *s) {
    uint32_t v = 0;
    for (uint32_t i = 0; i < 4 && s[i]; i++) {
        v = (v << 8) | (uint8_t)s[i];
    }
    return v;
}

static int valid_dcim_subdir(const char *name) {
    uint32_t len = ws_strlen(name);
    if (len < 8 || len > 16) return 0;
    if (name[0] < '1' || name[0] > '9' || !is_ascii_digit(name[1]) || !is_ascii_digit(name[2]))
        return 0;
    for (uint32_t i = 0; i < len; i++) {
        if (name[i] == '.') return 0;
    }
    return 1;
}

static int parse_dcf_media(const char *name, uint32_t *idx_out) {
    if (!name || ws_strlen(name) != 12u || name[8] != '.') return 0;
    if (!is_ascii_digit(name[4]) || !is_ascii_digit(name[5]) ||
        !is_ascii_digit(name[6]) || !is_ascii_digit(name[7])) return 0;
    {
        char e0 = upper_ascii(name[9]), e1 = upper_ascii(name[10]), e2 = upper_ascii(name[11]);
        int is_jpg = (e0 == 'J' && e1 == 'P' && e2 == 'G');
        int is_arw = (e0 == 'A' && e1 == 'R' && e2 == 'W');
        if (!is_jpg && !is_arw) return 0;
    }
    {
        uint32_t idx = (uint32_t)(name[4] - '0') * 1000u +
                       (uint32_t)(name[5] - '0') * 100u +
                       (uint32_t)(name[6] - '0') * 10u +
                       (uint32_t)(name[7] - '0');
        if (idx == 0u || idx > 9999u) return 0;
        *idx_out = idx;
    }
    return 1;
}

/* ---- card listings (Fsys_FindFirst/FindNext) -------------------------------
 * One walk at a time per thread, on that thread's stack: Fsys_FindFirst
 * clears 2,088 bytes of its find buffer and FindNext keeps its cursor there,
 * so the buffer must not be in this state, which Mod Loader v2 zeroes at
 * every ON (also under a worker inside a listing). A walk stops at its
 * deadline (absolute platform ms), when a stop is asked and after
 * WS_LIST_STEPS entries; a walk that stopped before FindNext said the end is
 * abandoned, never used in part. */
#define WS_LIST_STEPS     12000u     /* entries looked at, at most (a DCF folder holds 9,999) */
#define WS_LIST_BUDGET_MS 3000u      /* all the listing work of one ON, on the menu thread */
#define WS_LIST_WORKER_MS 8000u      /* one listing on the worker, which serves nothing meanwhile:
                                      * under the app's 10 s read timeout */
#define WS_WALK_DONE      0          /* FindNext gave a non-zero code (the code is passed back) */
#define WS_WALK_FAILED    (-1)       /* FindFirst refused (its code is passed back), or no entry point */
#define WS_WALK_ABANDONED 1          /* stopped part way: OFF, a suspend, the deadline, the cap,
                                      * each() asking to stop */
#define WS_WALK_PAUSE_MS  5u         /* a walk sleeps this long after each WS_YIELD_MS of work */
/* Fsys_FindFirst/FindNext's "no (more) entry" (libInfraFsys.so 8.2.5.7, read
 * statically: FindNext at the end of a directory, FindFirst when nothing
 * matches). Other non-zero codes are errors: 0x80000030 the drive is not
 * mounted, 0x80010002 the drive's state bits 0x140 are set, 0x80000086 and
 * 0x80000000 other PrFILE errors. The queue's walks take any non-zero code
 * as the end, as they always did; the catalog takes only this one. */
#define WS_FSYS_NO_ENTRY  2u

/* A walk sleeps WS_WALK_PAUSE_MS after every WS_YIELD_MS (50 ms) of
 * FindNext work, counted across the walks of one listing, on the menu
 * thread (real-time class) as on the worker: no stretch of ours keeps
 * Sony's other threads (and the Fsys lock) waiting for longer than that,
 * whatever the folder's size. */
/* each() gets the entry's name and the whole find buffer (the catalog reads
 * the entry's size, FAT date and attributes there: see fsys_cat_each); a
 * non-zero return abandons the walk. *code (may be NULL) gets the non-zero
 * code of FindFirst (WS_WALK_FAILED) or FindNext (WS_WALK_DONE), else 0.
 * The first FindNext code of an ON is logged once ("walk_end"), so a camera
 * run shows which code ends a directory there. */
typedef int (*walk_each_t)(void *arg, const char *name, const uint8_t *fb);

static int fsys_walk(const char *pat, uint32_t max_steps, uint32_t deadline,
                     walk_each_t each, void *arg, uint32_t *code) {
    uint8_t fb[2112] __attribute__((aligned(8)));
    fsys_findfirst_t first = WS_ONCE(WS_STATE->fsys.find_first);
    fsys_findnext_t next = WS_ONCE(WS_STATE->fsys.find_next);
    uint32_t step, rc;
    if (code) *code = 0;
    if (!first || !next) return WS_WALK_FAILED;
    rc = (uint32_t)first(pat, 0x80u, fb);
    if (rc != 0) {
        if (code) *code = rc;
        return WS_WALK_FAILED;
    }
    for (step = 0; step < max_steps; step++) {
        const char *entry = *(const char * const *)fb;
        uint32_t now;
        if (entry && each(arg, entry, fb)) return WS_WALK_ABANDONED;
        now = platform_now();
        if (platform_should_stop(0) || (int32_t)(now - deadline) >= 0)
            return WS_WALK_ABANDONED;
        if ((uint32_t)(now - WS_STATE->walk_run_ms) >= WS_YIELD_MS) {
            delay_ms(WS_WALK_PAUSE_MS);
            WS_STATE->walk_run_ms = platform_now();
        }
        rc = (uint32_t)next(fb);
        if (rc != 0) {
            if (code) *code = rc;
            if (!WS_STATE->walk_end_said) {
                WS_STATE->walk_end_said = 1;
                platform_log("walk_end", rc);
            }
            return WS_WALK_DONE;
        }
    }
    return WS_WALK_ABANDONED;       /* the cap: entries may be left unseen */
}

static void dir_pattern(char *pat, uint32_t cap, const char *dir) {
    uint32_t i = 0;
    while (dir[i] && i + 3u < cap) { pat[i] = dir[i]; i++; }
    pat[i++] = '/';
    pat[i++] = '*';
    pat[i] = 0;
}

/* The highest-named DCF folder seen by a walk of A:/DCIM. */
static int newest_each(void *arg, const char *entry, const uint8_t *fb) {
    char *best = (char *)arg;
    (void)fb;
    if (valid_dcim_subdir(entry) && (!best[0] || cmp_str(entry, best) > 0)) {
        uint32_t k = 0;
        while (entry[k] && k + 1u < 24u) { best[k] = entry[k]; k++; }
        best[k] = 0;
    }
    return 0;
}

/* The highest DCF stem of a folder and the prefix of that photo. */
typedef struct { uint32_t max_idx; char pfx[5]; } max_acc;
static int max_each(void *arg, const char *entry, const uint8_t *fb) {
    max_acc *a = (max_acc *)arg;
    uint32_t idx = 0;
    (void)fb;
    if (parse_dcf_media(entry, &idx) && idx >= a->max_idx) {
        a->max_idx = idx;
        for (uint32_t k = 0; k < 4u; k++) a->pfx[k] = entry[k];
        a->pfx[4] = 0;
    }
    return 0;
}

/* Discover the newest A:/DCIM/<folder>, its 4-char filename prefix and its
 * highest DCF index into c and *max_idx_out. Returns WS_WALK_ABANDONED, with
 * c and *max_idx_out untouched, when a walk was cut part way: a partial
 * answer would switch folder or prefix (and clear the delivered record). */
static int discover_dcim_dir(ws_config *c, uint32_t *max_idx_out, uint32_t deadline) {
    char best[24], dir[WS_PATH_MAX], pat[WS_PATH_MAX + 4];
    max_acc acc;
    int rc;
    best[0] = 0;
    acc.max_idx = 0;
    acc.pfx[0] = 0;
    if (max_idx_out) *max_idx_out = 0;
    rc = fsys_walk("A:/DCIM/*", WS_LIST_STEPS, deadline, newest_each, best, 0);
    platform_log("dcim_find_rc", (uint32_t)rc);
    if (rc == WS_WALK_ABANDONED) return rc;
    ws_memcpy(dir, c->dcim_dir, sizeof(dir));
    if (best[0]) {
        const char *pre = "A:/DCIM/";
        uint32_t i = 0, j = 0;
        while (pre[i] && i + 1u < sizeof(dir)) { dir[i] = pre[i]; i++; }
        while (best[j] && i + 1u < sizeof(dir)) dir[i++] = best[j++];
        dir[i] = 0;
    }
    dir_pattern(pat, sizeof(pat), dir);
    rc = fsys_walk(pat, WS_LIST_STEPS, deadline, max_each, &acc, 0);
    platform_log("file_find_rc", (uint32_t)rc);
    if (rc == WS_WALK_ABANDONED) return rc;
    if (best[0]) {
        ws_memcpy(c->dcim_dir, dir, sizeof(c->dcim_dir));
        platform_log("dcim_dir_len", ws_strlen(c->dcim_dir));
        platform_log("dcim_tag", pack4(best));
    }
    if (acc.pfx[0]) {
        for (uint32_t k = 0; k < 5u; k++) c->prefix[k] = acc.pfx[k];
        platform_log("dcim_pfx", pack4(acc.pfx));
    }
    platform_log("dcim_max_idx", acc.max_idx);
    if (max_idx_out) *max_idx_out = acc.max_idx;
    return WS_WALK_DONE;
}

/* ---- folder mode: Fsys listing for ws_folder_plan() ----------------------
 * ctx: the deadline (uint32_t, absolute platform ms) of this ON's listing. */

typedef struct { void (*each)(void *arg, const char *name); void *arg; } name_each;
static int list_dir_each(void *arg, const char *entry, const uint8_t *fb) {
    name_each *n = (name_each *)arg;
    (void)fb;
    n->each(n->arg, entry);
    return 0;
}

static int fsys_list_dir(void *ctx, const char *dir, void (*each)(void *arg, const char *name), void *arg) {
    char pat[WS_PATH_MAX + 4];
    name_each n;
    int rc;
    n.each = each;
    n.arg = arg;
    dir_pattern(pat, sizeof(pat), dir);
    rc = fsys_walk(pat, WS_LIST_STEPS, *(const uint32_t *)ctx, list_dir_each, &n, 0);
    platform_log("folder_find_rc", (uint32_t)rc);
    return rc;                  /* 0 listed, -1 not readable, 1 abandoned (nothing used) */
}

/* ---- card catalog: Fsys listings for /catalog ---------------------------
 * Fsys_FindFirst/FindNext fill a find information block at the start of the
 * caller's buffer (libInfraFsys.so: PrFILE_fsfirst and PrFILE_fsnext then
 * call one helper, 0x1D930 in 8.2.5.7 and 8.2.6.0, 0x1D990 in the ILCE-6400A
 * 8.2.7.6 build, that copies it from PrFILE's DTA at +0x30): +0x00 the
 * name pointer, +0x08 the size (64 bits), +0x10 and +0x12 the creation date
 * and time, +0x14 and +0x16 the FAT write date and time, +0x18 the access
 * date, +0x26 the attribute byte (FAT: 0x01 read-only, 0x10 directory).
 * PrFILE fills that DTA from the FAT directory entry (bytes 0x16/0x18 for
 * the write time and date, 0x0B for the attributes), read in the three
 * libInfraFsys.so builds the camera profiles use; not seen on a camera. */
typedef struct {
    int (*each)(void *arg, const ws_cat_item *it);
    void *arg;
} cat_each_ctx;

static uint32_t fb_le16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

static int fsys_cat_each(void *arg, const char *entry, const uint8_t *fb) {
    cat_each_ctx *k = (cat_each_ctx *)arg;
    ws_cat_item it;
    it.name = entry;
    it.size_lo = fb_le16(fb + 8) | (fb_le16(fb + 10) << 16);
    it.size_hi = fb_le16(fb + 12) | (fb_le16(fb + 14) << 16);
    it.fat_date = (uint16_t)fb_le16(fb + 0x14);
    it.fat_time = (uint16_t)fb_le16(fb + 0x16);
    it.attr = fb[0x26];
    it.has_meta = 1;
    return k->each(k->arg, &it);
}

/* ws_cat_ops.list: one walk of A:/DCIM or A:/DCIM/<folder>, paced like
 * every listing (5 ms of sleep each 50 ms), cut at the deadline, OFF, or
 * when each() asks (the client left). Only WS_FSYS_NO_ENTRY ends a listing
 * (FindNext) or says there is no such folder (FindFirst); any other Fsys
 * code cuts it ("cat_fsys_err <code>" in the log), so a card that is not
 * mounted or not readable is never answered as empty. */
static int fsys_cat_list(void *ctx, const char *dir, uint32_t deadline,
                         int (*each)(void *arg, const ws_cat_item *it), void *arg) {
    char pat[WS_PATH_MAX + 4];
    cat_each_ctx k;
    uint32_t code = 0;
    int rc;
    (void)ctx;
    k.each = each;
    k.arg = arg;
    dir_pattern(pat, sizeof(pat), dir);
    rc = fsys_walk(pat, WS_LIST_STEPS, deadline, fsys_cat_each, &k, &code);
    if (code == WS_FSYS_NO_ENTRY) return (rc == WS_WALK_DONE) ? 0 : -1;
    if (code) platform_log("cat_fsys_err", code);
    return 1;
}

/* ws_cat_ops.stat: Fsys_Stat's size, and as the change stamp an FNV-1a of
 * the file's creation and write dates and times. Read statically in
 * 8.2.5.7: Fsys_Stat hands the caller's 32-byte buffer to PrFILE_fstat
 * (its PLT slot), which fills +0x00 the size (64 bits), +0x08/+0x0A the
 * creation date and time, +0x0C/+0x0E the write date and time, +0x10 the
 * access date, +0x14 the creation 10 ms count, +0x1E the attributes, and
 * exFAT-only fields elsewhere (0 on FAT). The access date is left out (a
 * read must not change the stamp). A file written again under the same
 * name and size then does not keep the old CRC. A file of 4 GiB or more is
 * not one of the catalog's. */
static int fsys_cat_stat(void *ctx, const char *path, uint32_t *size, uint32_t *stamp) {
    uint8_t st[32];
    fsys_stat_t f = WS_ONCE(WS_STATE->fsys.stat);
    uint32_t h = 2166136261u, i;
    (void)ctx;
    if (!f || f(path, st) != 0) return -1;
    if (st[4] | st[5] | st[6] | st[7]) return -1;
    *size = (uint32_t)st[0] | ((uint32_t)st[1] << 8) | ((uint32_t)st[2] << 16) | ((uint32_t)st[3] << 24);
    for (i = 0x08u; i < 0x10u; i++) h = (h ^ st[i]) * 16777619u;
    h = (h ^ st[0x14]) * 16777619u;
    h = (h ^ st[0x15]) * 16777619u;
    *stamp = h;
    return 0;
}

static int fsys_newest_folder(void *ctx, char *out, uint32_t cap) {
    char best[24];
    const char *pre = "A:/DCIM/";
    uint32_t i = 0, j = 0;
    int rc;
    best[0] = 0;
    rc = fsys_walk("A:/DCIM/*", WS_LIST_STEPS, *(const uint32_t *)ctx, newest_each, best, 0);
    if (rc == WS_WALK_ABANDONED) return 1;   /* cut: counted and tried again like a folder walk */
    if (rc != WS_WALK_DONE || !best[0]) return -1;
    while (pre[i] && i + 1u < cap) { out[i] = pre[i]; i++; }
    while (best[j] && i + 1u < cap) out[i++] = best[j++];
    out[i] = 0;
    return 0;
}

/* "<tag>:<folder name>" into msg, for the log. */
static void folder_msg(char *msg, uint32_t cap, const char *tag, const char *dir) {
    uint32_t i = 0, j = 0, base = 0;
    while (dir[j]) { if (dir[j] == '/') base = j + 1u; j++; }
    while (*tag && i + 1u < cap) msg[i++] = *tag++;
    if (i + 1u < cap) msg[i++] = ':';
    for (j = base; dir[j] && i + 1u < cap; j++) msg[i++] = dir[j];
    msg[i] = 0;
}

/* Folder mode at ON: list the folder (fall back to the newest DCF folder
 * when the configured one has no photo) instead of sweeping from stem 1. */
static void plan_folder(void) {
    ws_dir_ops dops;
    uint32_t files = 0;
    char configured[WS_PATH_MAX], msg[48];
    int plan;
    uint32_t deadline = platform_now() + WS_LIST_BUDGET_MS;
    ws_memcpy(configured, WS_STATE->srv.cfg.dcim_dir, sizeof(configured));
    dops.ctx = &deadline;
    dops.list = fsys_list_dir;
    dops.newest_folder = fsys_newest_folder;
    plan = ws_folder_plan(&WS_STATE->srv, &dops, &files);
    if (plan == WS_PLAN_FALLBACK || plan == WS_PLAN_NO_PHOTO) {
        folder_msg(msg, sizeof(msg), "folder_empty", configured);
        platform_log(msg, 0);
    }
    if (plan == WS_PLAN_FALLBACK) {
        folder_msg(msg, sizeof(msg), "folder_fallback", WS_STATE->srv.cfg.dcim_dir);
        platform_log(msg, files);
    }
    if (plan == WS_PLAN_NO_LISTING) {
        WS_STATE->srv.cfg.discover_span = 512u;   /* cap a blind sweep */
        WS_STATE->srv.listing_abandoned++;
        WS_STATE->relist_left = 3u;               /* the worker lists again, with more time */
        WS_STATE->relist_at = platform_now();
    }
    if (plan == WS_PLAN_NO_PHOTO) WS_STATE->srv.cfg.discover_span = 64u;
    platform_log("folder_files", files);
    platform_log("folder_lo", WS_STATE->srv.cfg.first_index);
    platform_log("folder_hi", WS_STATE->srv.present_hi);
}

/* Folder mode, on the worker: ON's listing was cut (its 3 s bound, a busy
 * card). List again with the worker's budget, falling back to the newest
 * DCF folder like ON when the configured one holds no photo; once listed,
 * the first sweep starts again over what the listing found (photos already
 * queued or delivered are only passed over). Three tries, 30 s apart. */
static void relist_folder(void) {
    ws_dir_ops dops;
    uint32_t files = 0, n = 0, deadline = platform_now() + WS_LIST_WORKER_MS;
    uint32_t key = ws_delivered_key(&WS_STATE->srv);
    int plan;
    dops.ctx = &deadline;
    dops.list = fsys_list_dir;
    /* The fallback only while nothing is queued: a queued record names a
     * file of the folder in use (its path is built from that folder when
     * the file is served), and photos queued from the folder prove it holds
     * some, so a listing that found none was a failed one. */
    dops.newest_folder = ws_queue_pending(&WS_STATE->srv) ? 0 : fsys_newest_folder;
    WS_STATE->relist_left--;
    plan = ws_folder_plan(&WS_STATE->srv, &dops, &files);
    if (ws_delivered_key(&WS_STATE->srv) != key) {
        /* The delivered record is keyed by folder and filename prefix: ON's
         * restore took it for what it knew then. The plan changed one of
         * them: the fallback folder (also when the listing of that folder
         * was then cut: the switch is already made), or the prefix a cut
         * listing could not give. Read the record again for the new key
         * (between two requests: the streaming buffer is free), and sweep
         * the folder now in use from its start. */
        ws_delivered_clear(&WS_STATE->srv);
        if (read_file("/tmp_bt/wifisync/delivered.bin", (char *)WS_STATE->io,
                      WS_DELIVERED_REC + 2u, &n) == 0)
            (void)ws_delivered_load(&WS_STATE->srv, WS_STATE->io, n);
        WS_STATE->srv.next_index = 0;
    }
    if (plan == WS_PLAN_NO_LISTING) {
        WS_STATE->srv.listing_abandoned++;
        WS_STATE->relist_at = platform_now() + 30000u;
        platform_log("dcim_listing_abandoned", 2);
        return;
    }
    WS_STATE->relist_left = 0;
    if (plan == WS_PLAN_FALLBACK) platform_log("folder_fallback", files);   /* the folder: dcim_dir in /status */
    if (plan <= WS_PLAN_FALLBACK) WS_STATE->srv.next_index = 0;   /* a first sweep again */
    platform_log("folder_files", files);
}

/* Card watcher without folder=: follow the camera into a new DCF folder, as
 * the hook's capture-driven rediscovery does (ws_watch_folder: one walk of
 * A:/DCIM every 30 s, then a listing of the new folder). On the worker,
 * bounded like relist_folder by the worker's listing budget. folder= keeps
 * its one folder (its delivered record is keyed by it). */
static void watch_folder(void) {
    ws_dir_ops dops;
    uint32_t files = 0, n = 0, deadline = platform_now() + WS_LIST_WORKER_MS;
    char msg[48];
    int rc;
    dops.ctx = &deadline;
    dops.list = fsys_list_dir;
    dops.newest_folder = fsys_newest_folder;
    rc = ws_watch_folder(&WS_STATE->srv, &dops, &files);
    if (rc == WS_FOLDER_CUT) platform_log("dcim_listing_abandoned", 3);   /* tried again later */
    if (rc != WS_FOLDER_SWITCHED) return;
    /* The delivered record of the folder now in use, if one was saved for it
     * (between two requests: the streaming buffer is free). */
    if (read_file("/tmp_bt/wifisync/delivered.bin", (char *)WS_STATE->io, WS_DELIVERED_REC + 2u, &n) == 0)
        (void)ws_delivered_load(&WS_STATE->srv, WS_STATE->io, n);
    folder_msg(msg, sizeof(msg), "watch_folder", WS_STATE->srv.cfg.dcim_dir);
    platform_log(msg, files);
}

/* Without the suspend hook nothing tears the AP down before a sleep, and the
 * chip may lose power under our driver. The worker stamps the clocks at each
 * look that saw no sleep; a sleep is seen when the clocks that keep counting
 * through one (BOOTTIME, REALTIME) ran ahead of the monotonic one by more
 * than 5 s since that stamp. */
static void alive_stamp(void) {
    WS_STATE->alive_mono = platform_now();
    WS_STATE->alive_boot = platform_sleep_clock_ms();
    WS_STATE->alive_real = clock_ms(0 /*CLOCK_REALTIME*/, 0);
}
static int clocks_jumped(void) {
    uint32_t mono = platform_now() - WS_STATE->alive_mono;
    return (int32_t)((platform_sleep_clock_ms() - WS_STATE->alive_boot) - mono) > 5000 ||
           (int32_t)((clock_ms(0, 0) - WS_STATE->alive_real) - mono) > 5000;
}

/* The camera's shortest power-save delay is taken as 10 s: a worker that has
 * not looked for longer may have slept unseen. */
#define WS_SLEEP_MIN_MS 10000u

/* At OFF without the hook: may the chip be dead since the worker's last
 * look? WS_DEAD_WAKE the clocks show a sleep, WS_DEAD_KMSG a new SDIO
 * failure in the kernel log, WS_DEAD_UNSEEN no look for longer than
 * WS_SLEEP_MIN_MS (on the monotonic or the real-time clock); 0 none. */
static uint32_t off_sleep_why(void) {
    uint32_t k = kmsg_sdio_fail_ms();
    if (clocks_jumped()) return WS_DEAD_WAKE;
    if (k && k != WS_STATE->kmsg_seen) return WS_DEAD_KMSG;
    /* The age of the last look on the monotonic clock only: the real-time
     * clock moves when the date is set (a sleep it shows is clocks_jumped). */
    if ((uint32_t)(platform_now() - WS_STATE->alive_mono) > WS_SLEEP_MIN_MS) return WS_DEAD_UNSEEN;
    return 0;
}

static void maintenance(void) {
    /* Once a stop is asked (OFF, a camera suspend until its wake is handled,
     * a state the loader zeroed under this worker): no card scan, no folder
     * lookup, no power tick. The scan's short windows (watch, resync,
     * backfill) do not look at should_stop, and Fsys is left alone while the
     * camera goes to sleep. */
    if (platform_should_stop(0)) return;
    /* A look that saw no sleep (also inside a long request: sock_idle). A
     * sleep keeps the old stamp, so OFF still sees it. */
    if (WS_STATE->hook_unavail && !clocks_jumped()) alive_stamp();
    uint32_t now = platform_now();
    if (WS_STATE->relist_left && (int32_t)(now - WS_STATE->relist_at) >= 0) relist_folder();
    if (WS_STATE->srv.capture_count != WS_STATE->last_cap_seen) {
        WS_STATE->last_cap_seen = WS_STATE->srv.capture_count;
        WS_STATE->last_cap_event_ms = now;
        WS_STATE->rediscover_pending = 1;
    }
    if ((uint32_t)(now - WS_STATE->srv.last_scan_ms) >= 1000u) {
        int added;
        if (WS_STATE->srv.watcher && !WS_STATE->custom_folder) watch_folder();
        added = ws_scan(&WS_STATE->srv);
        if (added > 0) {
            WS_STATE->rediscover_pending = 0;
        } else if (WS_STATE->rediscover_pending && !WS_STATE->custom_folder &&
                   (uint32_t)(now - WS_STATE->last_cap_event_ms) >= (WS_BURST_QUIET_MS + 1500u)) {
            ws_config tmp;
            uint32_t new_max = 0;
            WS_STATE->rediscover_pending = 0;
            ws_memcpy(&tmp, &WS_STATE->srv.cfg, sizeof(tmp));
            if (discover_dcim_dir(&tmp, &new_max, platform_now() + WS_LIST_WORKER_MS) != WS_WALK_DONE) {
                WS_STATE->srv.listing_abandoned++;
                platform_log("dcim_listing_abandoned", 1);   /* nothing switched; the next capture retries */
            } else if (!ws_streq(tmp.dcim_dir, WS_STATE->srv.cfg.dcim_dir) ||
                !ws_streq(tmp.prefix, WS_STATE->srv.cfg.prefix)) {
                int folder_changed = !ws_streq(tmp.dcim_dir, WS_STATE->srv.cfg.dcim_dir);
                ws_memcpy(WS_STATE->srv.cfg.dcim_dir, tmp.dcim_dir, sizeof(WS_STATE->srv.cfg.dcim_dir));
                ws_memcpy(WS_STATE->srv.cfg.prefix, tmp.prefix, sizeof(WS_STATE->srv.cfg.prefix));
                ws_delivered_clear(&WS_STATE->srv);   /* stems now name other files */
                if (folder_changed) {
                    WS_STATE->srv.acked_index = (new_max > 16u) ? (new_max - 1u) : 0u;
                    WS_STATE->srv.next_index = (new_max > 16u) ? new_max : 1u;
                } else if (new_max > 0u) {
                    WS_STATE->srv.acked_index = new_max - 1u;
                    WS_STATE->srv.next_index = new_max;
                }
                WS_STATE->srv.discovering = 0;
                WS_STATE->srv.refused_index = 0;   /* its stems named the old folder's files */
                (void)ws_scan(&WS_STATE->srv);
            }
        }
        ws_power_tick(&WS_STATE->srv, now);
    }
}

/* The worker is never blocked in a socket call: it waits for the socket in
 * 200 ms polls and then reads or writes without blocking. -1 when OFF (or a
 * suspend) asks it to stop, after 5 s without the socket becoming ready (the
 * old SO_RCVTIMEO/SO_SNDTIMEO), or on a poll error; 0 when ready. */
static int sock_ready(int fd, short events) {
    uint32_t t0 = platform_now();
    for (;;) {
        struct pollfd_ p;
        int r;
        if (platform_should_stop(0)) return -1;
        p.fd = fd;
        p.events = events;
        p.revents = 0;
        r = sc3(SYS_poll, (int)&p, 1, 200);
        if (r > 0) return 0;                    /* ready, or an error the call reports */
        if (r < 0 && r != -4 /*EINTR*/) return -1;
        if ((uint32_t)(platform_now() - t0) >= 5000u) return -1;
    }
}

static int sock_recv(void *ctx, void *buf, uint32_t len) {
    int fd = (int)(uint32_t)ctx;
    for (;;) {
        int n;
        if (sock_ready(fd, POLLIN) != 0) return -1;
        n = sc6(SYS_recvfrom, fd, (int)buf, (int)len, MSG_DONTWAIT, 0, 0);
        if (n != -11 /*EAGAIN*/ && n != -4 /*EINTR*/) return n;
        delay_ms(10);                           /* ready said yes: rare, never spin */
    }
}

static int sock_send(void *ctx, const void *buf, uint32_t len) {
    int fd = (int)(uint32_t)ctx;
    const uint8_t *p = (const uint8_t *)buf;
    while (len) {
        int n;
        if (sock_ready(fd, POLLOUT) != 0) return -1;
        n = sc6(SYS_sendto, fd, (int)p, (int)len, MSG_NOSIGNAL | MSG_DONTWAIT, 0, 0);
        if (n == -11 /*EAGAIN*/ || n == -4 /*EINTR*/) { delay_ms(10); continue; }
        if (n <= 0) return -1;      /* 0: no progress, never spin on this thread */
        p += n;
        len -= (uint32_t)n;
    }
    return 0;
}

/* ws_conn.gone: the client hung up (a poll that does not wait). */
static int sock_gone(void *ctx) {
    struct pollfd_ p;
    p.fd = (int)(uint32_t)ctx;
    p.events = (short)0x2000;          /* POLLRDHUP */
    p.revents = 0;
    if (sc3(SYS_poll, (int)&p, 1, 0) <= 0) return 0;
    return (p.revents & (0x0008 /*POLLERR*/ | 0x0010 /*POLLHUP*/ | 0x0020 /*POLLNVAL*/ | 0x2000)) ? 1 : 0;
}

static int sock_wait(void *ctx, uint32_t timeout_ms) {
    struct pollfd_ p;
    p.fd = (int)(uint32_t)ctx;
    p.events = POLLIN;
    p.revents = 0;
    return sc3(SYS_poll, (int)&p, 1, (int)timeout_ms);
}

static void sock_idle(void *ctx) { (void)ctx; maintenance(); }

static void save_state(uint32_t ack, uint32_t acked_index) {
    char line[64];
    uint32_t i = 0;
    char d[12];
    int n = 0;
    uint32_t v = ack;
    const char *p = "ack=";
    while (*p) line[i++] = *p++;
    if (!v) d[n++] = '0';
    while (v) { d[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n) line[i++] = d[--n];
    line[i++] = '\n';
    p = "acked_index=";
    while (*p) line[i++] = *p++;
    v = acked_index;
    n = 0;
    if (!v) d[n++] = '0';
    while (v) { d[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n) line[i++] = d[--n];
    line[i++] = '\n';
    /* Each file is written whole or not at all: into a temporary of this
     * thread's own (the worker and the menu thread can both save, after an
     * OFF that gave up waiting for the worker), then renamed over it. */
    {
        int worker = sc3(224 /*SYS_gettid*/, 0, 0, 0) == (int)WS_STATE->worker_tid;
        const char *st_tmp = worker ? "/tmp_bt/wifisync/state.txt.w" : "/tmp_bt/wifisync/state.txt.m";
        const char *dl_tmp = worker ? "/tmp_bt/wifisync/delivered.bin.w" : "/tmp_bt/wifisync/delivered.bin.m";
        if (write_file(st_tmp, line, i, 0) == 0)
            (void)sc3(SYS_rename, (int)st_tmp, (int)"/tmp_bt/wifisync/state.txt", 0);
        /* Delivered-stem record: header, the bitmap straight from the server, CRC. */
        {
            uint8_t hdr[8];
            int fd = ml_open(dl_tmp, O_WR_TRUNC), ok = 0;
            if (fd >= 0) {
                uint8_t crc[4];
                ws_delivered_header(&WS_STATE->srv, hdr);
                ws_delivered_trailer(&WS_STATE->srv, crc);
                ok = ml_write_all(fd, hdr, sizeof(hdr)) == 0 &&
                     ml_write_all(fd, WS_STATE->srv.delivered, WS_DELIVERED_BYTES) == 0 &&
                     ml_write_all(fd, crc, sizeof(crc)) == 0;
                ml_close(fd);
                if (ok) (void)sc3(SYS_rename, (int)dl_tmp, (int)"/tmp_bt/wifisync/delivered.bin", 0);
            }
        }
    }
}

/* AP health without forking: wlan0 present and up, bcmdhd loaded,
 * wpa_supplicant alive. Bits as in ws_server.ap_health. */
static int module_listed(const char *name) {
    int fd = ml_open("/proc/modules", O_RDONLY);
    char buf[256];
    char line[96];
    uint32_t lp = 0, nl = ws_strlen(name);
    int found = 0;
    int n, i;
    if (fd < 0) return 0;
    while (!found && (n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (i = 0; i < n && !found; i++) {
            char ch = buf[i];
            if (ch == '\n') {
                line[lp] = 0;
                if (ws_strneq(line, name, nl)) found = 1;
                lp = 0;
            } else if (lp + 1u < sizeof(line)) {
                line[lp++] = ch;
            }
        }
    }
    ml_close(fd);
    return found;
}

static uint32_t ap_health_bits(void) {
    char buf[16];
    uint32_t n = 0, bits = 0, pid = 0;
    if (read_file("/sys/class/net/wlan0/operstate", buf, sizeof(buf), &n) == 0) {
        bits |= 1u;
        if (n >= 2u && buf[0] == 'u' && buf[1] == 'p') bits |= 2u;
        if (n >= 4u && buf[0] == 'd' && buf[1] == 'o' && buf[2] == 'w' && buf[3] == 'n') bits |= 16u;
    }
    if (module_listed("bcmdhd ")) bits |= 4u;
    if (read_file("/tmp_bt/wifisync/wpa.pid", buf, sizeof(buf), &n) == 0 &&
        ws_parse_u32(buf, &pid) == 0 && pid > 1u && sc3(SYS_kill, (int)pid, 0, 0) == 0)
        bits |= 8u;
    return bits;
}

/* bcmdhd loaded but not by ap.sh (no owned file): Sony's own Wi-Fi holds the chip. */
static int sony_wifi_holds_chip(void) {
    int fd;
    if (!(WS_STATE->srv.ap_health & 4u)) return 0;
    fd = ml_open("/tmp_bt/wifisync/owned", O_RDONLY);
    if (fd < 0) return 1;
    ml_close(fd);
    return 0;
}

/* Bring a lost AP back, from the worker only: bounded down, then the same
 * cold start as ON (WL_REG_ON pulse when the modules are gone, then up).
 * Every ap.sh wait gives up at once when OFF is requested. */
static void ap_recover(void) {
    int rc;
    platform_log("ap_recover_start", WS_STATE->srv.ap_attempts);
    if (sony_wifi_holds_chip()) {
        rc = 3;                 /* leave it alone: ap.sh up would refuse with 3 too */
        platform_log("ap_recover_busy", 3);
    } else {
        rc = run_ap("down");    /* refused (122) if the kernel log shows the chip dead */
        WS_STATE->ap_up = 0;
        WS_STATE->srv.ap_up = 0;
        if (rc != (int)WS_AP_REFUSED && rc != (int)WS_AP_BUSY)
            rc = WS_STATE->stop_flag ? (int)WS_WAIT_STOPPED : ap_cold_start();
        if (rc == 0) {          /* back at full power: the idle timer takes it to standby */
            WS_STATE->srv.power = WS_POWER_ACTIVE;
            WS_STATE->srv.last_activity_ms = platform_now();
        }
    }
    WS_STATE->srv.ap_recoveries++;
    WS_STATE->srv.last_recover_rc = (uint32_t)rc;
    platform_log("ap_recover", (uint32_t)rc);
}

/* ---- camera suspend: im.elf's /sys/power/state, interposed ----------------
 * im.elf is non-PIE (fixed addresses). Its handler of upm message 0x0092014F
 * calls one function that opens "/sys/power/state" through open@plt and
 * writes "warm" (mode 0x27) or "mem", then close@plt. The write returns once
 * Linux has resumed. Same chain as E0799 (ILCE-7M3 4.04). In the ILCE-6400
 * 2.00 (8.2.5.7) im.elf the function is 0x93D8, called at 0x9C60 in the
 * 0x0092014F case at 0x9C48. Where these pieces sit differs per build: the
 * suspend-hook section of a camera profile (camera_profiles/<id>.json, its
 * im.elf part written by tools/wifisync_hook_profile.py; see
 * docs/WIFISYNC_PORTING.md) gives the address, length and FNV-1a of the
 * function, its path string and both PLT stubs, and the two GOT words. ON
 * tries the section of the profile its libraries matched first, then the
 * other profiles' in table order, and uses the first whose ranges are mapped
 * and hash the same here. Only those two im.elf GOT words change, in RAM;
 * OFF puts them back. The hooks do not chain to libc: open and close are raw
 * syscalls (im.elf's own code never reads errno: no __errno_location import,
 * checked by the tool). */

#define PRESUSPEND_SETTLE_MS 3000u   /* for the worker's cut ap.sh call to be gone */
#define OFF_SETTLE_MS        3000u   /* the same at OFF, on the menu thread */

static void presuspend(void);

/* The suspend-hook section in use (chosen at ON), or 0. */
static const ws_hook_profile *hook_profile_in_use(void) {
    uint32_t i = WS_STATE->hook_profile;
    return (i && i <= WS_CAMERA_PROFILE_N && WS_CAMERA_PROFILES[i - 1u].has_suspend)
        ? &WS_CAMERA_PROFILES[i - 1u].suspend : 0;
}

/* The suspend writer's string chosen at ON (the camera profile's, or the
 * resolver's with resolver=decide); 0 before ON chose it. */
__attribute__((used)) static int im_open_hook(const char *path, int flags, int mode) {
    uint32_t sp = WS_STATE->susp_path;
    int susp = sp && (uint32_t)path == sp;
    int fd;
    if (susp) presuspend();             /* before the write: the chip is still alive */
    fd = sc3(SYS_open, (int)path, flags, mode);
    if (fd < 0) {
        if (susp) WS_STATE->resumed = WS_STATE->susp_gen;   /* no suspend after all */
        return -1;
    }
    if (susp) WS_STATE->susp_fd = (uint32_t)fd + 1u;
    return fd;
}

__attribute__((used)) static int im_close_hook(int fd) {
    uint32_t s = WS_STATE->susp_fd;
    if (s && (uint32_t)fd + 1u == s) {   /* the write returned: Linux has resumed */
        WS_STATE->susp_fd = 0;
        WS_STATE->resumed = WS_STATE->susp_gen;
    }
    return sc3(SYS_close, fd, 0, 0) < 0 ? -1 : 0;
}

/* 1 when every range of p hashes as p says. Reads p's ranges only. A real
 * function (noipa): the Unicorn check calls it against an im.elf image. */
static __attribute__((noipa, used)) int hook_ranges_match(const ws_hook_profile *p) {
    uint32_t k;
    for (k = 0; k < WS_HOOK_RANGES; k++) {
        const ws_hook_range *r = &p->range[k];
        uint32_t h = fnv_mem(r->addr, r->len);
        if ((h & 0xFFFFu) != r->fnv_lo || (h >> 16) != r->fnv_hi) return 0;
    }
    return 1;
}

/* 1 + index of the camera profile whose suspend-hook section is used: the
 * chosen profile's first, then the others in table order; the first whose
 * ranges are mapped readable and match here and whose GOT words are mapped
 * writable; 0 none. Nothing is read where /proc/self/maps shows no mapping,
 * so the section of another build cannot fault im.elf. Not inlined:
 * maps_covers()'s buffers stay off ws_on's frame (see worker_stack_get). */
static __attribute__((noinline)) uint32_t hook_profile_find(void) {
    uint32_t n, i, k, own = WS_STATE->cam_profile;
    for (n = 0; n <= WS_CAMERA_PROFILE_N; n++) {
        const ws_hook_profile *p;
        int ok;
        if (n == 0u) {
            if (!own) continue;
            i = own - 1u;
        } else {
            i = n - 1u;
            if (i + 1u == own) continue;
        }
        if (!WS_CAMERA_PROFILES[i].has_suspend) continue;
        p = &WS_CAMERA_PROFILES[i].suspend;
        ok = maps_covers(p->open_got, 4u, 1) && maps_covers(p->close_got, 4u, 1);
        for (k = 0; ok && k < WS_HOOK_RANGES; k++)
            ok = maps_covers(p->range[k].addr, p->range[k].len, 0);
        if (ok && hook_ranges_match(p)) return i + 1u;
    }
    return 0;
}

/* Can the hook go in? 0 yes, the profile in use set; 1 no hook profile
 * matches this im.elf (none for this build, or its function, PLT stubs or
 * path differ); 2 only one of the two GOT words is ours. Writes nothing in
 * im.elf. Not inlined, as before profiles: ws_on's frame stays as it was. */
static __attribute__((noinline)) uint32_t suspend_hook_check(void) {
    const ws_hook_profile *p;
    volatile uint32_t *go, *gc;
    uint32_t ho = (uint32_t)im_open_hook, hc = (uint32_t)im_close_hook;
    WS_STATE->hook_profile = hook_profile_find();
    p = hook_profile_in_use();
    if (!p) return 1u;
    go = (volatile uint32_t *)p->open_got;
    gc = (volatile uint32_t *)p->close_got;
    if ((*go == ho) != (*gc == hc)) return 2u;
    return 0u;
}

/* The suspend writer ON chose (susp_*): with resolver=shadow the camera
 * profile's section, checked again here as before; with resolver=decide the
 * GOT words the resolver found by name, 2 when only one of them is ours. */
static uint32_t suspend_writer_check(void) {
    volatile uint32_t *go = (volatile uint32_t *)WS_STATE->susp_open_got;
    volatile uint32_t *gc = (volatile uint32_t *)WS_STATE->susp_close_got;
    if (WS_STATE->susp_from_profile) {
        uint32_t why = suspend_hook_check();
        const ws_hook_profile *p = hook_profile_in_use();
        if (why) return why;
        if (!p || p->open_got != WS_STATE->susp_open_got || p->close_got != WS_STATE->susp_close_got ||
            p->range[WS_HOOK_PATH].addr != WS_STATE->susp_path) return 1u;
        return 0u;
    }
    if (!WS_STATE->susp_path || !go || !gc) return 1u;
    if ((*go == (uint32_t)im_open_hook) != (*gc == (uint32_t)im_close_hook)) return 2u;
    return 0u;
}

/* Returns 1 when the hook is in place (suspend_hook 1), 0 when refused. */
static int suspend_hook_install(void) {
    volatile uint32_t *go, *gc;
    uint32_t ho = (uint32_t)im_open_hook, hc = (uint32_t)im_close_hook;
    uint32_t why = suspend_writer_check();
    if (why) {
        platform_log("suspend_hook_refused", why);
        return 0;
    }
    go = (volatile uint32_t *)WS_STATE->susp_open_got;
    gc = (volatile uint32_t *)WS_STATE->susp_close_got;
    if (WS_STATE->susp_from_profile) {
        const ws_hook_profile *p = hook_profile_in_use();
        platform_log("hook_profile", p->id_lo | p->id_hi << 16);
    } else {
        platform_log("suspend_writer_resolved", WS_STATE->susp_path);
    }
    if (*go == ho && *gc == hc) {           /* still ours from an ON without OFF */
        WS_STATE->srv.suspend_hook = 1;
        platform_log("suspend_hook", 2);
        return 1;
    }
    WS_STATE->got_open_orig = *go;
    WS_STATE->got_close_orig = *gc;
    WS_STATE->susp_fd = 0;
    WS_STATE->resumed = 0;
    *gc = hc;                               /* close first: it only acts once open has */
    WS_DMB();
    *go = ho;
    WS_DMB();
    {
        /* Read both words back. If another im.elf thread resolved `open` or
         * `close` for the first time in between, the dynamic linker wrote
         * its own address over ours: put back the original of any word that
         * is still ours and do not claim the hook. */
        uint32_t ro = *go, rc = *gc;
        platform_log("got_open", ro);
        platform_log("got_close", rc);
        if (ro != ho || rc != hc) {
            if (*go == ho) *go = WS_STATE->got_open_orig;
            WS_DMB();
            if (*gc == hc) *gc = WS_STATE->got_close_orig;
            WS_DMB();
            platform_log("suspend_hook_refused", 3);
            return 0;
        }
    }
    WS_STATE->srv.suspend_hook = 1;
    platform_log("suspend_hook", 1);
    return 1;
}

static void suspend_hook_remove(void) {
    if (WS_STATE->susp_open_got && WS_STATE->susp_close_got) {
        volatile uint32_t *go = (volatile uint32_t *)WS_STATE->susp_open_got;
        volatile uint32_t *gc = (volatile uint32_t *)WS_STATE->susp_close_got;
        if (*go == (uint32_t)im_open_hook && WS_STATE->got_open_orig) *go = WS_STATE->got_open_orig;
        WS_DMB();
        if (*gc == (uint32_t)im_close_hook && WS_STATE->got_close_orig) *gc = WS_STATE->got_close_orig;
        WS_DMB();
    }
    WS_STATE->srv.suspend_hook = 0;
}

/* On im.elf's thread, inside its open of /sys/power/state, bounded: stop the
 * AP and unload our modules while the chip still answers, then WL_REG_ON low.
 * On a chip already dead: SIGKILL the daemons only, no ioctl. */
static void presuspend(void) {
    ws_clock_ops clk;
    uint32_t t0 = platform_now();
    int rc = 0;
    if (!WS_STATE->ready) return;
    WS_STATE->susp_gen++;                   /* first: the worker compares it after its wake pass */
    WS_DMB();
    WS_STATE->srv.suspending = 1;           /* the worker stops and starts nothing */
    WS_STATE->resumed = 0;                  /* a wake not handled yet is superseded by this suspend */
    platform_log("presuspend", WS_STATE->srv.presuspends + 1u);
    clk.ctx = 0;
    clk.now_ms = platform_now_cb;
    clk.sleep_ms = child_sleep_ms;
    if (ws_wait_flag_clear(&WS_STATE->ap_busy, 1500u, 10u, &clk) != 0)
        platform_log("presuspend_wait", 1500u);
    chip_check_kmsg();
    if (ap_owns_modules()) {
        kill_daemons_cb(0);
        if (WS_STATE->srv.chip_dead) {
            rc = (int)WS_AP_REFUSED;
        } else {
            /* The worker's call was just cut: wait for its killed group, or
             * "ap.sh suspend" is refused (123) and the driver stays loaded
             * across the suspend. PRESUSPEND_SETTLE_MS in all with the wait above. */
            uint32_t spent = platform_now() - t0;
            uint32_t left = ap_groups_settle(spent < PRESUSPEND_SETTLE_MS ? PRESUSPEND_SETTLE_MS - spent : 0u);
            if (left) platform_log("presuspend_busy", left);
            rc = run_ap("suspend");
            if (rc == 0) kmsg_rebase();
        }
    }
    if (!wlan_mods_loaded()) {
        (void)gpio_power_off_safe();
        WS_STATE->srv.presuspend_done = 1;
    }
    WS_STATE->ap_up = 0;
    WS_STATE->srv.ap_up = 0;
    WS_STATE->srv.presuspends++;
    WS_STATE->srv.last_presuspend_rc = (uint32_t)rc;
    platform_log("presuspend_rc", (uint32_t)rc);
}

/* The modules are gone after a dead chip: cold start, counted as a recovery,
 * unless the AP is meant to be down (OFF, deep standby). */
static void dead_chip_cold_start(void) {
    uint32_t power = WS_STATE->srv.power;
    int rc;
    if (!(power == WS_POWER_ACTIVE || (power == WS_POWER_STANDBY && !WS_STATE->standby_deep))) return;
    rc = ap_cold_start();
    if (rc == 0) {
        WS_STATE->srv.power = WS_POWER_ACTIVE;
        WS_STATE->srv.last_activity_ms = platform_now();
    }
    WS_STATE->srv.ap_recoveries++;
    WS_STATE->srv.last_recover_rc = (uint32_t)rc;
    platform_log("ap_recover", (uint32_t)rc);
}

/* The worker's tid in a file while it runs: Mod Loader v2 zeroes the mod
 * state at every ON, worker_running included, so a worker that outlived OFF
 * is only seen from here. 0 removes the file. */
#define WORKER_MARK "/tmp_bt/wifisync/worker"
static void worker_mark(uint32_t tid) {
    char d[12], out[12];
    uint32_t n = 0, i = 0;
    if (!tid) { (void)sc3(SYS_unlink, (int)WORKER_MARK, 0, 0); return; }
    while (tid) { d[n++] = (char)('0' + tid % 10u); tid /= 10u; }
    while (n) out[i++] = d[--n];
    out[i++] = '\n';
    (void)write_file(WORKER_MARK, out, i, 0);
}

/* That worker is still running: /proc/self/task/<tid>/comm says "wifisync"
 * (the name it gave itself; a reused tid of an im.elf thread does not). */
static uint32_t worker_alive(void) {
    char b[24], path[40], d[12];
    uint32_t n = 0, tid = 0, i = 0, k = 0, v;
    const char *s = "/proc/self/task/";
    if (read_file(WORKER_MARK, b, sizeof(b), &n) != 0 || ws_parse_u32(b, &tid) != 0 || !tid) return 0;
    while (*s) path[i++] = *s++;
    for (v = tid; v; v /= 10u) d[k++] = (char)('0' + v % 10u);
    while (k) path[i++] = d[--k];
    for (s = "/comm"; *s; ) path[i++] = *s++;
    path[i] = 0;
    if (read_file(path, b, sizeof(b), &n) == 0 && ws_comm_is(b, n, "wifisync")) return tid;
    (void)sc3(SYS_unlink, (int)WORKER_MARK, 0, 0);
    return 0;
}

/* Mod Loader v2 zeroes the whole state before ws_on(1) runs, also under a
 * worker that outlived OFF: ON can refuse to start, not undo that. The old
 * thread still calls through ws_server, and a zeroed fs or io pointer there
 * is a jump to address 0 inside im.elf. Give back what it calls through. The
 * session stays 0, so should_stop() is true and each of its loops ends at
 * its next check. */
static void old_worker_callbacks(void) {
    ws_server *s = &WS_STATE->srv;
    s->plat.should_stop = platform_should_stop;     /* first: its loops end */
    s->plat.now_ms = platform_now_cb;
    s->plat.log = platform_log_cb;
    s->plat.yield = platform_yield;
    s->io = WS_STATE->io;
    s->io_cap = sizeof(WS_STATE->io);
    s->fs.stat = wfs_stat;
    s->fs.open = wfs_open;
    s->fs.read = wfs_read;
    s->fs.close = wfs_close;
    s->cat.list = fsys_cat_list;
    s->cat.stat = fsys_cat_stat;
    (void)fsys_resolve();       /* wfs_* answer -1 until the Fsys entry points are back */
}

static void ws_worker(void) {
    /* The listener this thread was started with: it polls, accepts on and
     * closes this one, whatever WS_STATE->listen_fd holds later. */
    int lfd = WS_STATE->listen_fd;
    uint32_t last_health_ms = 0, last_mono = platform_now(), last_wall = platform_sleep_clock_ms();
    uint32_t last_real = clock_ms(0 /*CLOCK_REALTIME*/, 0);
    uint32_t session = WS_STATE->session;
    WS_STATE->worker_tid = (uint32_t)sc3(224 /*SYS_gettid*/, 0, 0, 0);
    WS_STATE->worker_running = 1;
    (void)sc3(SYS_prctl, 15 /*PR_SET_NAME*/, (int)"wifisync", 0);   /* this thread only */
    worker_mark(WS_STATE->worker_tid);
    platform_log("worker_start", 0);
    {
        /* The worker is cloned from the camera's menu thread and inherits its
         * scheduling class. A real-time worker doing long Fsys reads can
         * starve the Wi-Fi driver's threads (bcmdhd SDIO/DPC). Record the
         * inherited class first, then run as a normal task (SCHED_OTHER,
         * nice 0), as the ap.sh child already does. */
        int prm = 0;                                    /* struct sched_param */
        int pol = sc3(SYS_sched_getscheduler, 0, 0, 0);
        (void)sc3(SYS_sched_getparam, 0, (int)&prm, 0);
        WS_STATE->srv.worker_policy_was = (uint32_t)pol;
        WS_STATE->srv.worker_prio_was = (uint32_t)prm;
        platform_log("worker_sched", (uint32_t)pol);
        platform_log("worker_sched_prio", (uint32_t)prm);
        prm = 0;
        (void)sc3(SYS_sched_setscheduler, 0, 0 /* SCHED_OTHER */, (int)&prm);
        (void)sc3(SYS_setpriority, 0 /* PRIO_PROCESS: this thread */, 0, 0);
        WS_STATE->srv.worker_policy = (uint32_t)sc3(SYS_sched_getscheduler, 0, 0, 0);
        platform_log("worker_sched_now", WS_STATE->srv.worker_policy);
    }
    while (!WS_STATE->stop_flag && session && WS_STATE->session == session) {
        uint32_t beat = platform_now(), wall = platform_sleep_clock_ms(), wake_gen;
        uint32_t real = clock_ms(0, 0);
        int32_t gap = (int32_t)((wall - last_wall) - (beat - last_mono));
        int woke = 0;
        WS_STATE->srv.worker_beat_ms = beat - WS_STATE->srv.start_ms;
        /* Without the hook the real-time clock counts too: on the one sleep
         * logged with a mod the sleep clock showed no gap. A date set
         * forward then reads as a sleep (Wi-Fi off until a restart). */
        if (WS_STATE->hook_unavail && (int32_t)((real - last_real) - (beat - last_mono)) > gap)
            gap = (int32_t)((real - last_real) - (beat - last_mono));
        last_real = real;
        /* The sleep clock ran ahead of the monotonic one: the camera slept. */
        if (last_wall && wall && gap > 5000) {
            woke = 1;
            platform_log("wake_detected", (uint32_t)gap);
        }
        last_mono = beat;
        last_wall = wall;
        wake_gen = WS_STATE->resumed;       /* the suspend im.elf just ended, 0 none */
        if (wake_gen || (woke && !WS_STATE->srv.suspend_hook)) {
            /* Back from a camera suspend. Torn down before it: cold start.
             * Otherwise our driver stayed loaded and the chip lost power:
             * mark it dead before anything can issue an ioctl. */
            uint32_t plan;
            if (WS_STATE->resumed == wake_gen) WS_STATE->resumed = 0;
            plan = ws_on_wake(&WS_STATE->srv, ap_owns_modules());
            WS_DMB();
            if (wake_gen && WS_STATE->susp_gen != wake_gen) {
                /* im.elf began the next suspend before this wake was handled:
                 * its teardown owns the AP again (ws_on_wake cleared the flag). */
                WS_STATE->srv.suspending = 1;
                platform_log("wake_superseded", wake_gen);
            }
            platform_log("wake", plan);
            if (plan == WS_WAKE_DEAD) {
                platform_log("chip_dead", WS_DEAD_WAKE);
                (void)write_file(AP_CHIP_DEAD_MARK, "1\n", 2u, 0);
            } else if (!WS_STATE->stop_flag && !WS_STATE->srv.suspending) {
                dead_chip_cold_start();
            }
            last_health_ms = beat;
        } else if (WS_STATE->srv.suspending) {
            /* Between the pre-suspend teardown and the resume: start nothing. */
            last_health_ms = beat;
        } else if (woke) {
            platform_log("wake_no_suspend", 0);     /* no write seen: the kernel log decides */
        }
        if (woke || (uint32_t)(beat - last_health_ms) >= 5000u) chip_check_kmsg();   /* no fork */
        if (WS_STATE->srv.suspending) {
            /* nothing until the resume */
        } else if (WS_STATE->srv.chip_dead) {
            if (dead_chip_step() && !WS_STATE->stop_flag) dead_chip_cold_start();
            last_health_ms = beat;
        } else if (woke || (uint32_t)(beat - last_health_ms) >= 5000u) {      /* every 5 s, no fork */
            uint32_t h = ap_health_bits();
            uint32_t power = WS_STATE->srv.power;
            last_health_ms = beat;
            ap_logs_cap();
            if (h != WS_STATE->srv.ap_health) platform_log("ap_health", h);
            WS_STATE->srv.ap_health = h;
            /* Only while the AP should be up: not in deep standby, not OFF. */
            if (power == WS_POWER_ACTIVE || (power == WS_POWER_STANDBY && !WS_STATE->standby_deep)) {
                uint32_t act = ws_ap_watch(&WS_STATE->srv, h, beat, woke);
                if (act & WS_AP_LOST) platform_log("ap_lost", h);
                if ((act & WS_AP_RECOVER) && !WS_STATE->stop_flag) ap_recover();
            }
        }
        struct pollfd_ p;
        p.fd = lfd;
        p.events = POLLIN;
        p.revents = 0;
        int pr = sc3(SYS_poll, (int)&p, 1, 200);
        int step = ws_poll_step(pr, (uint32_t)(uint16_t)p.revents);
        if (step == WS_POLL_BACKOFF) delay_ms(100);   /* poll did not wait: do not spin */
        if (step == WS_POLL_ACCEPT) {
            int fd = sc3(SYS_accept, lfd, 0, 0);
            if (fd < 0) delay_ms(100);     /* a pending connection accept refuses would spin */
            if (fd >= 0) {
                ws_conn k;
                struct timeval_ { int32_t sec; int32_t usec; } tv;
                int sb = 524288;
                int nodelay = 1;
                tv.sec = 5;
                tv.usec = 0;
                (void)sc6(SYS_setsockopt, fd, SOL_SOCKET, 20 /*SO_RCVTIMEO*/,  (int)&tv,      8, 0);
                (void)sc6(SYS_setsockopt, fd, SOL_SOCKET, 21 /*SO_SNDTIMEO*/,  (int)&tv,      8, 0);
                (void)sc6(SYS_setsockopt, fd, SOL_SOCKET, 7  /*SO_SNDBUF*/,    (int)&sb,      4, 0);
                {
                    /* What the kernel granted (capped by wmem_max), for /status. */
                    int got = 0, glen = 4;
                    if (sc6(SYS_getsockopt, fd, SOL_SOCKET, 7 /*SO_SNDBUF*/, (int)&got, (int)&glen, 0) == 0)
                        WS_STATE->srv.tcp_sndbuf = (uint32_t)got;
                }
                (void)sc6(SYS_setsockopt, fd, 6 /*IPPROTO_TCP*/, 1 /*TCP_NODELAY*/, (int)&nodelay, 4, 0);
                k.ctx = (void *)(uint32_t)fd;
                k.recv = sock_recv;
                k.send = sock_send;
                k.wait = sock_wait;
                k.idle = sock_idle;
                k.gone = sock_gone;
                (void)ws_http_serve(&WS_STATE->srv, &k);
                ml_close(fd);
            }
        }
        maintenance();
        /* Per-file acks can record a photo without moving the watermark:
         * save on either change, here on the worker, never on the menu thread. */
        if (!platform_should_stop(0) &&
            (WS_STATE->srv.q.ack != WS_STATE->saved_ack || WS_STATE->srv.acks != WS_STATE->saved_acks)) {
            save_state(ws_saved_ack(&WS_STATE->srv), ws_saved_floor(&WS_STATE->srv));
            WS_STATE->saved_ack = WS_STATE->srv.q.ack;
            WS_STATE->saved_acks = WS_STATE->srv.acks;
        }
    }
    platform_log("worker_stop", 0);
    if (lfd >= 0) ml_close(lfd);
    if (WS_STATE->listen_fd == lfd) WS_STATE->listen_fd = -1;
    WS_STATE->worker_running = 0;
    /* Last: ON is refused while this file names a live "wifisync" thread, so
     * once it is gone this thread must not write to the state any more (a
     * new ON may already have set it up again). */
    worker_mark(0);
}

/* -------------------------------------------------------------- config */

static void cfg_defaults(ws_config *c) {
    ws_memset(c, 0, sizeof(*c));
    {
        const char *s = "A6400-5G-SYNC";
        uint32_t i = 0;
        while (s[i]) { c->ssid[i] = s[i]; i++; }
    }
    {
        const char *s = "a6400-wifisync";
        uint32_t i = 0;
        while (s[i]) { c->psk[i] = s[i]; i++; }
    }
    {
        const char *s = "A:/DCIM/100MSDCF";
        uint32_t i = 0;
        while (s[i]) { c->dcim_dir[i] = s[i]; i++; }
    }
    c->first_index = 1;
    c->probe_forward = 8;
    c->probe_back = 8;
    c->discover_span = 9999;
    c->discover_miss_limit = 512;
    c->scan_budget = 128;
    c->min_jpg = 1024;
    c->min_arw = 100000;
    c->idle_sec = 45;
    c->channel = 36;
    c->width = 80;
    c->camera_id = 0xA6400000u;
}

static void copy_val(char *dst, uint32_t cap, const char *v, uint32_t n) {
    uint32_t i = 0;
    while (i < n && v[i] && i + 1u < cap) { dst[i] = v[i]; i++; }
    dst[i] = 0;
}

/* Read A:/mods/wifisync.cfg through Fsys (read-only). Returns 1 when it has a
 * folder= line. Only ws_on() stores that in custom_folder: ws_cfg() runs on
 * the menu thread while the worker reads custom_folder, and clearing it
 * there for a moment let the worker switch folders and drop the delivered
 * record. */
static int load_config(ws_config *c) {
    char path[WS_PATH_MAX];
    void *h = 0;
    char buf[WS_CFG_MAX];         /* the whole file (WS_CFG_MAX - 1 bytes read) */
    const char *pre = "A:/mods/wifisync.cfg";
    uint32_t i = 0;
    int folder = 0;
    cfg_defaults(c);
    while (pre[i]) { path[i] = pre[i]; i++; }
    path[i] = 0;
    WS_STATE->pin_cfg.why = WS_PIN_E_CFG_ABSENT;
    if (WS_STATE->fsys.ready && WS_STATE->fsys.open(path, (uint32_t *)&h, 1) == 0) {
        int n = WS_STATE->fsys.read((int)(uint32_t)h, buf, (int)sizeof(buf) - 1);
        WS_STATE->fsys.close((int)(uint32_t)h);
        if (n > 0) {
            buf[n] = 0;
            folder = ws_parse_cfg(c, buf);
            /* wl_reg_on=: the Wi-Fi power pin of this unit, if the owner wrote it. */
            (void)ws_pin_cfg_scan(buf, (uint32_t)n, &WS_STATE->pin_cfg);
            platform_log("config_sd", (uint32_t)n);
        }
    } else {
        platform_log("config_default", 0);
    }
    /* The radio file: wifisync.cfg's nvram= when set, else the camera
     * profile's (the body's radio: high/bcm4339_H_14.txt on the ILCE-6400). */
    if (!c->nvram[0] && camera_profile()) {
        const ws_camera_profile *p = camera_profile();
        for (i = 0; i + 1u < sizeof(c->nvram) && i < sizeof(p->nvram) && p->nvram[i]; i++) c->nvram[i] = p->nvram[i];
        c->nvram[i] = 0;
    }
    return folder;
}

/* Write the effective config for ap.sh (submenu choices win over the SD file). */
static void cfg_append(char *out, uint32_t *o, uint32_t cap, const char *s) {
    while (*s && *o + 1u < cap) out[(*o)++] = *s++;
}

static void cfg_append_u2(char *out, uint32_t *o, uint32_t cap, uint32_t v) {
    char d[3];
    d[0] = (char)('0' + (v / 10u) % 10u);
    d[1] = (char)('0' + v % 10u);
    d[2] = 0;
    cfg_append(out, o, cap, d);
}

static void write_effective_cfg(const ws_config *c) {
    char out[384];
    uint32_t o = 0;
    cfg_append(out, &o, sizeof(out), "ssid=");
    cfg_append(out, &o, sizeof(out), c->ssid);
    cfg_append(out, &o, sizeof(out), "\npsk=");
    cfg_append(out, &o, sizeof(out), c->psk);
    cfg_append(out, &o, sizeof(out), "\nchannel=");
    cfg_append_u2(out, &o, sizeof(out), c->channel);
    cfg_append(out, &o, sizeof(out), "\nwidth=");
    cfg_append_u2(out, &o, sizeof(out), c->width);
    cfg_append(out, &o, sizeof(out), "\nstandby=");
    cfg_append(out, &o, sizeof(out), c->standby_mode ? "deep" : "low");
    /* ap.sh's own keys, which it reads only from this file. */
    if (c->nvram[0]) {
        cfg_append(out, &o, sizeof(out), "\nnvram=");
        cfg_append(out, &o, sizeof(out), c->nvram);
    }
    cfg_append(out, &o, sizeof(out), "\ncountry=");
    cfg_append(out, &o, sizeof(out), c->country);
    cfg_append(out, &o, sizeof(out), "\nallow_2g=");
    cfg_append(out, &o, sizeof(out), c->allow_2g ? "1" : "0");
    cfg_append(out, &o, sizeof(out), "\n");
    /* Whole or not at all: ap.sh `up` (run by the worker on a wake or a
     * recovery) may read it at any time, and a file caught empty makes it
     * fall back to the published default passphrase. Written on the menu
     * thread only (ON, ws_cfg). */
    if (write_file("/tmp_bt/wifisync/wifisync.cfg.m", out, o, 0) == 0)
        (void)sc3(SYS_rename, (int)"/tmp_bt/wifisync/wifisync.cfg.m", (int)"/tmp_bt/wifisync/wifisync.cfg", 0);
}

/* ------------------------------------------------------------- lifecycle */

static void apply_submenu(ws_config *c) {
    uint8_t *cfg = WS_STATE->cfg;
    c->standby_mode = (cfg[0] == 1) ? 1 : 0;
    if (cfg[1] == 1) c->width = 40;
    else if (cfg[1] == 2) c->width = 20;
    else c->width = 80;
    if (cfg[2] == 1) c->channel = 40;
    else if (cfg[2] == 2) c->channel = 44;
    else if (cfg[2] == 3) c->channel = 48;
    else c->channel = 36;
    WS_STATE->standby_deep = (cfg[0] == 1) ? 1u : 0u;
    if (WS_STATE->standby_deep && WS_STATE->hook_unavail) {
        /* Deep standby is ap.sh down and up again: chip commands at times a
         * sleep may have gone unseen. Not without the hook. */
        WS_STATE->standby_deep = 0;
        platform_log("standby_deep_refused_no_hook", 0);
    }
}

static int bind_listener(uint16_t port) {
    int fd, one = 1;
    struct sockaddr_in addr;
    fd = sc3(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    (void)sc6(SYS_setsockopt, fd, SOL_SOCKET, SO_REUSEADDR, (int)&one, 4, 0);
    ws_memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)((port >> 8) | (port << 8));   /* htons */
    addr.sin_addr = 0;                                        /* INADDR_ANY */
    if (sc3(SYS_bind, fd, (int)&addr, sizeof(addr)) != 0) { ml_close(fd); return -1; }
    if (sc3(SYS_listen, fd, 2, 0) != 0) { ml_close(fd); return -1; }
    return fd;
}

__attribute__((used, visibility("hidden"))) void ws_hook_note(void) {
    if (WS_STATE->ready) ws_note_capture(&WS_STATE->srv);
}

static int load_state(uint32_t *acked_index) {
    char buf[64];
    uint32_t len = 0, ack = 0, acked = 0;
    *acked_index = 0;
    if (read_file("/tmp_bt/wifisync/state.txt", buf, sizeof(buf), &len) != 0) return 0;
    if (ws_strneq(buf, "ack=", 4)) (void)ws_parse_u32(buf + 4, &ack);
    {
        const char *key = "acked_index=";
        const char *p = buf;
        while (*p) {
            if (ws_strneq(p, key, 12)) {
                (void)ws_parse_u32(p + 12, &acked);
                break;
            }
            p++;
        }
    }
    *acked_index = acked;
    return (int)ack;
}

/* ON cannot go on after it bound the port: free it and leave no AP behind.
 * Without a worker and the suspend hook nothing would watch an AP left up,
 * and port 8765 left bound would refuse every later ON. */
static void on_abort(void) {
    ws_power_off(&WS_STATE->srv);          /* nothing to do when the AP never came up */
    guard_modules_left();
    WS_STATE->ready = 0;
    ml_close(WS_STATE->listen_fd);
    WS_STATE->listen_fd = -1;
}

/* ---- the universal mod at ON: resolve, compare, decide ------------------
 * Everything here reads; nothing of the camera is written before on_prepare()
 * has decided (the capture hook, at the very end of ON, is the first write). */

#define WS_IM_PATH_MAX 64u

static const char ws_sys_power_state[] = "/sys/power/state";   /* NUL included, as the resolver */

static int bytes_end_with(const char *p, uint32_t n, const char *suffix) {
    uint32_t k = ws_strlen(suffix), i;
    if (n < k) return 0;
    for (i = 0; i < k; i++)
        if (p[n - k + i] != suffix[i]) return 0;
    return 1;
}

static int bytes_start_with(const char *p, uint32_t n, const char *prefix) {
    uint32_t i;
    for (i = 0; prefix[i]; i++)
        if (i >= n || p[i] != prefix[i]) return 0;
    return 1;
}

/* The path of a /proc/self/maps line (after its five fields), 0 when none. */
static const char *maps_line_path(const char *line, uint32_t n, uint32_t *plen) {
    uint32_t i = 0, f;
    for (f = 0; f < 5u; f++) {
        while (i < n && line[i] != ' ') i++;
        while (i < n && line[i] == ' ') i++;
    }
    if (i >= n || line[i] != '/') return 0;
    *plen = n - i;
    return line + i;
}

/* The pin unit's log lines. "pin_read_start", written just before Sony's
 * backup call (no timeout), goes to the file even when the log is full: if
 * that call never returns, it is the last line there. */
static void pin_log_cb(void *ctx, const char *msg, uint32_t value) {
    (void)ctx;
    platform_log_line(msg, value, ws_streq(msg, "pin_read_start"));
}

#ifndef WS_FOUND_STUB
/* One maps line into the images; the first path ending in /im.elf names
 * im.elf; libc's executable mapping (/lib/libc-*.so) bounds a bound GOT word. */
static void maps_feed(struct ws_found *f, const char *line, uint32_t n, char *im, uint32_t *im_len) {
    const char *path;
    uint32_t pl = 0, rc, k, adv = 0;
    path = maps_line_path(line, n, &pl);
    if (!path) return;
    if (!*im_len && pl < WS_IM_PATH_MAX && bytes_end_with(path, pl, "/im.elf")) {
        for (k = 0; k < pl; k++) im[k] = path[k];
        im[pl] = 0;
        *im_len = pl;
    }
    rc = rs_maps_line(&f->img[WS_IMG_MPR], line, n, LIBMPR_PATH);
    if (rc && !f->open_rc[WS_IMG_MPR]) f->open_rc[WS_IMG_MPR] = rc;
    rc = rs_maps_line(&f->img[WS_IMG_FSYS], line, n, LIBFSYS_PATH);
    if (rc && !f->open_rc[WS_IMG_FSYS]) f->open_rc[WS_IMG_FSYS] = rc;
    rc = rs_maps_line(&f->img[WS_IMG_BACKUP], line, n, WS_PIN_LIB_PATH);
    if (rc && !f->open_rc[WS_IMG_BACKUP]) f->open_rc[WS_IMG_BACKUP] = rc;
    if (*im_len) {
        rc = rs_maps_line(&f->img[WS_IMG_IM], line, n, im);
        if (rc && !f->open_rc[WS_IMG_IM]) f->open_rc[WS_IMG_IM] = rc;
    }
    if (bytes_end_with(path, pl, ".so") &&
        (bytes_start_with(path, pl, "/lib/libc-") || bytes_start_with(path, pl, "/lib/libpthread-"))) {
        uint32_t lo = parse_hex_u32(line, &adv), hi;
        const char *q = line + adv;
        int libc = path[8] == 'c';               /* "/lib/libc-" or "/lib/libpthread-" */
        if (adv && q < line + n && *q == '-') {
            hi = parse_hex_u32(q + 1, &adv);
            q += 1u + adv;
            if (adv && q + 4 < line + n && q[1] == 'r' && q[3] == 'x' && hi > lo) {
                if (libc && !f->libc_lo) { f->libc_lo = lo; f->libc_hi = hi; }
                if (!libc && !f->pthread_lo) { f->pthread_lo = lo; f->pthread_hi = hi; }
            }
        }
    }
}

/* /proc/self/maps, read once: the images, then their ELF headers. */
static __attribute__((noinline)) void found_images(struct ws_found *f) {
    int fd = ml_open("/proc/self/maps", O_RDONLY);
    char buf[512], line[256], im[WS_IM_PATH_MAX];
    uint32_t lp = 0, im_len = 0, k;
    int n, i;
    for (k = 0; k < WS_IMG_COUNT; k++) rs_image_init(&f->img[k]);
    if (fd < 0) {
        for (k = 0; k < WS_IMG_COUNT; k++) f->open_rc[k] = RS_E_NO_BASE;
        return;
    }
    while ((n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                line[lp] = 0;
                maps_feed(f, line, lp, im, &im_len);
                lp = 0;
            } else if (lp + 1u < sizeof(line)) {
                line[lp++] = buf[i];
            }
        }
    }
    ml_close(fd);
    for (k = 0; k < WS_IMG_COUNT; k++)
        if (!f->open_rc[k]) f->open_rc[k] = rs_elf_open(&f->img[k], k == WS_IMG_IM ? RS_ET_EXEC : RS_ET_DYN);
}

static __attribute__((noinline)) void found_fsys(struct ws_found *f) {
    uint32_t k;
    const rs_image *img = &f->img[WS_IMG_FSYS];
    f->fsys_rc = f->open_rc[WS_IMG_FSYS] ? f->open_rc[WS_IMG_FSYS] : rs_fsys_resolve(img, &f->fsys);
    for (k = 0; k < WS_FSYS_FNS; k++)
        f->fsys_fn[k] = f->fsys_rc == RS_OK ? (img->bias + f->fsys.addr[k]) | 1u : 0u;
}

/* ConPutWriteStill, with `jump` (the trampoline this ON would use) accepted
 * as ours at the site. */
static __attribute__((noinline)) void found_conput(struct ws_found *f, const uint8_t *jump) {
    const rs_image *img = &f->img[WS_IMG_MPR];
    f->conput_rc = f->open_rc[WS_IMG_MPR] ? f->open_rc[WS_IMG_MPR]
                                          : rs_conput_resolve(img, ws_con_put_orig, jump, &f->conput);
    f->site = f->conput_rc == RS_OK ? img->bias + f->conput.site : 0u;
}

/* A GOT word bound into libc's or libpthread's executable mapping. */
static int got_word_bound(const rs_image *img, uint32_t slot, const struct ws_found *f) {
    uint32_t w, st;
    return rs_got_word(img, slot, f->libc_lo, f->libc_hi, &w, &st) == RS_OK ||
           (f->pthread_lo && rs_got_word(img, slot, f->pthread_lo, f->pthread_hi, &w, &st) == RS_OK);
}

/* The /sys/power/state writer of im.elf. The resolver takes a GOT word that
 * is the lazy stub or an address in libc; two more forms are taken here, and
 * then the string and its load are looked up the same way:
 *   - both words already hold our two hooks (an ON whose OFF did not run):
 *     susp_ours; only one of them: susp_mixed, not ours to repair;
 *   - libpthread's cancellable open and close: glibc 2.11's libpthread
 *     exports them, and im.elf's GOT binds them there when libpthread is
 *     loaded before libc (as in the reference layout).
 * Any other word (another mod's hook, for one) stays a refusal (RS_E_GOT_WORD). */
static __attribute__((noinline)) void found_suspend(struct ws_found *f) {
    const rs_image *img = &f->img[WS_IMG_IM];
    rs_suspend *u = &f->susp;
    uint32_t rc;
    f->susp_ours = f->susp_mixed = 0;
    if (f->open_rc[WS_IMG_IM]) {
        f->susp_rc = f->open_rc[WS_IMG_IM];
        return;
    }
    rc = rs_suspend_resolve(img, f->libc_lo, f->libc_hi, u);
    if (rc == RS_E_GOT_WORD && u->step == 2u) {
        uint32_t wo = *(volatile uint32_t *)(img->bias + u->open_slot);
        uint32_t wc = *(volatile uint32_t *)(img->bias + u->close_slot);
        int oo = wo == (uint32_t)im_open_hook, oc = wc == (uint32_t)im_close_hook;
        if (oo != oc) {
            f->susp_mixed = 1;
        } else if (oo || (got_word_bound(img, u->open_slot, f) && got_word_bound(img, u->close_slot, f))) {
            f->susp_ours = (uint32_t)oo;
            u->step = 3;
            rc = rs_find_string(img, (const uint8_t *)ws_sys_power_state,
                                (uint32_t)sizeof(ws_sys_power_state), &u->path);
            if (!rc) {
                u->step = 4;
                rc = rs_find_code_ref(img, img->bias + u->path, &u->literal, &u->ldr);
            }
            if (!rc) u->step = 0;
        }
    }
    f->susp_rc = rc;
}

/* The Wi-Fi power pin from libbackup.so: two calls of Backup_read_4Byte, on
 * this (the menu) thread, once per ON. */
static __attribute__((noinline)) void found_pin(struct ws_found *f, ws_pin_camera *cam) {
    (void)ws_pin_rs_read(&f->img[WS_IMG_BACKUP], f->open_rc[WS_IMG_BACKUP], cam, pin_log_cb, 0);
}
#endif /* WS_FOUND_STUB */

#ifndef WS_FOUND_IMAGES                 /* the host shim stands in for the running camera */
#define WS_FOUND_IMAGES(f)     found_images(f)
#define WS_FOUND_FSYS(f)       found_fsys(f)
#define WS_FOUND_CONPUT(f, j)  found_conput(f, j)
#define WS_FOUND_SUSPEND(f)    found_suspend(f)
#define WS_FOUND_PIN(f, cam)   found_pin(f, cam)
#endif

/* /version.txt and /proc/version, read once at ON. */
static __attribute__((noinline)) void identity_read(void) {
    char sys[WS_ID_SYS_READ + 1u], kv[WS_ID_KVER_READ + 1u];
    uint32_t sn = 0, kn = 0, i = 0;
    int so = read_file(VERSION_PATH, sys, sizeof(sys), &sn) == 0;
    int ko = read_file("/proc/version", kv, sizeof(kv), &kn) == 0;
    ws_identity_parse(&WS_STATE->ident, so ? sys : 0, sn, ko ? kv : 0, kn);
    if (ko && kn > 8u)
        while (i + 1u < sizeof(WS_STATE->fw_line) && kv[i] && kv[i] != '\n') { WS_STATE->fw_line[i] = kv[i]; i++; }
    WS_STATE->fw_line[i] = 0;
}

/* 1 when the radio settings file ap.sh will load exists: nvram= (the card's or
 * the camera profile's), else the first of the two names Sony's firmwares use. */
static int radio_file(const char *name) {
    char path[96];
    const char *pre = "/usr/share/network/nvram/";
    uint32_t i = 0, k = 0;
    int fd;
    while (pre[k]) path[i++] = pre[k++];
    for (k = 0; name[k] && i + 1u < sizeof(path); k++) path[i++] = name[k];
    path[i] = 0;
    if (name[k]) return 0;
    fd = ml_open(path, O_RDONLY);
    if (fd < 0) return 0;
    ml_close(fd);
    return 1;
}

static __attribute__((noinline)) int radio_found(const ws_config *c) {
    if (c->nvram[0]) return radio_file(c->nvram);
    return radio_file("high/bcm4339_H_14.txt") || radio_file("2_4GHz_high_5GHz_high/bcm4339_H_H_14.txt");
}

static void str_set(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static uint32_t put_dec(char *out, uint32_t v) {
    char d[10];
    uint32_t n = 0, i = 0;
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < sizeof(d));
    while (n) out[i++] = d[--n];
    return i;
}

/* The Fsys entries in use (profile or resolver) as called: a Thumb address.
 * The six pointers of WS_STATE->fsys are in WS_FSYS_* order (a switch here
 * became a TBB jump table, which the packaging forbids). */
_Static_assert(WS_FSYS_OPEN == 0u && WS_FSYS_READ == 1u && WS_FSYS_CLOSE == 2u && WS_FSYS_STAT == 3u &&
               WS_FSYS_FINDFIRST == 4u && WS_FSYS_FINDNEXT == 5u, "fsys_entry reads the pointers in this order");
static uint32_t fsys_entry(uint32_t k) {
    return (uint32_t)((const volatile uintptr_t *)(const void *)&WS_STATE->fsys)[k];
}

/* What the resolver found (logged once per ON, the .dynamic form included:
 * study 2.3, the form Sony's loader leaves in memory). */
static __attribute__((noinline)) void found_log(const struct ws_found *f) {
    platform_log("rs_lib_mpr", f->open_rc[WS_IMG_MPR]);
    platform_log("rs_lib_fsys", f->open_rc[WS_IMG_FSYS]);
    platform_log("rs_im_elf", f->open_rc[WS_IMG_IM]);
    platform_log("rs_lib_backup", f->open_rc[WS_IMG_BACKUP]);
    platform_log("dyn_form_mpr", f->img[WS_IMG_MPR].dyn_form);
    platform_log("dyn_form_fsys", f->img[WS_IMG_FSYS].dyn_form);
    platform_log("dyn_form_im", f->img[WS_IMG_IM].dyn_form);
    platform_log("dyn_form_backup", f->img[WS_IMG_BACKUP].dyn_form);
    platform_log("rs_libc", f->libc_lo ? 1u : 0u);
    platform_log("rs_libpthread", f->pthread_lo ? 1u : 0u);
    platform_log("rs_fsys", f->fsys_rc);
    if (f->fsys_rc != RS_OK && !f->open_rc[WS_IMG_FSYS]) {
        platform_log("rs_fsys_fn", f->fsys.fn);
        platform_log("rs_fsys_why", f->fsys.why);
    }
}

/* Decide this ON. Returns 0: go on, *cfg read, the capture hook planned when
 * one is used (*watch_why: why the card watcher runs instead, 0 when it does
 * not), the suspend writer and the Wi-Fi pin chosen; -1: refused and logged,
 * nothing of the camera written. */
static __attribute__((noinline)) int on_prepare(ws_config *cfg, uint32_t *watch_why) {
    struct ws_found *f = &WS_STATE->found;
    const ws_camera_profile *p;
    uint8_t jump[WS_CAPTURE_LEN];
    uint32_t differs = 0, found = 0, resolved = 0, k, n;
    int prc, shadow, p_site, p_susp, r_susp, listed;

    identity_read();
    listed = ws_trust_lookup(WS_STATE->ident.body_code, WS_STATE->ident.build) != WS_TRUST_UNKNOWN;
    /* The camera profile of this body and build (-2: none; -1: it matched,
     * and its own checks refused, as before). */
    prc = fsys_resolve();
    if (prc == -1) {
        platform_log("on_refused_fsys", 0);
        return -1;
    }
    p = prc == 0 ? camera_profile() : 0;

    /* The resolver: the four images and the six Fsys entries. */
    WS_FOUND_IMAGES(f);
    WS_FOUND_FSYS(f);
    found_log(f);
    if (f->fsys_rc == RS_OK) found |= WS_RSV_FSYS;

    /* Fsys reads wifisync.cfg before the mode is known: only entries both
     * sources agree on (the resolver's alone when no profile matched). */
    if (p) {
        for (k = 0; k < WS_FSYS_FNS && f->fsys_rc == RS_OK; k++)
            if (f->fsys_fn[k] != fsys_entry(k)) break;
        if (f->fsys_rc != RS_OK || k < WS_FSYS_FNS) {
            differs |= WS_RSV_FSYS;
            WS_STATE->fsys.ready = 0;            /* not called: the config stays the default */
        }
    } else if (f->fsys_rc == RS_OK) {
        WS_STATE->fsys.open       = (fsys_open_t)f->fsys_fn[WS_FSYS_OPEN];
        WS_STATE->fsys.read       = (fsys_read_t)f->fsys_fn[WS_FSYS_READ];
        WS_STATE->fsys.close      = (fsys_close_t)f->fsys_fn[WS_FSYS_CLOSE];
        WS_STATE->fsys.stat       = (fsys_stat_t)f->fsys_fn[WS_FSYS_STAT];
        WS_STATE->fsys.find_first = (fsys_findfirst_t)f->fsys_fn[WS_FSYS_FINDFIRST];
        WS_STATE->fsys.find_next  = (fsys_findnext_t)f->fsys_fn[WS_FSYS_FINDNEXT];
        WS_STATE->fsys.ready = 1;
    }
    if (WS_STATE->fsys.ready) resolved |= WS_RES_FSYS;
    WS_STATE->custom_folder = (uint32_t)load_config(cfg);
    /* resolver=shadow: the profile decides and the resolver must agree. With
     * no profile there is nothing to shadow: the resolver's values are the
     * only ones (and the trust table below limits what they may do). */
    shadow = p && !cfg->resolver_decide;
    platform_log("resolver_decide", cfg->resolver_decide);

    /* ConPutWriteStill: our jump there must be the one this mode uses. */
    if ((shadow && WS_STATE->site_jump == 2u) || (!shadow && WS_STATE->site_jump == 1u)) {
        platform_log("capture_hook_other_mode", WS_STATE->site_jump);
        platform_log("on_refused_capture_hook", 0);
        return -1;
    }
    if (shadow) {
        uint32_t tramp = 0;
        (void)capture_site(&tramp);
        for (k = 0; k < 8u; k++) jump[k] = ws_jump_head[k];
        for (k = 0; k < 4u; k++) jump[8u + k] = (uint8_t)(tramp >> (k * 8u));
    } else {
        ws_tramp_jump(jump);
    }
    WS_FOUND_CONPUT(f, jump);
    platform_log("rs_capture", f->conput_rc);
    if (f->conput_rc == RS_OK) {
        found |= WS_RSV_CAPTURE;
        platform_log("rs_capture_off", f->conput.site);
        platform_log("rs_literal_form", f->conput.literal_form);
    }
    p_site = p && !WS_STATE->no_capture_site && WS_STATE->mpr_base;
    if (p) {
        uint32_t tramp = 0, ps = p_site ? capture_site(&tramp) : 0u;
        if ((f->conput_rc == RS_OK) != (p_site != 0) || (p_site && f->site != ps)) differs |= WS_RSV_CAPTURE;
    }
    if (shadow ? p_site : f->conput_rc == RS_OK) resolved |= WS_RES_CAPTURE;

    /* The /sys/power/state writer and its GOT words. A word that is neither
     * the lazy stub, nor in libc or libpthread, nor our own hook (another
     * mod's hook, for one) is not found: with a profile, a difference. */
    p_susp = p ? (int)suspend_hook_check() : 1;
    WS_FOUND_SUSPEND(f);
    r_susp = f->susp_rc == RS_OK;
    platform_log("rs_suspend", f->susp_rc);
    if (!r_susp) platform_log("rs_suspend_step", f->susp.step);
    if (p_susp == 2 || f->susp_mixed) {
        platform_log("on_refused_hook", 2);      /* one GOT word ours, not the other */
        return -1;
    }
    if (r_susp) found |= WS_RSV_SUSPEND;
    if (p) {
        const ws_hook_profile *hp = p_susp == 0 ? hook_profile_in_use() : 0;
        if ((hp != 0) != (r_susp != 0)) {
            differs |= WS_RSV_SUSPEND;
        } else if (hp) {
            const ws_hook_range *fn = &hp->range[WS_HOOK_FN];
            uint32_t b = f->img[WS_IMG_IM].bias, ldr = b + f->susp.ldr;
            if (b + f->susp.path != hp->range[WS_HOOK_PATH].addr || b + f->susp.open_slot != hp->open_got ||
                b + f->susp.close_slot != hp->close_got || ldr < fn->addr || ldr - fn->addr >= fn->len)
                differs |= WS_RSV_SUSPEND;
        }
    }
    if (shadow ? p_susp == 0 : r_susp) resolved |= WS_RES_SUSPEND;

    if (radio_found(cfg)) resolved |= WS_RES_RADIO;
    platform_log("radio_file", (resolved & WS_RES_RADIO) ? 1u : 0u);

    if (shadow && differs) {
        /* Before the pin: no call into Sony's backup service for an ON that
         * is refused anyway. */
        platform_log("shadow_differs", differs);
        platform_log("on_refused_shadow", differs);
        return -1;
    }
    /* resolver=decide on a body and build of the validated list: its profile
     * was proven there, so a capture site or suspend writer the resolver puts
     * elsewhere refuses ON (nothing written) rather than being hooked. */
    if (!shadow && p && listed && (differs & (WS_RSV_CAPTURE | WS_RSV_SUSPEND))) {
        platform_log("decide_differs", differs);
        platform_log("on_refused_decide", differs & (WS_RSV_CAPTURE | WS_RSV_SUSPEND));
        return -1;
    }

    /* The Wi-Fi power pin, last of the reads: one synchronous message to
     * Sony's backup service, which has no timeout (pin_read_start is logged
     * just before it). */
    {
        /* The profile's pin (camera_profiles/, wl_reg_on) only for a body and
         * build of the validated list: never a guess on another body (the
         * ILCE-7C's 7,5 comes from factory presets, the ZV-E10's is not known),
         * whose pin comes only from the camera or wl_reg_on=. */
        ws_pin_value prof;
        uint32_t pg = 0, pb = 0;
        int prof_pin = p && listed && wl_reg_pin(p, &pg, &pb);
        prof.group = pg;
        prof.bit = pb;
        prof.why = prof_pin ? WS_PIN_OK : WS_PIN_E_NONE;
        if (cfg->pin_read_off) {
            /* pin_read=off: Sony's backup service is not called (a body where
             * that call blocks can still run): the profile's pin or wl_reg_on=. */
            ws_pin_camera_init(&WS_STATE->pin_cam);
            platform_log("pin_read_off", 1);
        } else {
            uint32_t t0 = platform_now();
            WS_FOUND_PIN(f, &WS_STATE->pin_cam);
            platform_log("pin_read_ms", platform_now() - t0);
        }
        (void)ws_pin_decide(shadow && prof_pin ? WS_PIN_MODE_SHADOW : WS_PIN_MODE_CAMERA, &WS_STATE->pin_cam,
                            &WS_STATE->pin_cfg, &prof, &WS_STATE->pin);
        ws_pin_log(&WS_STATE->pin_cam, &WS_STATE->pin_cfg, &prof, &WS_STATE->pin, platform_log_cb, 0);
        if (prof_pin && WS_STATE->pin.shadow == WS_PIN_SHADOW_DIFFERS) differs |= WS_RSV_PIN;
    }
    if (WS_STATE->pin_cam.v.why == WS_PIN_OK) found |= WS_RSV_PIN;
    if (WS_STATE->pin.why == WS_PIN_OK) resolved |= WS_RES_PIN;
    if (shadow && differs) {
        platform_log("shadow_differs", differs);
        platform_log("on_refused_shadow", differs);
        return -1;
    }
    if (p) platform_log(shadow ? "shadow_same" : "decide_differs", differs);
    else platform_log("shadow_no_profile", 0);

    /* How far this body and build may go (wifisync_trust.c). */
    ws_trust_decide(&WS_STATE->trust, &WS_STATE->ident, cfg->allow_untested, resolved);
    ws_trust_log(&WS_STATE->ident, &WS_STATE->trust, cfg->allow_untested, resolved, platform_log_cb, 0);
    if (!WS_STATE->trust.on_allowed) {
        char msg[32];
        const char *pre = "on_refused_", *why = WS_STATE->trust.mode == WS_MODE_DRY_RUN ? "dry_run"
                                                    : ws_reason_name(WS_STATE->trust.reason);
        uint32_t i = 0;
        while (*pre) msg[i++] = *pre++;
        while (*why && i + 1u < sizeof(msg)) msg[i++] = *why++;
        msg[i] = 0;
        platform_log(msg, resolved);
        return -1;
    }

    /* What /status reports of the resolver (copied into srv after ws_init). */
    str_set(WS_STATE->rsv.mode, sizeof(WS_STATE->rsv.mode), cfg->resolver_decide ? "decide" : "shadow");
    str_set(WS_STATE->rsv.shadow, sizeof(WS_STATE->rsv.shadow), !p ? "no_profile" : shadow ? "same" : "compared");
    WS_STATE->rsv.differs = differs;
    WS_STATE->rsv.found = found;
    n = put_dec(WS_STATE->rsv.pin, WS_STATE->pin.group);
    WS_STATE->rsv.pin[n++] = ',';
    n += put_dec(WS_STATE->rsv.pin + n, WS_STATE->pin.bit);
    WS_STATE->rsv.pin[n] = 0;
    str_set(WS_STATE->rsv.pin_source, sizeof(WS_STATE->rsv.pin_source),
            WS_STATE->pin.source == WS_PIN_SRC_CAMERA ? "camera" : WS_STATE->pin.source == WS_PIN_SRC_CFG ? "cfg"
                                                                                                      : "profile");
    WS_STATE->pin_group = WS_STATE->pin.group;
    WS_STATE->pin_bit = WS_STATE->pin.bit;

    /* The suspend writer this ON uses, when the trust allows the hook. */
    WS_STATE->hook_unavail = WS_STATE->trust.suspend_hook ? 0u : 1u;
    WS_STATE->susp_path = WS_STATE->susp_open_got = WS_STATE->susp_close_got = 0;
    WS_STATE->susp_from_profile = 0;
    if (!WS_STATE->hook_unavail) {
        if (shadow) {
            const ws_hook_profile *hp = hook_profile_in_use();
            WS_STATE->susp_path = hp->range[WS_HOOK_PATH].addr;
            WS_STATE->susp_open_got = hp->open_got;
            WS_STATE->susp_close_got = hp->close_got;
            WS_STATE->susp_from_profile = 1;
        } else {
            uint32_t b = f->img[WS_IMG_IM].bias;
            WS_STATE->susp_path = b + f->susp.path;
            WS_STATE->susp_open_got = b + f->susp.open_slot;
            WS_STATE->susp_close_got = b + f->susp.close_slot;
        }
    }

    /* The capture path. The hook itself is written last of ON (ws_on), so
     * that an ON refused on the way never leaves it written. */
    if (!shadow) (void)capture_generic_prepare();   /* OFF takes back a jump of ours found there */
    WS_STATE->capture_plan = 0;
    if (cfg->capture_hook_off) {
        *watch_why = WS_WATCH_CFG;
    } else if (!WS_STATE->trust.capture_hook) {
        *watch_why = WS_STATE->trust.trust == WS_TRUST_UNKNOWN ? WS_WATCH_UNTESTED
                   : (shadow && WS_STATE->no_capture_site) ? WS_WATCH_NO_SITE : WS_WATCH_NOT_FOUND;
    } else {
        WS_STATE->capture_plan = shadow ? 1u : 2u;
    }
    return 0;
}

__attribute__((used)) void ws_on(int on) {
    ws_config cfg;
    uint32_t standby_cfg, listing_cut = 0, watch_why = 0;
    ws_fs_ops fs;
    ws_platform plat;
    int saved_ack;

    if (WS_STATE->magic != WS_BSS_MAGIC) {
        uint8_t saved_cfg[8];
        ws_memcpy(saved_cfg, WS_STATE->cfg, sizeof(saved_cfg));
        ws_memset(__smod_bss, 0, sizeof(struct ws_mod_state));
        ws_memcpy(WS_STATE->cfg, saved_cfg, sizeof(saved_cfg));
        WS_STATE->magic = WS_BSS_MAGIC;
    }
    (void)ml_mkdir("/tmp_bt/wifisync");

    if (!on) {
        ws_clock_ops clk;
        suspend_hook_remove();                 /* im.elf's open/close back to libc */
        WS_STATE->stop_flag = 1;
        clk.ctx = 0;
        clk.now_ms = platform_now_cb;
        clk.sleep_ms = child_sleep_ms;
        /* 4 s by the clock (a sleep count is not a time bound with HZ=100). */
        if (ws_wait_flag_clear(&WS_STATE->worker_running, 4000u, 10u, &clk) != 0)
            platform_log("worker_stop_timeout", 4000u);
        if (WS_STATE->ready && WS_STATE->hook_unavail && !WS_STATE->srv.chip_dead) {
            /* Without the hook a sleep since the worker's last look may have
             * left the chip dead under our driver: then no ifconfig, wl or
             * rmmod (ap.sh down). Our daemons get SIGKILL by pidfile, the
             * modules stay, Wi-Fi is off until the camera restarts. */
            uint32_t why = off_sleep_why();
            if (why) {
                platform_log("off_no_chip_commands", why);
                chip_mark_dead(why);
            }
        }
        if (WS_STATE->ready) {
            /* OFF cut the worker's ap.sh call: wait for its killed group, or
             * the "down" below is refused (123) and the driver stays loaded
             * with nobody left to unload it. Not on a dead chip: no "down" then. */
            if (!WS_STATE->srv.chip_dead) {
                uint32_t left = ap_groups_settle(OFF_SETTLE_MS);
                if (left) platform_log("off_busy", left);
            }
            ws_power_off(&WS_STATE->srv);      /* AP down + WL_REG_ON low */
            guard_modules_left();
            save_state(ws_saved_ack(&WS_STATE->srv), ws_saved_floor(&WS_STATE->srv));
            {
                ws_wlan_ops wo;
                wlan_ops(&wo);
                (void)ws_child_busy(&WS_STATE->srv, &wo);   /* forget the groups that are gone */
                pend_save();
            }
        }
        WS_STATE->ready = 0;
        capture_hook_remove();                 /* last, as the loader reverted its hooks after off() */
        platform_log("mod_off", 0);
        return;
    }

    platform_log("mod_on", 0);
    switch (ws_on_gate(WS_STATE->ready, WS_STATE->worker_running)) {
    case WS_ON_ALREADY:
        platform_log("on_already_active", 0);
        return;
    case WS_ON_WORKER_ALIVE:
        /* OFF gave up waiting (worker_stop_timeout) and that thread is still
         * in a socket call or an Fsys read. It uses srv, the listener and the
         * worker stack: setting them up again under it crashes im.elf. Leave
         * everything as it is; the next ON press works once it has ended. */
        platform_log("on_refused_worker", WS_STATE->worker_tid);
        return;
    default:
        break;
    }
    {
        /* The loader zeroed worker_running above: ask the file. */
        uint32_t tid = worker_alive();
        if (tid) {
            old_worker_callbacks();
            platform_log("on_refused_worker", tid);
            return;
        }
    }
    {
        /* A call of ours that outlived the last OFF (its group saved by
         * pend_save): never start while it may still be in the kernel. */
        char pb[48];
        uint32_t pn = 0, pg[WS_PEND_MAX], k, i;
        if (read_file(AP_PEND_FILE, pb, sizeof(pb), &pn) == 0) {
            k = ws_pend_parse(pb, pn, pg, WS_PEND_MAX);
            for (i = 0; i < k; i++) {
                if (group_alive_cb(0, (int)pg[i])) {
                    platform_log("on_refused_pending", pg[i]);
                    return;
                }
            }
            (void)sc3(SYS_unlink, (int)AP_PEND_FILE, 0, 0);
        }
    }
    {
        /* A chip found dead before the last OFF, its modules still loaded:
         * nothing of ours may touch that driver (rmmod included) until the
         * camera restarts, which clears /tmp_bt. */
        int fd = ml_open(AP_CHIP_DEAD_MARK, O_RDONLY);
        if (fd >= 0) {
            ml_close(fd);
            if (wlan_mods_loaded()) {
                platform_log("on_refused_chip_dead", 0);
                platform_log("restart_camera", WS_DEAD_MARKER);
                return;
            }
            (void)sc3(SYS_unlink, (int)AP_CHIP_DEAD_MARK, 0, 0);
        }
        WS_STATE->kmsg_seen = kmsg_sdio_fail_ms();     /* older failures are not this ON's */
    }
    /* No older worker: this ON may run. Its session is a number of its own,
     * never 0: a worker of an earlier ON that the checks above could not see
     * (its file unwritten or unreadable) must not take this state for its own. */
    WS_STATE->session = platform_now() | 1u;
    /* Everything ON needs, read and checked before anything is written: the
     * body, the camera profile, the resolver's findings, wifisync.cfg, the
     * Wi-Fi power pin; then the trust table says how far ON may go
     * (on_prepare, above). The suspend hook is written last, below. */
    if (on_prepare(&cfg, &watch_why) != 0) {
        /* Refused, nothing of the camera written. The Fsys entries it chose
         * are not used either: a later submenu change (ws_cfg) reads no
         * wifisync.cfg through them. */
        WS_STATE->fsys.ready = 0;
        return;
    }
    WS_STATE->relist_left = 0;
    standby_cfg = cfg.standby_mode;           /* standby= from wifisync.cfg */
    apply_submenu(&cfg);                      /* the submenu value overrides it */
    if (!WS_STATE->custom_folder) {
        uint32_t max_idx = 0;
        /* On the menu thread: bounded, and nothing of a listing cut part way
         * is used (the defaults stay, as when the card cannot be listed). */
        if (discover_dcim_dir(&cfg, &max_idx, platform_now() + WS_LIST_BUDGET_MS) != WS_WALK_DONE)
            listing_cut = 1u;                     /* logged once ws_init has set up the log */
        cfg.first_index = (max_idx > 0u && max_idx < 9999u) ? (max_idx + 1u) : 1u;
        cfg.discover_span = 32u;
        WS_STATE->disc_max_idx = max_idx;
    } else {
        WS_STATE->disc_max_idx = 0;
    }
    if (WS_STATE->custom_folder) cfg.scan_budget = 32u;   /* throttle Fsys in the first sweep */
    if (camera_profile())                     /* /status camera_id: the profile's (else wifisync.cfg's) */
        cfg.camera_id = camera_profile()->camera_id_lo | camera_profile()->camera_id_hi << 16;
    write_effective_cfg(&cfg);

    /* Optional SD override of the AP script (read-only), else the embedded one. */
    {
        char *script = (char *)WS_STATE->io;
        const char *src = ws_ap_script;
        uint32_t len = (uint32_t)(sizeof(ws_ap_script) - 1u);
        void *h = 0;
        char path[WS_PATH_MAX];
        const char *pre = "A:/mods/wifisync_ap.sh";
        uint32_t i = 0;
        while (pre[i]) { path[i] = pre[i]; i++; }
        path[i] = 0;
        if (WS_STATE->fsys.open(path, (uint32_t *)&h, 1) == 0) {
            int r = WS_STATE->fsys.read((int)(uint32_t)h, script, 16383);
            WS_STATE->fsys.close((int)(uint32_t)h);
            if (r > 16) {
                script[r] = 0;
                src = script;
                len = (uint32_t)r;
                platform_log("ap_script_sd", len);
            }
        }
        if (write_file("/tmp_bt/wifisync/ap.sh", src, len, 1) != 0) {
            platform_log("ap_script_write_failed", 0);
            return;
        }
    }

    fs.ctx = 0; fs.stat = wfs_stat; fs.open = wfs_open; fs.read = wfs_read; fs.close = wfs_close;
    plat.ctx = 0; plat.now_ms = platform_now_cb; plat.log = platform_log_cb;
    plat.set_power = platform_set_power; plat.should_stop = platform_should_stop;
    plat.yield = platform_yield;
    ws_init(&WS_STATE->srv, &cfg, &fs, &plat, WS_STATE->io, sizeof(WS_STATE->io));
    WS_STATE->srv.cat.ctx = 0;
    WS_STATE->srv.cat.list = fsys_cat_list;          /* the card catalog */
    WS_STATE->srv.cat.stat = fsys_cat_stat;
    if (watch_why) ws_watch_start(&WS_STATE->srv, watch_why);   /* logs card_watcher <why> */
    WS_STATE->srv.standby_deep = WS_STATE->standby_deep;
    {
        /* What /status reports of the camera: the chosen profile's. ON runs
         * only once its libraries (size and first 4 KiB hash) were found, so
         * "build" is checked on the body; "model" and "firmware" (the menu
         * version) are the profile's, not read from the camera. Without a
         * profile: the build and body name read at ON. */
        const ws_camera_profile *cp = camera_profile();
        if (cp) {
            copy_val(WS_STATE->srv.target, sizeof(WS_STATE->srv.target), cp->target, sizeof(cp->target));
            copy_val(WS_STATE->srv.build, sizeof(WS_STATE->srv.build), cp->build, sizeof(cp->build));
            copy_val(WS_STATE->srv.model, sizeof(WS_STATE->srv.model), cp->model, sizeof(cp->model));
            copy_val(WS_STATE->srv.firmware, sizeof(WS_STATE->srv.firmware), cp->firmware, sizeof(cp->firmware));
            copy_val(WS_STATE->srv.profile, sizeof(WS_STATE->srv.profile), cp->id, sizeof(cp->id));
        } else {
            copy_val(WS_STATE->srv.build, sizeof(WS_STATE->srv.build), WS_STATE->ident.build,
                     sizeof(WS_STATE->ident.build));
            copy_val(WS_STATE->srv.model, sizeof(WS_STATE->srv.model), WS_STATE->ident.name,
                     sizeof(WS_STATE->ident.name));
        }
        ws_trust_status_fill(&WS_STATE->srv.ident, &WS_STATE->ident, &WS_STATE->trust, cfg.allow_untested);
        ws_memcpy(&WS_STATE->srv.rsv, &WS_STATE->rsv, sizeof(WS_STATE->rsv));
    }
    WS_STATE->srv.suspend_unavail = WS_STATE->hook_unavail;
    WS_STATE->srv.listing_abandoned = listing_cut;
    if (listing_cut) platform_log("dcim_listing_abandoned", 0);
    if (WS_STATE->hook_unavail) platform_log("suspend_hook_unavailable", 0);
    platform_log("standby_cfg", standby_cfg);
    platform_log("standby_deep", WS_STATE->standby_deep);
    /* Not refused (the owner's setup may use it), but said: anyone nearby
     * who knows a published passphrase can join, fetch and acknowledge. */
    if (WS_STATE->srv.weak_passphrase) platform_log("weak_passphrase", 1);
    if (WS_STATE->fw_line[0])                 /* /proc/version's first line, as read at ON */
        copy_val(WS_STATE->srv.fw, sizeof(WS_STATE->srv.fw), WS_STATE->fw_line, sizeof(WS_STATE->fw_line));
    else
        copy_val(WS_STATE->srv.fw, sizeof(WS_STATE->srv.fw), WS_STATE->srv.model, sizeof(WS_STATE->srv.model));
    /* Before the restore: the delivered record is keyed by the folder in use. */
    if (WS_STATE->custom_folder) plan_folder();
    {
        /* The worker is not running yet: the streaming buffer can hold the
         * record. Cap REC + 2 so an overlong file reads REC + 1 bytes and
         * fails the exact-length check. */
        uint32_t saved_acked = 0, rec_len = 0;
        saved_ack = load_state(&saved_acked);
        if (read_file("/tmp_bt/wifisync/delivered.bin", (char *)WS_STATE->io,
                      WS_DELIVERED_REC + 2u, &rec_len) != 0) rec_len = 0;
        (void)ws_restore(&WS_STATE->srv, saved_ack > 0 ? (uint32_t)saved_ack : 0u, saved_acked,
                         WS_STATE->io, rec_len, WS_STATE->custom_folder != 0u,
                         WS_STATE->disc_max_idx);
    }
    WS_STATE->last_cap_seen = WS_STATE->srv.capture_count;
    WS_STATE->rediscover_pending = 0;
    WS_STATE->saved_ack = WS_STATE->srv.q.ack;
    WS_STATE->saved_acks = WS_STATE->srv.acks;

    WS_STATE->listen_fd = bind_listener(8765);
    platform_log("listen_fd", (uint32_t)WS_STATE->listen_fd);
    if (WS_STATE->listen_fd < 0) {
        platform_log("on_refused_listen", 0);
        return;
    }
    WS_STATE->stop_flag = 0;
    WS_STATE->ready = 1;
    (void)write_file("/proc/sys/net/core/wmem_max", "1048576\n", 8u, 0);
    (void)write_file("/proc/sys/net/core/rmem_max", "1048576\n", 8u, 0);
    (void)write_file("/proc/sys/net/ipv4/tcp_wmem", "4096 131072 1048576\n", 20u, 0);
    (void)write_file("/proc/sys/net/ipv4/tcp_rmem", "4096 131072 1048576\n", 20u, 0);
    ws_power_on(&WS_STATE->srv);              /* cold start: GPIO + ap.sh up */
    if (WS_STATE->srv.power != WS_POWER_ACTIVE) {
        platform_log("on_refused_ap", WS_STATE->srv.ap_rc);
        /* Undo our own partial bring-up, but never when ap.sh refused because
         * Sony's Wi-Fi holds the chip: `down` would stop its daemons. */
        if (ws_on_refused_needs_down(WS_STATE->srv.ap_rc)) (void)run_ap("down");
        (void)gpio_power_off_safe();
        on_abort();
        return;
    }
    alive_stamp();                            /* the AP just came up: no sleep since */
    if (!WS_STATE->worker_stack) {
        WS_STATE->worker_stack = worker_stack_get();
        if (!WS_STATE->worker_stack) {
            platform_log("stack_mmap_failed", 0);
            on_abort();
            return;
        }
    }
    /* Set here, not only by the thread itself: an OFF and ON pressed before
     * it has run its first instruction must already see a live worker. */
    WS_STATE->worker_running = 1;
    if (ml_clone(ws_worker, WS_STATE->worker_stack + WS_STACK_SIZE - 8u) < 0) {
        platform_log("clone_failed", 0);
        WS_STATE->worker_running = 0;
        on_abort();
        return;
    }
    /* The capture hook, last but the suspend hook: everything else of ON
     * went through. Refused: undo this ON the way OFF does, which also puts
     * back the original bytes of a write that did not read back. */
    if (WS_STATE->capture_plan &&
        (WS_STATE->capture_plan == 1u ? capture_hook_install() : capture_generic_install()) != 0) {
        platform_log("on_refused_capture_hook", 0);
        ws_on(0);
        return;
    }
    if (!WS_STATE->hook_unavail && !suspend_hook_install()) {
        /* Lost at the last step (a word not ours at the read-back): undo
         * this ON the way OFF does (worker, AP, WL_REG_ON). */
        platform_log("on_refused_hook", 3);
        ws_on(0);
        return;
    }
    platform_log("mod_active", 0);
}

__attribute__((used)) void ws_cfg(int reason) {
    ws_config cfg;
    if (!WS_STATE->fsys.ready) return;
    (void)load_config(&cfg);                  /* folder= takes effect at the next ON */
    apply_submenu(&cfg);
    write_effective_cfg(&cfg);
    platform_log("cfg_changed", (uint32_t)reason);
    /* AP channel/width changes take effect on the next ON. */
}

