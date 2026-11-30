/* WiFiSync adapter host shim: tests that execute wifisync_mod.c itself.
 *
 * The portable checks and Unicorn run wifisync_core.c, and the host matrix
 * uses wifisync_host.c; until this file nothing executed the adapter. Here
 * wifisync_mod.c is compiled for the host with -DWS_ADAPTER_SHIM (its raw
 * syscalls go to test_adapter_shim_sys.c) and its own functions are called:
 * run_ap() and its wrapper, the worker loop, sock_send, OFF, ON, the AP
 * health check. Linux only (pointers must fit the adapter's 32-bit ints).
 *
 * Build (tests/test_wifisync_adapter_shim.py does this):
 *   python3 -m tools.research.wifisync_embed --out OUT/wifisync_ap_script.h
 *   gcc -std=gnu11 -O1 -no-pie -fno-pie -IOUT -Imods/wifisync \
 *       -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-unused-function \
 *       mods/wifisync/test_adapter_shim.c mods/wifisync/test_adapter_shim_sys.c \
 *       mods/wifisync/wifisync_core.c -lpthread -o OUT/adapter_shim
 */
#define WS_ADAPTER_SHIM 1
#include <stdio.h>
#include <string.h>

#include "test_adapter_shim.h"

/* im.elf's suspend function, PLT stubs, path and GOT words: the shim's own
 * copies (same bytes as on the camera), so suspend_hook_install() can run. */
static uint8_t  shim_im_fn[0x5C];
static uint8_t  shim_open_plt[12], shim_close_plt[12];
static char     shim_power_path[17];
static uint32_t shim_got[2] __attribute__((aligned(4)));
#define IM_SUSPEND_FN   ((uint32_t)(uintptr_t)shim_im_fn)
#define IM_SUSPEND_PATH ((uint32_t)(uintptr_t)shim_power_path)
#define IM_OPEN_PLT     ((uint32_t)(uintptr_t)shim_open_plt)
#define IM_CLOSE_PLT    ((uint32_t)(uintptr_t)shim_close_plt)
#define IM_OPEN_GOT     ((uint32_t)(uintptr_t)&shim_got[0])
#define IM_CLOSE_GOT    ((uint32_t)(uintptr_t)&shim_got[1])

#include "wifisync_mod.c"

/* The SMOD v2 bss the loader maps after the code. */
__typeof__(__smod_bss[0]) __smod_bss[(sizeof(struct ws_mod_state) + 64u) / sizeof(__smod_bss[0])]
    __attribute__((aligned(16)));

static const char k_im_fn[0x5C] =
    "\xb0\xb5\x41\xf2\x01\x01\x00\xaf\x05\x46\x11\x48\xff\xf7\x42\xed"
    "\x04\x1e\x19\xdb\x01\x2d\x05\xd1\x01\xf0\xdc\xfa\x20\x46\x0d\x49"
    "\x04\x22\x0a\xe0\x01\xf0\xf4\xfa\x10\xb1\x01\xf0\xd3\xfa\x06\xe0"
    "\x01\xf0\xd0\xfa\x08\x49\x20\x46\x03\x22\xff\xf7\xbe\xed\x20\x46"
    "\xff\xf7\x04\xee\x00\x20\xb0\xbd\x4f\xf0\xff\x30\xb0\xbd\x00\xbf"
    "\x5e\xbf\x00\x00\x6f\xbf\x00\x00\x74\xbf\x00\x00";
#define GOT_PLT0 0x00008E58u   /* what a lazy JUMP_SLOT holds before its first call */

static int g_checks, g_fail;

static void chk(const char *name, int cond) {
    g_checks++;
    if (!cond) g_fail++;
    printf("%s %s\n", cond ? "PASS" : "FAIL", name);
}

/* ---- fake Sony Fsys: no SD file (the adapter's ON reads none it needs) --- */
static int ff_open(const char *path, uint32_t *handle, int flags) { (void)path; (void)handle; (void)flags; return -1; }
static int ff_read(int h, void *buf, int32_t len) { (void)h; (void)buf; (void)len; return -1; }
static int ff_close(int h) { (void)h; return 0; }
static int ff_stat(const char *path, void *st) { (void)path; (void)st; return -1; }
static int ff_first(const char *pat, uint32_t attr, void *fi) { (void)pat; (void)attr; (void)fi; return -1; }
static int ff_next(void *fi) { (void)fi; return -1; }

/* A loaded mod: zeroed state, the magic, Fsys resolved, im.elf as on the camera. */
static void fresh(void) {
    shim_reset();
    memset(__smod_bss, 0, sizeof(struct ws_mod_state));
    WS_STATE->magic = WS_BSS_MAGIC;
    WS_STATE->fsys.open = ff_open;
    WS_STATE->fsys.read = ff_read;
    WS_STATE->fsys.close = ff_close;
    WS_STATE->fsys.stat = ff_stat;
    WS_STATE->fsys.find_first = ff_first;
    WS_STATE->fsys.find_next = ff_next;
    WS_STATE->fsys.ready = 1;
    WS_STATE->listen_fd = -1;
    memcpy(shim_im_fn, k_im_fn, sizeof(shim_im_fn));
    memcpy(shim_open_plt, "\x00\xc6\x8f\xe2\x0b\xca\x8c\xe2\xac\xfd\xbc\xe5", 12);
    memcpy(shim_close_plt, "\x00\xc6\x8f\xe2\x0b\xca\x8c\xe2\x80\xfc\xbc\xe5", 12);
    memcpy(shim_power_path, "/sys/power/state", 17);
    shim_got[0] = shim_got[1] = GOT_PLT0;
}

/* ws_server set up as ON does, for the paths that need it (worker loop). */
static void server_up(void) {
    ws_config cfg;
    ws_fs_ops fs;
    ws_platform plat;
    cfg_defaults(&cfg);
    fs.ctx = 0; fs.stat = wfs_stat; fs.open = wfs_open; fs.read = wfs_read; fs.close = wfs_close;
    plat.ctx = 0; plat.now_ms = platform_now_cb; plat.log = platform_log_cb;
    plat.set_power = platform_set_power; plat.should_stop = platform_should_stop;
    plat.yield = platform_yield;
    ws_init(&WS_STATE->srv, &cfg, &fs, &plat, WS_STATE->io, sizeof(WS_STATE->io));
}

static int call_index(int nr, int from) {
    uint32_t i;
    for (i = (uint32_t)from; i < g_sh.ncalls && i < SHIM_CALLS; i++) if (g_sh.calls[i].nr == nr) return (int)i;
    return -1;
}

/* ---- run_ap: the ap.sh wrapper, bounded waits, the child side --------- */
static void t_run_ap(void) {
    int rc, s, g, e;
    fresh();
    snprintf(g_sh.last_action, sizeof(g_sh.last_action), "up");
    g_sh.next_child.polls_to_exit = 2;
    g_sh.next_child.rc = 3;
    rc = run_ap("up");
    chk("run_ap_returns_ap_sh_code", rc == 3 && WS_STATE->srv.ap_rc == 3u);
    chk("run_ap_logs_call_before_fork", shim_log_has("ap_call_up") &&
                                        call_index(5, 0) < call_index(2, 0));

    /* im.elf's SIGCHLD handler reaped the child: the wrapper's file has the code. */
    fresh();
    snprintf(g_sh.last_action, sizeof(g_sh.last_action), "up");
    g_sh.next_child.polls_to_exit = 1;
    g_sh.next_child.rc = 0;
    g_sh.next_child.reaped_elsewhere = 1;
    rc = run_ap("up");
    chk("run_ap_code_from_file_when_reaped_elsewhere", rc == 0 && shim_log_has("ap_wait_err"));

    /* A hung call: its group is killed at the cap (4 s for standby). */
    fresh();
    snprintf(g_sh.last_action, sizeof(g_sh.last_action), "standby");
    rc = run_ap("standby");
    chk("run_ap_hung_call_killed_at_cap", rc == (int)WS_WAIT_TIMED_OUT && g_sh.children[0].killed &&
                                          g_sh.slept_ms >= 4000u && g_sh.slept_ms <= 4300u &&
                                          shim_log_has("ap_timeout"));

    /* The child: out of the real-time class, its own group, then the wrapper
     * that leaves the exit code in ap.<action>.rc. */
    fresh();
    g_sh.fork_child_once = 1;
    if (!setjmp(g_sh.exit_jmp)) (void)run_ap("up");
    s = call_index(156, 0);
    g = call_index(57, 0);
    e = call_index(11, 0);
    chk("run_ap_child_leaves_rt_then_groups_then_execs", s >= 0 && g > s && e > g &&
                                                          g_sh.calls[s].b == 0 && g_sh.calls[g].a == 0 &&
                                                          g_sh.exit_code == 127);
    chk("run_ap_child_wrapper_writes_rc", !strcmp(g_sh.exec_path, "/bin/sh") &&
                                          strstr(g_sh.exec_cmd, "/tmp_bt/wifisync/ap.sh \"$1\"") &&
                                          strstr(g_sh.exec_cmd, "echo $r > /tmp_bt/wifisync/ap.$1.rc") &&
                                          strstr(g_sh.exec_cmd, "exit $r"));
}

/* ---- sock_send: a send that makes no progress ends the call ------------ */
static void t_sock_send(void) {
    fresh();
    g_sh.send_script[0] = 0;
    g_sh.send_script_n = 1;
    chk("sock_send_zero_byte_send_fails_once", sock_send((void *)(uintptr_t)7u, "abcdef", 6u) == -1 &&
                                               g_sh.sends == 1u);
    fresh();
    g_sh.send_script[0] = 2;
    g_sh.send_script[1] = 4;
    g_sh.send_script_n = 2;
    chk("sock_send_partial_sends_complete", sock_send((void *)(uintptr_t)7u, "abcdef", 6u) == 0 &&
                                            g_sh.sends == 2u && g_sh.sent_bytes == 6u);
}

/* ---- the worker loop: a poll or accept that did not wait is followed by a
 * pause, never by another poll at once (it runs among im.elf's threads). */
static uint32_t g_stop_after_polls;
static void stop_after_polls(void) {
    if (g_sh.polls >= g_stop_after_polls) WS_STATE->stop_flag = 1;
}
static void t_worker_pauses(void) {
    fresh();
    server_up();
    WS_STATE->listen_fd = 50;
    g_sh.poll_script[0] = SHIM_POLL_ERR;
    g_sh.poll_script[1] = SHIM_POLL_ERR;
    g_sh.poll_script[2] = SHIM_POLL_READY;        /* accept refuses (EMFILE) */
    g_sh.poll_script[3] = SHIM_POLL_TIMEOUT;
    g_sh.poll_script_n = 4;
    g_sh.accept_rc = -24;
    g_stop_after_polls = 4;
    g_sh.on_poll = stop_after_polls;
    ws_worker();
    /* Two error polls and one refused accept: one 100 ms pause after each,
     * the timeout poll waited by itself; four polls in all, no spin. */
    chk("worker_pauses_after_polls_that_did_not_wait", g_sh.polls == 4u && g_sh.sleeps_100ms == 3u &&
                                                        g_sh.accepts == 1u);
    chk("worker_leaves_rt_class", call_index(156, 0) >= 0 && WS_STATE->srv.worker_policy == 0u);
    chk("worker_closes_its_listener", shim_called_with(6, 50) && WS_STATE->worker_running == 0u);
}

/* ---- OFF waits for the worker by the clock, 4 s ------------------------ */
static void t_off_wait(void) {
    fresh();
    WS_STATE->worker_running = 1;
    ws_on(0);
    chk("off_waits_4s_by_clock", g_sh.slept_ms >= 4000u && g_sh.slept_ms <= 4100u &&
                                 shim_log_has("worker_stop_timeout") && shim_log_has("mod_off"));
}

/* ---- AP health, without a fork --------------------------------------- */
static void t_health(void) {
    fresh();
    shim_file_put("/sys/class/net/wlan0/operstate", "up\n");
    shim_file_put("/proc/modules", "cfg80211 1 0 - Live 0x0\nbcmdhd 1 0 - Live 0x0\n");
    shim_file_put("/tmp_bt/wifisync/wpa.pid", "321\n");
    g_sh.group_alive[0] = 321;
    chk("health_all_up", ap_health_bits() == 15u && shim_called(2) == 0);
    shim_file_put("/sys/class/net/wlan0/operstate", "down\n");
    shim_file_del("/tmp_bt/wifisync/wpa.pid");
    chk("health_down_no_wpa", ap_health_bits() == (1u | 4u | 16u));
    shim_file_del("/sys/class/net/wlan0/operstate");
    shim_file_put("/proc/modules", "cfg80211 1 0 - Live 0x0\n");
    chk("health_nothing", ap_health_bits() == 0u);
}

/* ---- ON while the worker of the previous ON is still alive ------------ */
static void t_on_worker_alive(void) {
    fresh();
    WS_STATE->worker_running = 1;                 /* OFF gave up waiting for it */
    ws_on(1);
    chk("on_refused_while_old_worker_alive", shim_log_has("on_refused_worker") &&
                                             shim_called(281) == 0 && g_sh.clones == 0u &&
                                             WS_STATE->worker_running == 1u);
}

int shim_run_all(void) {
    t_run_ap();
    t_sock_send();
    t_worker_pauses();
    t_off_wait();
    t_health();
    t_on_worker_alive();
    printf("checks=%d failures=%d\n", g_checks, g_fail);
    return g_fail;
}
