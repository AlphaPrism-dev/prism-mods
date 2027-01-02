/* WiFiSync adapter host shim: the system side.
 *
 * wifisync_mod.c runs inside Sony's im.elf with raw ARM syscalls. Built with
 * -DWS_ADAPTER_SHIM, its sc3/sc4/sc6, clone and barriers call into this file
 * instead: a small emulator of the Linux calls the adapter makes (files under
 * /proc, /sys and /tmp_bt held in memory, fork/wait4 of ap.sh, sockets, the
 * clock, the kernel log), driven by each test. Nothing here touches the real
 * system.
 *
 * The adapter passes pointers as 32-bit ints (it is 32-bit ARM code). The
 * shim is linked non-PIE and runs its tests on a stack mapped below 2 GiB,
 * so every pointer it hands over fits. Linux only.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "test_adapter_shim.h"

shim_state g_sh;

static void *P(int v) { return (void *)(uintptr_t)(uint32_t)v; }
void *g_sh_mmap_keep;
int g_sh_result;

void shim_reset(void) {
    memset(&g_sh, 0, sizeof(g_sh));
    g_sh.mmap_area = g_sh_mmap_keep;
    g_sh.now_ms = 100000u;
    g_sh.tid = 1000;
    g_sh.next_fd = 100;
    g_sh.next_pid = 4000;
    g_sh.uipc_fd = -1;
}

shim_file *shim_file_get(const char *path) {
    uint32_t i;
    for (i = 0; i < SHIM_FILES; i++)
        if (g_sh.files[i].used && !strcmp(g_sh.files[i].path, path)) return &g_sh.files[i];
    return 0;
}

shim_file *shim_file_put(const char *path, const char *data) {
    shim_file *f = shim_file_get(path);
    uint32_t i;
    if (!f) {
        for (i = 0; i < SHIM_FILES && g_sh.files[i].used; i++) {}
        if (i == SHIM_FILES) { fprintf(stderr, "shim: too many files\n"); abort(); }
        f = &g_sh.files[i];
        memset(f, 0, sizeof(*f));
        f->used = 1;
        snprintf(f->path, sizeof(f->path), "%s", path);
    }
    f->len = 0;
    if (data) {
        f->len = (uint32_t)strlen(data);
        memcpy(f->data, data, f->len);
    }
    return f;
}

void shim_file_del(const char *path) {
    shim_file *f = shim_file_get(path);
    if (f) f->used = 0;
}

int shim_called(int nr) {
    uint32_t i;
    int n = 0;
    for (i = 0; i < g_sh.ncalls && i < SHIM_CALLS; i++) if (g_sh.calls[i].nr == nr) n++;
    return n;
}

/* A line "<msg> <value>" in the adapter's log file. */
int shim_log_has(const char *msg) {
    shim_file *f = shim_file_get("/tmp_bt/mods/wifisync.log");
    char needle[96];
    size_t n;
    if (!f) return 0;
    f->data[f->len < sizeof(f->data) ? f->len : sizeof(f->data) - 1u] = 0;
    n = (size_t)snprintf(needle, sizeof(needle), "%s ", msg);
    if (!strncmp(f->data, needle, n)) return 1;
    snprintf(needle, sizeof(needle), "\n%s ", msg);
    return strstr(f->data, needle) != 0;
}

int shim_called_with(int nr, int a) {
    uint32_t i;
    for (i = 0; i < g_sh.ncalls && i < SHIM_CALLS; i++)
        if (g_sh.calls[i].nr == nr && g_sh.calls[i].a == a) return 1;
    return 0;
}

static void record(int nr, int a, int b, int c) {
    if (g_sh.ncalls < SHIM_CALLS) {
        g_sh.calls[g_sh.ncalls].nr = nr;
        g_sh.calls[g_sh.ncalls].a = a;
        g_sh.calls[g_sh.ncalls].b = b;
        g_sh.calls[g_sh.ncalls].c = c;
    }
    g_sh.ncalls++;
}

static int fd_new(int kind, shim_file *f) {
    uint32_t i;
    for (i = 0; i < SHIM_FDS; i++) {
        if (!g_sh.fds[i].used) {
            g_sh.fds[i].used = 1;
            g_sh.fds[i].kind = kind;
            g_sh.fds[i].file = f;
            g_sh.fds[i].pos = 0;
            g_sh.fds[i].fd = g_sh.next_fd++;
            return g_sh.fds[i].fd;
        }
    }
    return -24;   /* EMFILE */
}

static shim_fd *fd_get(int fd) {
    uint32_t i;
    for (i = 0; i < SHIM_FDS; i++) if (g_sh.fds[i].used && g_sh.fds[i].fd == fd) return &g_sh.fds[i];
    return 0;
}

static int sys_open(const char *path, int flags) {
    shim_file *f = shim_file_get(path);
    if (!strcmp(path, "/dev/gpio")) return fd_new(SHIM_FD_DEV, 0);
    if (flags & 0x40 /* O_CREAT */) {
        if (!f) f = shim_file_put(path, 0);
        if (flags & 0x200 /* O_TRUNC */) f->len = 0;
    } else if (!f) {
        return -2;   /* ENOENT */
    }
    return fd_new(SHIM_FD_FILE, f);
}

static uint32_t child_status(shim_child *ch) {
    return ch->signal ? (uint32_t)ch->signal : ((uint32_t)ch->rc << 8);
}

/* The child's wrapper: "echo $r > /tmp_bt/wifisync/ap.<action>.rc". */
static void child_write_rc(shim_child *ch) {
    char path[64], rc[8];
    snprintf(path, sizeof(path), "/tmp_bt/wifisync/ap.%s.rc", ch->action);
    snprintf(rc, sizeof(rc), "%u\n", ch->rc);
    shim_file_put(path, rc);
}

int ws_shim_svc(int n, int a, int b, int c, int d, int e, int f) {
    (void)e; (void)f;
    record(n, a, b, c);
    if (g_sh.on_call) g_sh.on_call(n, a);
    switch (n) {
    case 1:     /* exit */
        g_sh.exit_code = a;
        longjmp(g_sh.exit_jmp, 1);
    case 2: {   /* fork */
        shim_child *ch;
        if (g_sh.fork_child_once) { g_sh.fork_child_once = 0; g_sh.in_child = 1; return 0; }
        if (g_sh.fork_fail) return -12;
        if (g_sh.nchildren >= SHIM_CHILDREN) return -11;
        ch = &g_sh.children[g_sh.nchildren++];
        *ch = g_sh.next_child;
        ch->pid = g_sh.next_pid++;
        snprintf(ch->action, sizeof(ch->action), "%s", g_sh.last_action);
        ch->alive = 1;
        return ch->pid;
    }
    case 3: {   /* read */
        shim_fd *x = fd_get(a);
        uint32_t k;
        if (!x) return -9;
        if (x->kind != SHIM_FD_FILE) return -22;
        if (x->pos >= x->file->len) return 0;
        k = x->file->len - x->pos;
        if (k > (uint32_t)c) k = (uint32_t)c;
        memcpy(P(b), x->file->data + x->pos, k);
        x->pos += k;
        return (int)k;
    }
    case 4: {   /* write */
        shim_fd *x = fd_get(a);
        uint32_t k = (uint32_t)c;
        if (!x) return -9;
        if (x->kind != SHIM_FD_FILE) return c;
        if (x->file->len + k > sizeof(x->file->data) - 1u) k = (uint32_t)(sizeof(x->file->data) - 1u - x->file->len);
        memcpy(x->file->data + x->file->len, P(b), k);
        x->file->len += k;
        return (int)k;
    }
    case 5:     /* open */
        return sys_open((const char *)P(a), b);
    case 6: {   /* close */
        shim_fd *x = fd_get(a);
        if (!x) return -9;
        x->used = 0;
        return 0;
    }
    case 10:    /* unlink */
        shim_file_del((const char *)P(a));
        return 0;
    case 11: {  /* execve: record the path and argv[2], the wrapper (host-sized pointers) */
        const char *const *argv = (const char *const *)P(b);
        snprintf(g_sh.exec_path, sizeof(g_sh.exec_path), "%s", (const char *)P(a));
        snprintf(g_sh.exec_cmd, sizeof(g_sh.exec_cmd), "%s", argv[2]);
        return -2;
    }
    case 15: case 39: return 0;   /* chmod, mkdir */
    case 19: {  /* lseek */
        shim_fd *x = fd_get(a);
        if (!x || x->kind != SHIM_FD_FILE) return -9;
        x->pos = (c == 2) ? x->file->len : (uint32_t)b;
        return (int)(x->pos + (c == 2 ? g_sh.seek_end_extra : 0u));
    }
    case 37: {  /* kill */
        int pid = a, i;
        if (b == 0) {
            for (i = 0; i < SHIM_CHILDREN; i++)
                if (g_sh.group_alive[i] && (g_sh.group_alive[i] == pid || g_sh.group_alive[i] == -pid)) return 0;
            for (i = 0; i < (int)g_sh.nchildren; i++)
                if (g_sh.children[i].alive && (g_sh.children[i].pid == pid || g_sh.children[i].pid == -pid)) return 0;
            return -3;   /* ESRCH */
        }
        for (i = 0; i < (int)g_sh.nchildren; i++)
            if (g_sh.children[i].pid == pid || g_sh.children[i].pid == -pid) {
                if (!g_sh.children[i].survives_kill) g_sh.children[i].alive = 0;
                g_sh.children[i].killed = 1;
            }
        return 0;
    }
    case 38: {  /* rename */
        shim_file *src = shim_file_get((const char *)P(a));
        shim_file *dst;
        if (!src) return -2;
        dst = shim_file_put((const char *)P(b), 0);
        memcpy(dst->data, src->data, src->len);
        dst->len = src->len;
        shim_file_del((const char *)P(a));
        return 0;
    }
    case 54:    /* ioctl */
        if ((uint32_t)b == 0x80000006u) {   /* osal_uipc __k_4u_snd_sync_direct */
            const uint32_t *req = (const uint32_t *)P(c);
            uint32_t *direct = (uint32_t *)P((int)req[1]);
            g_sh.uipc_reloads++;
            g_sh.uipc_last_fd = a;
            g_sh.uipc_last_qid = req[0];
            g_sh.uipc_last_total_len = direct[0];
            g_sh.uipc_last_sender = direct[3];
            memcpy(g_sh.uipc_last_payload, direct + 4, 16);
            if (g_sh.uipc_ioctl_rc == 0) direct[5] = g_sh.uipc_reply_rc;
            return g_sh.uipc_ioctl_rc;
        }
        /* WL_REG_ON GPIO: group at +4, bit at +8, mode at +12 */
        g_sh.gpio_group = *((const uint8_t *)P(c) + 4);
        g_sh.gpio_bit = *((const uint8_t *)P(c) + 8);
        g_sh.gpio_mode = *(const uint32_t *)((const uint8_t *)P(c) + 12);
        return 0;
    case 85: {  /* readlink */
        const char *path = (const char *)P(a);
        char want[32];
        if (g_sh.uipc_fd >= 0) {
            snprintf(want, sizeof(want), "/proc/self/fd/%d", g_sh.uipc_fd);
            if (!strcmp(path, want)) {
                size_t n = 9;
                if ((size_t)c < n) n = (size_t)c;
                memcpy(P(b), "/dev/uipc", n);
                return (int)n;
            }
        }
        return -2;   /* ENOENT */
    }
    case 57: case 97: case 156: case 172: return 0;   /* setpgid, setpriority, sched_setscheduler, prctl */
    case 155: *(int *)P(b) = 0; return 0;            /* sched_getparam */
    case 157: return 0;                               /* sched_getscheduler */
    case 103: { /* syslog READ_ALL */
        uint32_t k = (uint32_t)strlen(g_sh.kmsg);
        if (k > (uint32_t)c) k = (uint32_t)c;
        memcpy(P(b), g_sh.kmsg, k);
        return (int)k;
    }
    case 114: { /* wait4(pid, &status, WNOHANG) */
        int i;
        for (i = 0; i < (int)g_sh.nchildren; i++) {
            shim_child *ch = &g_sh.children[i];
            if (ch->pid != a) continue;
            if (ch->reaped) return -10;               /* ECHILD */
            if (!ch->alive) {
                ch->reaped = 1;
                if (ch->reaped_elsewhere) { child_write_rc(ch); return -10; }
                *(int *)P(b) = (int)child_status(ch);
                return a;
            }
            if (ch->polls_to_exit && ++ch->polls >= ch->polls_to_exit) {
                ch->alive = 0;
                ch->reaped = 1;
                if (ch->reaped_elsewhere) { child_write_rc(ch); return -10; }
                *(int *)P(b) = (int)child_status(ch);
                return a;
            }
            return 0;
        }
        return -10;
    }
    case 162: { /* nanosleep */
        const int32_t *ts = (const int32_t *)P(a);
        uint32_t ms = (uint32_t)ts[0] * 1000u + (uint32_t)ts[1] / 1000000u;
        if (g_sh.sleep_cut_ms && ms > g_sh.sleep_cut_ms) {   /* interrupted: woke early */
            ms = g_sh.sleep_cut_ms;
            g_sh.sleep_cut_ms = 0;
        }
        if (g_sh.now_ms - g_sh.busy_from > g_sh.max_busy_ms) g_sh.max_busy_ms = g_sh.now_ms - g_sh.busy_from;
        g_sh.now_ms += ms ? ms : 1u;
        g_sh.busy_from = g_sh.now_ms;
        g_sh.slept_ms += ms;
        g_sh.sleeps++;
        if (ms == 100u) g_sh.sleeps_100ms++;
        if (g_sh.on_sleep) g_sh.on_sleep();
        return 0;
    }
    case 168: { /* poll */
        struct { int fd; short events; short revents; } *p = P(a);
        int r = g_sh.poll_script_n > g_sh.poll_i ? g_sh.poll_script[g_sh.poll_i++] : g_sh.poll_default;
        g_sh.polls++;
        if (g_sh.on_poll) g_sh.on_poll();
        if (r == SHIM_POLL_TIMEOUT) {
            if (g_sh.now_ms - g_sh.busy_from > g_sh.max_busy_ms) g_sh.max_busy_ms = g_sh.now_ms - g_sh.busy_from;
            g_sh.now_ms += (uint32_t)c;
            g_sh.polled_ms += (uint32_t)c;
            g_sh.busy_from = g_sh.now_ms;
            p->revents = 0;
            return 0;
        }
        if (r == SHIM_POLL_ERR) { p->revents = 0x0008; return 1; }
        p->revents = p->events;
        return 1;
    }
    case 125:   /* mprotect: the capture hook makes libmpr's page RWX */
        return g_sh.mprotect_rc;
    case 241: { /* sched_setaffinity (the flush on each CPU) */
        uint32_t m = *(const uint32_t *)P(c);
        g_sh.last_aff = m;
        if ((m & (m - 1u)) == 0 && (m & g_sh.setaff_fail_mask)) return -22;   /* EINVAL */
        return 0;
    }
    case 242:   /* sched_getaffinity */
        if (g_sh.getaff_fail) return -22;
        *(uint32_t *)P(c) = 0xFu;
        return 4;
    case 0x0F0002:  /* ARM cacheflush */
        return 0;
    case 192: { /* mmap2 */
        g_sh.mmap_prot = c;
        return (int)(uint32_t)(uintptr_t)g_sh.mmap_area;
    }
    case 224:   /* gettid */
        return g_sh.tid;
    case 263: { /* clock_gettime */
        int32_t *ts = (int32_t *)P(b);
        uint32_t t = g_sh.now_ms + (a == 7 /*CLOCK_BOOTTIME*/ ? g_sh.boot_extra_ms :
                                    a == 0 /*CLOCK_REALTIME*/ ? g_sh.real_extra_ms : 0u);
        ts[0] = (int32_t)(t / 1000u);
        ts[1] = (int32_t)((t % 1000u) * 1000000u);
        return 0;
    }
    case 281: return fd_new(SHIM_FD_SOCK, 0);          /* socket */
    case 282: case 284: case 294: return 0;           /* bind, listen, setsockopt */
    case 295: *(int *)P(d) = 262144; return 0;        /* getsockopt SO_SNDBUF */
    case 285:   /* accept */
        g_sh.accepts++;
        return g_sh.accept_rc;
    case 290: { /* sendto */
        int r = g_sh.send_script_n > g_sh.send_i ? g_sh.send_script[g_sh.send_i++] : c;
        g_sh.sends++;
        g_sh.send_flags = d;
        if (r > 0) g_sh.sent_bytes += (uint32_t)r;
        return r;
    }
    case 292: { /* recvfrom */
        uint32_t k = g_sh.recv_len - g_sh.recv_pos;
        g_sh.recvs++;
        g_sh.recv_flags = d;
        if (k > (uint32_t)c) k = (uint32_t)c;
        memcpy(P(b), g_sh.recv_data + g_sh.recv_pos, k);
        g_sh.recv_pos += k;
        return (int)k;
    }
    default:
        return -38;   /* ENOSYS */
    }
}

int ws_shim_clone(void (*fn)(void), uint32_t stack_top) {
    (void)fn; (void)stack_top;
    g_sh.clones++;
    return g_sh.clone_rc ? g_sh.clone_rc : 4999;
}

void ws_shim_dmb(void) {
    g_sh.dmbs++;
    if (g_sh.on_dmb) g_sh.on_dmb();
}

/* ------------------------------------------------------------ crash guard */

const char *volatile shim_step;
const char *volatile shim_last_check;
volatile int shim_checks, shim_fails;

/* Only write(2) and plain string work: async-signal-safe. */
static void crash_put(const char *s) {
    (void)!write(1, s, strlen(s));
}
static void crash_put_int(int v) {
    char d[12];
    int i = (int)sizeof(d) - 1;
    unsigned u = (unsigned)v;
    d[i] = 0;
    do { d[--i] = (char)('0' + u % 10u); u /= 10u; } while (u && i > 0);
    crash_put(d + i);
}
static void on_crash(int sig) {
    const char *step = shim_step;
    crash_put("FAIL ");
    if (step) {
        crash_put(step);
    } else {
        crash_put("shim_crashed_after_");
        crash_put(shim_last_check ? shim_last_check : "start");
    }
    crash_put("  (the shim crashed: signal ");
    crash_put_int(sig);
    crash_put(")\nchecks=");
    crash_put_int(shim_checks + 1);
    crash_put(" failures=");
    crash_put_int(shim_fails + 1);
    crash_put("\n");
    _exit(1);
}
static void crash_guard(void) {
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE };
    struct sigaction sa;
    unsigned i;
    setvbuf(stdout, 0, _IOLBF, 0);
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_crash;
    sigemptyset(&sa.sa_mask);
    for (i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) (void)sigaction(sigs[i], &sa, 0);
}

/* ------------------------------------------------------------ runner */

static void *run_tests(void *arg) {
    (void)arg;
    g_sh_result = shim_run_all();
    return 0;
}

int main(void) {
    pthread_attr_t at;
    pthread_t th;
    void *stack;
    size_t size = 4u << 20;
    /* Below 2 GiB: the adapter's (int) casts keep every stack address. */
    stack = mmap((void *)0x30000000, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS
#ifdef MAP_32BIT
                 | MAP_32BIT
#endif
                 , -1, 0);
    if (stack == MAP_FAILED || (uintptr_t)stack + size > 0x80000000u) {
        printf("SKIP shim_low_stack (no mapping below 2 GiB)\nchecks=0 failures=0 skipped=1\n");
        return 0;
    }
    g_sh.mmap_area = mmap((void *)0x34000000, 1u << 16, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS
#ifdef MAP_32BIT
                          | MAP_32BIT
#endif
                          , -1, 0);
    {
        void *keep = g_sh.mmap_area;
        if (keep == MAP_FAILED || (uintptr_t)keep >= 0x80000000u) {
            printf("SKIP shim_low_mmap\nchecks=0 failures=0 skipped=1\n");
            return 0;
        }
        g_sh_mmap_keep = keep;
    }
    if ((uintptr_t)&g_sh >= 0x80000000u || (uintptr_t)main >= 0x80000000u) {
        printf("SKIP shim_not_low (build with -no-pie)\nchecks=0 failures=0 skipped=1\n");
        return 0;
    }
    crash_guard();
    pthread_attr_init(&at);
    pthread_attr_setstack(&at, stack, size);
    if (pthread_create(&th, &at, run_tests, 0) != 0) {
        printf("FAIL shim_thread\nchecks=1 failures=1\n");
        return 1;
    }
    pthread_join(th, 0);
    return g_sh_result ? 1 : 0;
}
