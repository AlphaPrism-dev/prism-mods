/* Host runner for the freestanding WiFiSync check suite, plus host-only
 * checks with real processes, under a SIGCHLD handler that reaps every child
 * (waitpid(-1)) the way im.elf's does on the camera. */
#define _POSIX_C_SOURCE 200809L
#include "wifisync_core.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

typedef struct ws_check_result {
    const char *name;
    unsigned int pass;
} ws_check_result;

extern ws_check_result g_checks[];
extern unsigned int g_check_count;
extern unsigned int g_check_fail;

int ws_run_checks(void);

static char g_rc_path[64];

static void reaper(int sig) {
    int st;
    (void)sig;
    while (waitpid(-1, &st, WNOHANG) > 0) {}
}

static int real_poll(void *ctx, int pid, int *status) {
    pid_t r;
    (void)ctx;
    r = waitpid((pid_t)pid, status, WNOHANG);
    if (r < 0) return -10;                    /* ECHILD: reaped by the handler */
    return (int)r;
}

static void real_kill(void *ctx, int pid) {
    (void)ctx;
    kill(-(pid_t)pid, SIGKILL);
    kill((pid_t)pid, SIGKILL);
}

static void real_sleep(void *ctx, uint32_t ms) {
    struct timespec ts;
    (void)ctx;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, 0);
}

/* Same rule as the mod: only a complete "<rc>\n" line counts. */
/* A killed group is gone once its orphans are reaped: wait for it up to 2 s
 * instead of looking once after a fixed pause (a nanosleep cut short by the
 * wrapper's SIGCHLD, a slow reaper). */
static int group_gone(pid_t pgid) {
    int i;
    for (i = 0; i < 100; i++) {
        if (kill(-pgid, 0) != 0) return 1;
        real_sleep(0, 20u);
    }
    return 0;
}

static int real_read_rc(void *ctx, uint32_t *rc) {
    char buf[8];
    size_t n;
    FILE *f = fopen(g_rc_path, "rb");
    (void)ctx;
    if (!f) return 0;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    if (n < 2 || buf[n - 1] != '\n') return 0;
    *rc = (uint32_t)strtoul(buf, 0, 10);
    return 1;
}

static int real_group_alive(void *ctx, int pgid) {
    (void)ctx;
    return pgid > 0 && kill(-(pid_t)pgid, 0) == 0;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* OFF requested 300 ms after the wait began. */
static double g_off_at;
static int off_requested(void *ctx) {
    (void)ctx;
    return g_off_at > 0.0 && now_s() >= g_off_at;
}

/* fork + setpgid + exec of run_ap()'s wrapper around `script`. */
static pid_t spawn_wrapped(const char *script) {
    char cmd[256];
    pid_t pid;
    snprintf(cmd, sizeof(cmd), "/bin/sh -c '%s'; r=$?; echo $r > %s; exit $r", script, g_rc_path);
    unlink(g_rc_path);
    pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        execl("/bin/sh", "sh", "-c", cmd, (char *)0);
        _exit(127);
    }
    if (pid > 0) (void)setpgid(pid, pid);       /* the group exists on return, whoever runs first */
    return pid;
}

static int real_process_checks(void) {
    ws_child_ops ops;
    struct sigaction sa;
    double t0, took;
    uint32_t rc;
    int err, ok = 1;
    pid_t pid;

    snprintf(g_rc_path, sizeof(g_rc_path), "/tmp/wifisync_ap_rc_%d", (int)getpid());
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = reaper;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa, 0);              /* like im.elf: someone else reaps */
#ifdef __linux__
    /* Orphans of a killed group come to this process and its reaper, as
     * they go to the camera's /sbin/init (which reaps them), not to a
     * container's PID 1 that may leave them zombies. */
    (void)prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0);
#endif
    ops.ctx = 0;
    ops.poll_exit = real_poll;
    ops.kill_group = real_kill;
    ops.sleep_ms = real_sleep;
    ops.stop = 0;
    ops.now_ms = 0;

    /* 1. The race: the handler reaps the script, wait4 gets ECHILD. Without
     * the result file the code is lost (what broke ON in the emulator). */
    ops.read_rc = 0;
    pid = spawn_wrapped("exit 3");
    rc = ws_wait_bounded(&ops, (int)pid, 1000u, 20u, &err);
    printf("%s host_reaper_race_reproduced (rc=%u, wait_err=%d)\n",
           (rc == WS_WAIT_LOST && err == -10) ? "PASS" : "FAIL", rc, err);
    ok &= (rc == WS_WAIT_LOST && err == -10);

    /* 2. With the result file the real exit code comes back. */
    ops.read_rc = real_read_rc;
    pid = spawn_wrapped("exit 3");
    rc = ws_wait_bounded(&ops, (int)pid, 5000u, 20u, &err);
    printf("%s host_reaper_rc_from_file (rc=%u, wait_err=%d)\n", rc == 3u ? "PASS" : "FAIL", rc, err);
    ok &= (rc == 3u);
    pid = spawn_wrapped("exit 0");
    rc = ws_wait_bounded(&ops, (int)pid, 5000u, 20u, &err);
    printf("%s host_reaper_rc0_from_file (rc=%u)\n", rc == 0u ? "PASS" : "FAIL", rc);
    ok &= (rc == 0u);

    /* 3. A hung script is still cut at the cap and its group killed. */
    pid = spawn_wrapped("sleep 30 & wait");
    t0 = now_s();
    rc = ws_wait_bounded(&ops, (int)pid, 500u, 20u, &err);
    took = now_s() - t0;
    printf("%s host_hung_script_times_out (rc=%u, %.2f s)\n",
           (rc == WS_WAIT_TIMED_OUT && took < 2.0) ? "PASS" : "FAIL", rc, took);
    ok &= (rc == WS_WAIT_TIMED_OUT && took < 2.0);
    {
        int gone = group_gone(pid);
        printf("%s host_hung_script_group_killed\n", gone ? "PASS" : "FAIL");
        ok &= gone;
    }

    /* 4. OFF during a recovery: a hung `up` (30 s cap) gives up within a step
     * of the request and its group is killed. */
    ops.stop = off_requested;
    pid = spawn_wrapped("sleep 30 & wait");
    t0 = now_s();
    g_off_at = t0 + 0.3;
    rc = ws_wait_bounded(&ops, (int)pid, 30000u, 20u, &err);
    took = now_s() - t0;
    g_off_at = 0.0;
    ops.stop = 0;
    printf("%s host_off_stops_hung_recovery (rc=%u, %.2f s)\n",
           (rc == WS_WAIT_STOPPED && took < 1.0) ? "PASS" : "FAIL", rc, took);
    ok &= (rc == WS_WAIT_STOPPED && took < 1.0);
    {
        int gone = group_gone(pid);
        printf("%s host_off_stopped_group_killed\n", gone ? "PASS" : "FAIL");
        ok &= gone;
    }

    /* 5. A real process group of ours outliving its wait: kill(-pgid, 0)
     * sees it, every new call is refused until it is gone. */
    {
        ws_server s;
        ws_wlan_ops w;
        uint32_t busy1, gate1, busy2;
        int good;
        memset(&s, 0, sizeof(s));
        memset(&w, 0, sizeof(w));
        w.group_alive = real_group_alive;
        pid = spawn_wrapped("sleep 30 & wait");
        real_sleep(0, 100u);
        ws_child_track(&s, (uint32_t)pid);
        busy1 = ws_child_busy(&s, &w);
        gate1 = ws_ap_gate(&s, "up", &w);
        real_kill(0, (int)pid);
        (void)group_gone(pid);
        busy2 = ws_child_busy(&s, &w);
        good = busy1 == 1u && gate1 == WS_AP_BUSY && busy2 == 0u && ws_ap_gate(&s, "up", &w) == 0u;
        printf("%s host_live_group_blocks_spawn (busy %u then %u)\n", good ? "PASS" : "FAIL", busy1, busy2);
        ok &= good;
    }

    signal(SIGCHLD, SIG_DFL);
    unlink(g_rc_path);
    return ok;
}

/* The card watcher model's figures (wifisync_checks.c, run_watcher_cost_checks). */
extern const unsigned int g_watch_cost[4];
extern unsigned int g_watch_fig[4][9];

static void print_watch_figures(void) {
    unsigned int c;
    printf("card watcher model: 20 RAW+JPG shots (.JPG first) at 11 fps, 3,000 photos in the folder,"
           " one scan a second; lookup of a missing name / a found one\n");
    for (c = 0; c < 4u; c++) {
        const unsigned int *f = g_watch_fig[c];
        printf("  %2u/%-2u ms: burst busy %u of %u ms (%.1f%%), longest scan %u ms, latency max %u ms avg %u ms;"
               " idle 60 s busy %.1f%% (hook scan %.1f%%)\n",
               g_watch_cost[c], g_watch_cost[c] / 2u, f[0], f[1], f[1] ? 100.0 * f[0] / f[1] : 0.0, f[2], f[3],
               f[5] ? f[4] / f[5] : 0u, f[8] ? 100.0 * f[6] / f[8] : 0.0, f[8] ? 100.0 * f[7] / f[8] : 0.0);
    }
}

int main(void) {
    unsigned int i;
    int failures = ws_run_checks();
    for (i = 0; i < g_check_count; i++)
        printf("%s %s\n", g_checks[i].pass ? "PASS" : "FAIL", g_checks[i].name);
    print_watch_figures();
    if (!real_process_checks()) failures++;
    printf("checks=%u failures=%d\n", g_check_count + 8u, failures);
    return failures ? 1 : 0;
}
