/* Host runner for the freestanding WiFiSync check suite, plus one host-only
 * check with real processes: a hung ap.sh stand-in must not hold the caller. */
#define _POSIX_C_SOURCE 200809L
#include "wifisync_core.h"

#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct ws_check_result {
    const char *name;
    unsigned int pass;
} ws_check_result;

extern ws_check_result g_checks[];
extern unsigned int g_check_count;
extern unsigned int g_check_fail;

int ws_run_checks(void);

static int real_poll(void *ctx, int pid, int *status) {
    (void)ctx;
    return (int)waitpid((pid_t)pid, status, WNOHANG);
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

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* The same fork/setpgid/exec and bounded wait as run_ap() in wifisync_mod.c,
 * on a script that never returns (it waits on a child, like a blocked rmmod). */
static int hung_script_check(void) {
    ws_child_ops ops;
    double t0, took;
    uint32_t rc;
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        execl("/bin/sh", "sh", "-c", "sleep 30 & wait", (char *)0);
        _exit(127);
    }
    if (pid < 0) return 0;
    ops.ctx = 0;
    ops.poll_exit = real_poll;
    ops.kill_group = real_kill;
    ops.sleep_ms = real_sleep;
    t0 = now_s();
    rc = ws_wait_bounded(&ops, (int)pid, 500u, 20u);
    took = now_s() - t0;
    printf("%s host_hung_script_times_out (rc=%u, %.2f s)\n",
           (rc == WS_WAIT_TIMED_OUT && took < 2.0) ? "PASS" : "FAIL", rc, took);
    /* The group is gone: no process left with that group id. */
    real_sleep(0, 100u);
    {
        int gone = (kill(-pid, 0) != 0);
        printf("%s host_hung_script_group_killed\n", gone ? "PASS" : "FAIL");
        return rc == WS_WAIT_TIMED_OUT && took < 2.0 && gone;
    }
}

int main(void) {
    unsigned int i;
    int failures = ws_run_checks();
    for (i = 0; i < g_check_count; i++)
        printf("%s %s\n", g_checks[i].pass ? "PASS" : "FAIL", g_checks[i].name);
    if (!hung_script_check()) failures++;
    printf("checks=%u failures=%d\n", g_check_count + 2u, failures);
    return failures ? 1 : 0;
}
