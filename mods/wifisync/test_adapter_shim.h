/* WiFiSync adapter host shim: what the emulator (test_adapter_shim_sys.c)
 * and the tests (test_adapter_shim.c) share. No libc socket or fcntl
 * headers here: wifisync_mod.c defines its own names for those. */
#ifndef WIFISYNC_TEST_ADAPTER_SHIM_H
#define WIFISYNC_TEST_ADAPTER_SHIM_H

#include <setjmp.h>
#include <stdint.h>

#define SHIM_FILES     48u
#define SHIM_FDS       32u
#define SHIM_CHILDREN  8u
#define SHIM_CALLS     8192u

enum { SHIM_FD_FILE = 1, SHIM_FD_SOCK = 2, SHIM_FD_DEV = 3 };
enum { SHIM_POLL_READY = 0, SHIM_POLL_TIMEOUT = 1, SHIM_POLL_ERR = 2 };

typedef struct shim_file {
    int      used;
    char     path[64];
    char     data[32768];
    uint32_t len;
} shim_file;

typedef struct shim_fd {
    int        used, kind, fd;
    shim_file *file;
    uint32_t   pos;
} shim_fd;

typedef struct shim_child {
    int      pid, alive, reaped, killed, polls;
    int      polls_to_exit;      /* wait4 sees it exit at this poll (0: never on its own) */
    int      rc, signal;
    int      reaped_elsewhere;   /* im.elf's SIGCHLD handler reaped it: wait4 says ECHILD */
    int      survives_kill;      /* in D state: SIGKILL does not end it */
    char     action[16];
} shim_child;

typedef struct shim_call { int nr, a, b, c; } shim_call;

typedef struct shim_state {
    uint32_t   now_ms, slept_ms, sleeps, sleeps_100ms;
    uint32_t   boot_extra_ms;    /* CLOCK_BOOTTIME runs this far ahead: the camera slept */
    uint32_t   real_extra_ms;    /* CLOCK_REALTIME this far ahead (mod 2^32: back with a wrap) */
    uint32_t   busy_from, max_busy_ms;   /* clock at the last sleep's end; longest stretch between sleeps */
    uint32_t   polled_ms;        /* time spent in poll timeouts (a wait, like a sleep) */
    int        tid;
    shim_file  files[SHIM_FILES];
    shim_fd    fds[SHIM_FDS];
    int        next_fd, next_pid;
    shim_child children[SHIM_CHILDREN];
    uint32_t   nchildren;
    shim_child next_child;       /* template for the next fork */
    char       last_action[16];  /* set by the test before a run_ap() */
    int        fork_child_once, fork_fail, in_child;
    int        group_alive[SHIM_CHILDREN];   /* pgids kill(-pgid, 0) finds alive */
    jmp_buf    exit_jmp;
    int        exit_code;
    char       exec_path[64], exec_cmd[256];
    char       kmsg[1024];
    uint32_t   gpio_mode, gpio_group, gpio_bit;   /* the last WL_REG_ON request */
    int        uipc_fd;                           /* -1 none; readlink("/proc/self/fd/<fd>") == "/dev/uipc" */
    int        uipc_ioctl_rc;                     /* return value of ioctl(0x80000006) */
    uint32_t   uipc_reply_rc;                     /* written to direct.payload[1] when ioctl returns 0 */
    uint32_t   uipc_reloads;                      /* count of ioctl(0x80000006) calls */
    int        uipc_last_fd;
    uint32_t   uipc_last_qid;
    uint32_t   uipc_last_total_len;
    uint32_t   uipc_last_sender;
    uint32_t   uipc_last_payload[4];
    int        poll_script[64];
    uint32_t   poll_script_n, poll_i, polls;
    int        poll_default;
    int        accept_rc;
    uint32_t   accepts;
    int        send_script[16];
    uint32_t   send_script_n, send_i, sends;
    int        send_flags;
    uint32_t   sent_bytes;
    char       recv_data[512];
    uint32_t   recv_len, recv_pos, recvs;
    int        recv_flags;
    int        mprotect_rc;      /* what mprotect returns (0, or -errno) */
    int        getaff_fail;      /* 1: sched_getaffinity fails */
    uint32_t   setaff_fail_mask; /* sched_setaffinity fails for a single CPU of this mask */
    uint32_t   last_aff;         /* the last mask sched_setaffinity was given */
    uint32_t   sleep_cut_ms;     /* the next nanosleep sleeps only this long (once), 0 off */
    uint32_t   seek_end_extra;   /* added to what lseek(SEEK_END) returns (a log file nearly full) */
    int        mmap_prot;
    void      *mmap_area;
    uint32_t   clones, dmbs;
    int        clone_rc;
    void     (*on_sleep)(void);
    void     (*on_poll)(void);
    void     (*on_dmb)(void);
    void     (*on_call)(int nr, int a);   /* after each call is recorded, before it runs */
    shim_call  calls[SHIM_CALLS];
    uint32_t   ncalls;
} shim_state;

extern shim_state g_sh;
extern void *g_sh_mmap_keep;
extern int g_sh_result;

void       shim_reset(void);
shim_file *shim_file_get(const char *path);
shim_file *shim_file_put(const char *path, const char *data);
void       shim_file_del(const char *path);
int        shim_called(int nr);
int        shim_called_with(int nr, int a);
int        shim_log_has(const char *msg);
int        shim_run_all(void);    /* the tests; returns the number of failures */

/* A crash inside a check (a missing refusal can let ON run into the shim's
 * stand-in libraries, whose entry points are data: SIGSEGV or SIGBUS) still
 * ends with a FAIL line. stdout is line buffered, so every earlier line is
 * out, and test_adapter_shim_sys.c's handler prints FAIL with shim_step (the
 * risky step running, set by the test) or the last check's name, then the
 * counts, and exits 1. chk() keeps these up to date. */
extern const char *volatile shim_step;
extern const char *volatile shim_last_check;
extern volatile int shim_checks, shim_fails;

#endif
