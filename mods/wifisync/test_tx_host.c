/* WiFiSync sender thread on the host: the mod's tx block (sock_ready() to
 * sock_send_async(), wifisync_mod.c, copied verbatim into tx_extract.inc by
 * tests/test_wifisync_sender.py) with real threads, futexes and clone() on
 * the mod's stack address rule. Linux x86-64 or aarch64, linked non-PIE: the
 * mod passes pointers as 32-bit ints. The sender only ever runs the mod's own
 * code and the raw syscalls below (no libc, no TLS), as on the camera.
 * Native code, not the ARM binary: timings and stack use are the host's. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sched.h>
#include <pthread.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <stdarg.h>

/* ---- what the tx block needs from the rest of the mod ---- */
#define SYS_poll 168
#define SYS_recvfrom 292
#define SYS_sendto 290
#define SYS_futex 240
#define FUTEX_WAIT_PRIV 128
#define FUTEX_WAKE_PRIV 129
#define POLLIN 1
#define POLLOUT 4
#undef MSG_NOSIGNAL
#undef MSG_DONTWAIT
#define MSG_NOSIGNAL 0x4000
#define MSG_DONTWAIT 0x40
struct pollfd_ { int fd; short events; short revents; };
struct timespec_ { int32_t tv_sec; int32_t tv_nsec; };
static int sc3(int n, int a, int b, int c);
static int sc6(int n, int a, int b, int c, int d, int e, int f);
static int ml_clone(void (*fn)(void), uint32_t stack_top);
static uint32_t platform_now(void);
static void platform_log(const char *msg, uint32_t value);
static void delay_ms(uint32_t ms);
static int ml_close(int fd);
static void ws_memcpy(void *d, const void *s, uint32_t n) { memcpy(d, s, n); }
#define WS_DMB() __sync_synchronize()
#define WS_TX_STACK_LO   4096u
#define WS_TX_STACK_TOP  (WS_TX_STACK_LO + 8192u)
/* The fields of the mod state the tx block uses. */
struct ws_mod_state {
    struct { uint32_t suspending; } srv;
    uint32_t worker_stack;
    uint32_t stop_flag;
    struct {
        uint8_t  buf[262144];
        volatile uint32_t busy;
        volatile uint32_t stop;
        volatile uint32_t running;
        uint32_t tid;
        volatile uint32_t moved;
        int32_t  fd;
        int32_t  err;
        uint32_t len;
        uint32_t stuck;
        uint32_t left;
    } tx;
    volatile uint32_t session;
};
static struct ws_mod_state g_state;
#define WS_STATE (&g_state)
static int platform_should_stop(void *ctx) {
    (void)ctx;
    return (WS_STATE->stop_flag || WS_STATE->srv.suspending || !WS_STATE->session) ? 1 : 0;
}
#include "tx_extract.inc"

/* ---- raw syscalls of the host ---- */
#if defined(__aarch64__)
static long raw(long n, long a, long b, long c, long d, long e, long f) {
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8) : "memory", "cc");
    return x0;
}
#define H_ppoll 73
#define H_futex 98
#define H_nanosleep 101
#define H_clock_gettime 113
#define H_sendto 206
#define H_recvfrom 207
#define H_shutdown 210
#elif defined(__x86_64__)
static long raw(long n, long a, long b, long c, long d, long e, long f) {
    register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
#define H_ppoll 271
#define H_futex 202
#define H_nanosleep 35
#define H_clock_gettime 228
#define H_sendto 44
#define H_recvfrom 45
#define H_shutdown 48
#else
#error x86-64 or aarch64 only
#endif

static void *P(int v) { return (void *)(uintptr_t)(uint32_t)v; }
struct ts32 { int32_t s, ns; };
struct ts64 { long s, ns; };
volatile uint32_t g_shutdowns;
static int g_closes, g_closed_fd = -1;   /* ml_close() calls of the mod (worker side only) */
static int ml_close(int fd) { g_closes++; g_closed_fd = fd; return close(fd); }
volatile int g_block_sendto;      /* 1: sendto on g_block_fd never returns (a sender stuck in the kernel) */
volatile int g_block_fd = -1;

static int sc3(int n, int a, int b, int c) {
    if (n == 168) {                         /* poll(fds, n, ms) */
        struct ts64 t = { c / 1000, (long)(c % 1000) * 1000000L };
        return (int)raw(H_ppoll, (long)P(a), b, (long)&t, 0, 0, 0);
    }
    if (n == 293) { g_shutdowns++; return (int)raw(H_shutdown, a, b, 0, 0, 0, 0); }
    return -38;
}
static int sc6(int n, int a, int b, int c, int d, int e, int f) {
    (void)e; (void)f;
    if (n == 240) {                         /* futex(uaddr, op, val, timeout32) */
        struct ts64 t, *tp = 0;
        if (d) { struct ts32 *s = P(d); t.s = s->s; t.ns = s->ns; tp = &t; }
        return (int)raw(H_futex, (long)P(a), b, (long)(uint32_t)c, (long)tp, 0, 0);
    }
    if (n == 290) {
        while (g_block_sendto && a == g_block_fd) { struct ts64 t = { 0, 50000000L }; raw(H_nanosleep, (long)&t, 0, 0, 0, 0, 0); }
        return (int)raw(H_sendto, a, (long)P(b), (long)(uint32_t)c, d, 0, 0);
    }
    if (n == 292) return (int)raw(H_recvfrom, a, (long)P(b), (long)(uint32_t)c, d, 0, 0);
    return -38;
}
static uint32_t platform_now(void) {
    struct ts64 t;
    raw(H_clock_gettime, 1, (long)&t, 0, 0, 0, 0);
    return (uint32_t)((uint64_t)t.s * 1000u + (uint64_t)t.ns / 1000000u);
}
static void delay_ms(uint32_t ms) { struct ts64 t = { ms / 1000u, (long)(ms % 1000u) * 1000000L }; raw(H_nanosleep, (long)&t, 0, 0, 0, 0, 0); }
static char g_log[4096];
static void platform_log(const char *msg, uint32_t value) {     /* worker side only */
    size_t l = strlen(g_log);
    snprintf(g_log + l, sizeof(g_log) - l, "%s %u;", msg, value);
}
static int tramp(void *fn) { ((void (*)(void))fn)(); return 0; }
static int ml_clone(void (*fn)(void), uint32_t stack_top) {
    return clone(tramp, (void *)(uintptr_t)stack_top,
                 CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM, (void *)fn);
}

/* ---- the mod's functions under test ---- */
static void h_tx_start(void) { tx_start(); }
static void h_tx_stop(void) { tx_stop(); }
static int  h_tx_flush_fd(int fd) { return tx_flush_fd(fd); }
static int  h_send_async(int fd, const void *b, uint32_t n) { return sock_send_async((void *)(uintptr_t)(uint32_t)fd, b, n); }
static int  h_stuck(void) { return WS_TX_STUCK; }

#define STACK_BASE 0x20000000u
#define STACK_SIZE (64u * 1024u)
static int g_fail, g_checks;
static void chk(const char *name, int ok, const char *fmt, ...) {
    char d[256]; va_list ap; va_start(ap, fmt); vsnprintf(d, sizeof(d), fmt, ap); va_end(ap);
    g_checks++; if (!ok) g_fail++;
    printf("%s %s  [%s]\n", ok ? "PASS" : "FAIL", name, d); fflush(stdout);
}
static int task_alive(uint32_t tid) {
    char p[64]; struct stat st; snprintf(p, sizeof(p), "/proc/self/task/%u", tid);
    return tid && stat(p, &st) == 0;
}
static int wait_gone(uint32_t tid, uint32_t cap_ms) {
    uint32_t t0 = platform_now();
    while (task_alive(tid)) { if (platform_now() - t0 >= cap_ms) return -1; delay_ms(5); }
    return (int)(platform_now() - t0);
}
static int sv[2];
static volatile int g_drain;
static volatile uint64_t g_got, g_bad;
static void *reader(void *arg) {
    static uint8_t rb[65536]; (void)arg;
    for (;;) {
        if (!g_drain) { usleep(2000); continue; }
        ssize_t n = recv(sv[1], rb, sizeof(rb), MSG_DONTWAIT);
        if (n > 0) { for (ssize_t i = 0; i < n; i++) if (rb[i] != (uint8_t)((g_got + (uint64_t)i) * 7u + 3u)) g_bad++; g_got += (uint64_t)n; }
        else usleep(1000);
    }
    return 0;
}
static void pair(void) {
    int sz = 8192;
    if (sv[0] || sv[1]) {
        if (sv[0] != g_closed_fd) close(sv[0]);   /* the mod may have closed it already */
        close(sv[1]);
        g_closed_fd = -1;
    }
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    g_got = g_bad = 0;
}
static void session_new(void) {
    memset(&g_state, 0, sizeof(g_state));
    g_state.worker_stack = STACK_BASE;
    g_state.session = platform_now() | 1u;
    g_log[0] = 0; g_shutdowns = 0;
    g_closes = 0;
}
static uint8_t g_src[262144];
static uint32_t stack_used(void) {         /* bytes of the sender's 8 KiB that were written */
    volatile uint8_t *lo = (volatile uint8_t *)(uintptr_t)(STACK_BASE + 4096u);
    uint32_t i = 0; while (i < 8192u && lo[i] == 0xA5) i++;
    return 8192u - i;
}

static int fd_open(int fd) { struct stat st; return fstat(fd, &st) == 0; }
static void *release_after(void *arg) {          /* the kernel lets the sender go */
    delay_ms((uint32_t)(uintptr_t)arg);
    g_block_sendto = 0;
    return 0;
}

static void *off_after_1s(void *arg) {
    (void)arg;
    delay_ms(1000);
    g_state.stop_flag = 1;          /* OFF asks the worker to stop */
    return 0;
}

static void *driver(void *arg) {
    uint32_t t0, tid, i, dt; int rc; (void)arg;

    /* T1: normal transfer, then the stop the worker does at OFF. */
    session_new(); pair(); g_drain = 1;
    h_tx_start();
    tid = g_state.tx.tid;
    chk("t1_sender_started", g_state.tx.running == 1u && task_alive(tid), "tid %u", tid);
    for (i = 0, rc = 0; i < 5u && rc == 0; i++) {
        for (uint32_t k = 0; k < sizeof(g_src); k++) g_src[k] = (uint8_t)(((uint64_t)i * sizeof(g_src) + k) * 7u + 3u);
        rc = h_send_async(sv[0], g_src, sizeof(g_src));
    }
    rc |= h_tx_flush_fd(sv[0]);
    for (t0 = platform_now(); g_got < 5ull * sizeof(g_src) && platform_now() - t0 < 3000u; ) delay_ms(5);
    chk("t1_all_bytes_delivered_in_order", rc == 0 && g_got == 5ull * sizeof(g_src) && g_bad == 0, "rc %d got %llu bad %llu", rc, (unsigned long long)g_got, (unsigned long long)g_bad);
    t0 = platform_now(); h_tx_stop(); dt = platform_now() - t0;
    chk("t1_stop_idle_sender", g_state.tx.running == 0u && dt < 600u && wait_gone(tid, 1000u) >= 0, "tx_stop %u ms, log '%s'", dt, g_log);
    chk("t1_stack_inside_its_8k", stack_used() > 0u && stack_used() < 8192u, "%u bytes used (native build, not the ARM figure)", stack_used());

    /* T2: OFF while the sender waits on a client that reads nothing. */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    delay_ms(600);
    chk("t2_sender_is_mid_send", rc == 0 && g_state.tx.busy == 1u, "busy %u moved %u", g_state.tx.busy, g_state.tx.moved);
    t0 = platform_now(); g_state.stop_flag = 1;
    rc = h_tx_flush_fd(sv[0]); dt = platform_now() - t0;
    chk("t2_off_ends_the_send", rc == -1 && dt <= 700u && g_state.tx.busy == 0u, "flush rc %d after %u ms", rc, dt);
    t0 = platform_now(); h_tx_stop(); dt = platform_now() - t0;
    chk("t2_off_stops_the_sender", g_state.tx.running == 0u && dt <= 600u && wait_gone(tid, 1000u) >= 0, "tx_stop %u ms, log '%s'", dt, g_log);

    /* T3: no OFF, the client stalls: the send gives up by itself (5 s), under the 15 s cap. */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    t0 = platform_now(); rc = h_tx_flush_fd(sv[0]); dt = platform_now() - t0;
    chk("t3_stalled_client_bounded", rc == -1 && dt >= 4500u && dt <= 6500u && g_shutdowns == 0u, "flush rc %d after %u ms, shutdowns %u", rc, dt, g_shutdowns);
    h_tx_stop();
    chk("t3_sender_gone", wait_gone(tid, 500u) >= 0, "");

    /* T4: the loader zeroes the state (next ON) under a sender still in a send. */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    delay_ms(600);
    memset(&g_state, 0, sizeof(g_state));           /* load_code(): bss zeroed, session 0 */
    rc = wait_gone(tid, 2000u);
    chk("t4_zeroed_state_sender_ends", rc >= 0 && rc <= 900, "gone after %d ms", rc);
    chk("t4_cookie_page_untouched", *(volatile uint32_t *)(uintptr_t)STACK_BASE == (0x4B545357u ^ STACK_BASE), "");

    /* T5: the same, idle sender. */
    session_new(); pair();
    h_tx_start(); tid = g_state.tx.tid;
    delay_ms(150);
    memset(&g_state, 0, sizeof(g_state));
    rc = wait_gone(tid, 2000u);
    chk("t5_zeroed_state_idle_sender_ends", rc >= 0 && rc <= 600, "gone after %d ms", rc);

    /* T6: zeroed, and a new session number set at once (an ON that was not refused):
     * how long does a sender in a send live on? */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    delay_ms(600);
    memset(&g_state, 0, sizeof(g_state));
    g_state.session = 0x12345679u; g_state.worker_stack = STACK_BASE;
    rc = wait_gone(tid, 8000u);
    printf("INFO t6_sender_under_a_new_session: gone after %d ms; it then wrote tx.running=%u tx.err=%d into the new state\n",
           rc, g_state.tx.running, g_state.tx.err); fflush(stdout);
    chk("t6_ends_within_the_5s_send_bound", rc >= 0 && rc <= 5600, "%d ms", rc);

    /* T7: a sender that never comes back from the kernel: flush gives up
     * after 15 s without progress, the fd stays open, no shutdown(). */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    g_block_sendto = 1; g_block_fd = sv[0];
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    t0 = platform_now(); rc = h_tx_flush_fd(sv[0]); dt = platform_now() - t0;
    chk("t7_stuck_sender_flush_gives_up", rc == h_stuck() && dt >= 14900u && dt <= 16000u && g_shutdowns == 0u, "rc %d after %u ms, shutdowns %u, log '%s'", rc, dt, g_shutdowns, g_log);

    /* T9: while it is stuck, a new connection does not wait for it again,
     * sends on the worker and gets its own socket back to close. */
    {
        int b[2];
        static uint8_t got[16384];
        ssize_t n, total = 0;
        socketpair(AF_UNIX, SOCK_STREAM, 0, b);
        for (i = 0; i < 8192u; i++) g_src[i] = (uint8_t)(i * 13u + 1u);
        t0 = platform_now();
        rc = h_send_async(b[0], g_src, 8192u);
        int rc2 = h_tx_flush_fd(b[0]);
        dt = platform_now() - t0;
        while ((n = recv(b[1], got + total, sizeof(got) - (size_t)total, MSG_DONTWAIT)) > 0) total += n;
        chk("t9_other_connection_not_held", rc == 0 && rc2 == -1 && dt < 1000u && total == 8192 &&
            memcmp(got, g_src, 8192u) == 0 && g_shutdowns == 0u,
            "send %d flush %d after %u ms, %ld bytes", rc, rc2, dt, (long)total);
        close(b[0]); close(b[1]);
        t0 = platform_now(); rc = h_tx_flush_fd(sv[0]); dt = platform_now() - t0;
        chk("t9_held_socket_still_stuck_no_second_wait", rc == h_stuck() && dt < 1000u, "rc %d after %u ms", rc, dt);
    }
    t0 = platform_now(); g_state.stop_flag = 1; h_tx_stop(); dt = platform_now() - t0;
    chk("t7_stop_waits_2s_then_reports", g_state.tx.running == 1u && dt >= 1900u && dt <= 3000u && strstr(g_log, "tx_stop_timeout") != 0, "tx_stop %u ms, log '%s'", dt, g_log);
    /* the worker has ended, an ON is refused and zeroes the state: the sender must end once the kernel lets go */
    memset(&g_state, 0, sizeof(g_state));
    g_block_sendto = 0;
    rc = wait_gone(tid, 2000u);
    chk("t7_stuck_sender_ends_after_zeroing", rc >= 0 && rc <= 500, "gone after %d ms", rc);

    /* T8: OFF while the worker waits on a stuck sender: the wait ends 0.5 s
     * after the stop, not after 15 s, so OFF's 4 s wait for the worker holds
     * (0.5 s here, 2 s for tx_stop). */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    g_block_sendto = 1; g_block_fd = sv[0];
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    {
        pthread_t off;
        pthread_create(&off, 0, off_after_1s, 0);
        t0 = platform_now(); rc = h_tx_flush_fd(sv[0]); dt = platform_now() - t0;
        pthread_join(off, 0);
    }
    chk("t8_off_bounds_the_wait_on_a_stuck_sender", rc == h_stuck() && dt >= 1400u && dt <= 2500u && g_shutdowns == 0u,
        "rc %d after %u ms", rc, dt);
    t0 = platform_now(); h_tx_stop(); dt = platform_now() - t0;
    chk("t8_off_total_under_4s", dt <= 3000u && g_state.tx.running == 1u, "tx_stop %u ms", dt);
    chk("t8_held_socket_never_closed_under_the_sender", g_closes == 0 && fd_open(sv[0]) && g_state.tx.left == (uint32_t)sv[0] + 1u,
        "closes %d, fd open %d, left %u", g_closes, fd_open(sv[0]), g_state.tx.left);
    memset(&g_state, 0, sizeof(g_state));
    g_block_sendto = 0;
    rc = wait_gone(tid, 2000u);
    chk("t8_sender_ends_once_released", rc >= 0 && rc <= 500, "gone after %d ms", rc);

    /* T10: OFF, and a sender only slow (held 700 ms in its call, then back):
     * the flush gives up at 0.5 s and leaves the socket open; once tx_stop()
     * has seen the sender end, the socket is closed. */
    session_new(); pair(); g_drain = 1;
    h_tx_start(); tid = g_state.tx.tid;
    g_block_sendto = 1; g_block_fd = sv[0];
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    delay_ms(100);
    g_state.stop_flag = 1;
    {
        pthread_t rel; int a = sv[0];
        pthread_create(&rel, 0, release_after, (void *)(uintptr_t)700u);
        t0 = platform_now(); rc = h_tx_flush_fd(a); dt = platform_now() - t0;
        h_tx_stop();
        pthread_join(rel, 0);
        chk("t10_slow_sender_at_off_socket_closed_once_it_ended",
            rc == h_stuck() && g_state.tx.running == 0u && g_closes == 1 && g_closed_fd == a && g_state.tx.left == 0u &&
            strstr(g_log, "tx_fd_closed") != 0,
            "flush rc %d after %u ms, running %u, closes %d (fd %d of %d), log '%s'", rc, dt, g_state.tx.running, g_closes, g_closed_fd, a, g_log);
    }
    chk("t10_sender_gone", wait_gone(tid, 1000u) >= 0, "");

    /* T11: a suspend cuts the wait on a stuck sender (0.5 s); after the wake
     * connection B is served on the worker; then the kernel lets the sender
     * go and its send on A fails (A's peer is gone). B gets no error of A's,
     * and A's socket is closed once the sender is idle. */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    g_block_sendto = 1; g_block_fd = sv[0];
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    delay_ms(100);
    g_state.srv.suspending = 1;
    rc = h_tx_flush_fd(sv[0]);
    g_state.srv.suspending = 0;                   /* wake */
    {
        int b[2], a = sv[0], rc2, rc3, rc4;
        static uint8_t got[65536];
        ssize_t n, total = 0;
        socketpair(AF_UNIX, SOCK_STREAM, 0, b);
        for (i = 0; i < 8192u; i++) g_src[i] = (uint8_t)(i * 13u + 1u);
        rc2 = h_send_async(b[0], g_src, 8192u);   /* on the worker: the sender is stuck */
        close(sv[1]); sv[1] = -1;                 /* A's peer goes away */
        g_block_sendto = 0;                       /* the sender's send on A now fails */
        for (t0 = platform_now(); g_state.tx.busy && platform_now() - t0 < 2000u; ) delay_ms(5);
        int a_err = g_state.tx.err;
        rc3 = h_send_async(b[0], g_src, 8192u);   /* handed to the sender again */
        rc4 = h_tx_flush_fd(b[0]);
        while ((n = recv(b[1], got + total, sizeof(got) - (size_t)total, MSG_DONTWAIT)) > 0) total += n;
        chk("t11_other_connection_not_given_the_stuck_connections_error",
            rc == h_stuck() && rc2 == 0 && a_err == -1 && rc3 == 0 && rc4 == 0 && total == 16384 &&
            memcmp(got, g_src, 8192u) == 0 && memcmp(got + 8192, g_src, 8192u) == 0,
            "A flush %d, B sends %d %d, A's error %d, B flush %d, %ld bytes at B", rc, rc2, rc3, a_err, rc4, (long)total);
        chk("t11_left_socket_closed_once_the_sender_is_idle",
            g_closes == 1 && g_closed_fd == a && g_state.tx.left == 0u && strstr(g_log, "tx_fd_closed") != 0,
            "closes %d (fd %d of %d), left %u, log '%s'", g_closes, g_closed_fd, a, g_state.tx.left, g_log);
        close(b[0]); close(b[1]);
    }
    g_state.stop_flag = 1; h_tx_stop();
    chk("t11_sender_ends", g_state.tx.running == 0u && wait_gone(tid, 1000u) >= 0, "");
    sv[1] = socket(AF_UNIX, SOCK_STREAM, 0);     /* so pair() can close it */

    /* T12: the sender sticks in the middle of a response: the next buffer's
     * wait gives up after 15 s and marks it stuck, so the end of that
     * connection does not wait 15 s more (README: waits stop after 15 s). */
    session_new(); pair(); g_drain = 0;
    h_tx_start(); tid = g_state.tx.tid;
    g_block_sendto = 1; g_block_fd = sv[0];
    rc = h_send_async(sv[0], g_src, sizeof(g_src));
    {
        uint32_t dt2; int rc2;
        t0 = platform_now(); rc2 = h_send_async(sv[0], g_src, sizeof(g_src)); dt = platform_now() - t0;
        t0 = platform_now(); rc = h_tx_flush_fd(sv[0]); dt2 = platform_now() - t0;
        chk("t12_mid_response_stuck_holds_the_worker_15s_not_30",
            rc2 == -1 && rc == h_stuck() && dt >= 14900u && dt <= 16000u && dt2 < 1000u && g_state.tx.stuck == 1u,
            "send %d after %u ms, flush %d after %u ms, log '%s'", rc2, dt, rc, dt2, g_log);
    }
    g_state.stop_flag = 1; h_tx_stop();
    chk("t12_held_socket_never_closed_under_the_sender", g_closes == 0 && fd_open(sv[0]) && g_state.tx.running == 1u,
        "closes %d, fd open %d", g_closes, fd_open(sv[0]));
    memset(&g_state, 0, sizeof(g_state));
    g_block_sendto = 0;
    chk("t12_sender_ends_once_released", wait_gone(tid, 2000u) >= 0, "");

    printf("checks=%d failures=%d\n", g_checks, g_fail);
    return 0;
}

int main(void) {
    pthread_t rd, dr; pthread_attr_t at;
    void *st = mmap((void *)(uintptr_t)STACK_BASE, STACK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *ds = mmap((void *)(uintptr_t)0x30000000u, 1u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (st != (void *)(uintptr_t)STACK_BASE || ds != (void *)(uintptr_t)0x30000000u) { puts("mmap failed"); return 2; }
    if ((uintptr_t)&g_state > 0x7fffffffu - sizeof(g_state)) { puts("state not below 2 GiB"); return 2; }
    memset((uint8_t *)st + 4096, 0xA5, 8192);
    *(volatile uint32_t *)st = 0x4B545357u ^ STACK_BASE;
    pthread_create(&rd, 0, reader, 0);
    pthread_attr_init(&at); pthread_attr_setstack(&at, ds, 1u << 20);
    pthread_create(&dr, &at, driver, 0);
    pthread_join(dr, 0);
    return g_fail ? 1 : 0;
}
