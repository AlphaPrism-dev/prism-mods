/* kpguard3: RAM-only "remote keypad" v3 for PC Remote on ILCE-6400 FW 2.00 (8.2.5.7). Emulator-built.
 *
 *   kpguard3 status    report the three patch sites; no writes
 *   kpguard3 install   stock -> v3 (all im.elf threads stopped, original bytes verified, read back,
 *                      rolled back on any error)
 *   kpguard3 remove    v3 -> stock, byte for byte (same protocol)
 *
 * Target: the single process whose comm is "im.elf"; libInfraRemote.so (sha256 5e4685fb...662b) is mapped
 * there once USB has been connected in PC Remote mode, at an ASLR base read from /proc/PID/maps.
 *
 * Patch sites (file offsets in libInfraRemote.so), all in private copy-on-write text pages of im.elf:
 *   1. CtrlCode2InputKey body 0xb522 (274 B): stock lookup (unicorn-proven identical for every other code)
 *      + keypad dispatcher for 0xD2F1-0xD2FD that posts the body input to InfraInput itself
 *      + adv_hook. No heap table, no tbh edit: nothing to re-arm after a USB reconnect.
 *   2. MakeSupportedCodeList 0xd23e (4 B): the control list is allocated with NKP more zeroed slots.
 *   3. MakeSupportedCodeList 0xd28c (4 B): blx memcpy -> bl adv_hook (memcpy, then append the codes).
 * Writes happen only while no thread executes in, or returns into, the body or MakeSupportedCodeList
 * (pc, lr and a 4 KiB scan of each thread's live stack). Nothing is written to a file, Backup or NAND.
 *
 * Freestanding (raw EABI syscalls), static, no libc. Build: build_wsl.sh.
 */
#include <stdint.h>
#include "kp3_patch.h"

#define SYS_exit 1
#define SYS_read 3
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_ptrace 26
#define SYS_wait4 114
#define SYS_llseek 140
#define SYS_getdents64 217
#define PT_PEEK 1
#define PT_POKE 4
#define PT_GETREGS 12
#define PT_ATTACH 16
#define PT_DETACH 17
#define WALL 0x40000000

static long sc(long n, long a, long b, long c, long d, long e) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d, r4 __asm__("r4") = e, r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7) : "memory");
    return r0;
}
#define sys3(n, a, b, c) sc(n, (long)(a), (long)(b), (long)(c), 0, 0)

/* ---------------------------------------------------------------- output */
static char obuf[4096];
static unsigned olen;
static void flush(void) { if (olen) sys3(SYS_write, 1, obuf, olen); olen = 0; }
static void puts_(const char *s) { while (*s) { if (olen == sizeof(obuf)) flush(); obuf[olen++] = *s++; } }
static void hex(uint32_t v) {
    char b[11] = "0x"; for (int i = 0; i < 8; i++) { uint32_t d = (v >> (28 - 4 * i)) & 15; b[2 + i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[10] = 0; puts_(b);
}
static void dec(long v) {
    char b[16]; int i = 15; b[i] = 0; int neg = v < 0; unsigned long u = neg ? -v : v;
    do { b[--i] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) b[--i] = '-';
    puts_(b + i);
}
static void nl(void) { puts_("\n"); }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void mcpy(void *d, const void *s, unsigned n) { uint8_t *x = d; const uint8_t *y = s; while (n--) *x++ = *y++; }
static int mcmp(const void *a, const void *b, unsigned n) { const uint8_t *x = a, *y = b; while (n--) if (*x++ != *y++) return 1; return 0; }

/* ---------------------------------------------------------------- target discovery */
static char path[64];
static void mkpath(const char *a, long pid, const char *leaf) {
    unsigned i = 0; while (*a) path[i++] = *a++;
    char b[16]; int j = 15; b[j] = 0; do { b[--j] = (char)('0' + pid % 10); pid /= 10; } while (pid);
    for (char *p = b + j; *p;) path[i++] = *p++;
    path[i++] = '/'; while (*leaf) path[i++] = *leaf++; path[i] = 0;
}
static uint8_t dents[4096];
static long pid;
static long find_im(void) {
    int fd = sys3(SYS_open, "/proc", 0x4000 /* O_DIRECTORY */, 0), n;
    long found = 0, count = 0;
    if (fd < 0) return -1;
    while ((n = sys3(SYS_getdents64, fd, dents, sizeof(dents))) > 0)
        for (int off = 0; off < n;) {
            uint16_t rl = *(uint16_t *)(dents + off + 16);
            const char *name = (const char *)dents + off + 19;
            long v = 0; int ok = *name != 0;
            for (const char *p = name; *p; p++) { if (*p < '0' || *p > '9') { ok = 0; break; } v = v * 10 + (*p - '0'); }
            if (ok) {
                char comm[32]; mkpath("/proc/", v, "comm");
                int cf = sys3(SYS_open, path, 0, 0);
                if (cf >= 0) {
                    int k = sys3(SYS_read, cf, comm, 31); sys3(SYS_close, cf, 0, 0);
                    if (k > 0) { comm[k] = 0; if (streq(comm, "im.elf\n")) { found = v; count++; } }
                }
            }
            off += rl;
        }
    sys3(SYS_close, fd, 0, 0);
    return count == 1 ? found : -count - 2;
}

static char maps[160 * 1024];
static int read_maps(void) {
    mkpath("/proc/", pid, "maps");
    int fd = sys3(SYS_open, path, 0, 0), n, len = 0;
    if (fd < 0) return -1;
    while ((n = sys3(SYS_read, fd, maps + len, sizeof(maps) - 1 - len)) > 0) len += n;
    sys3(SYS_close, fd, 0, 0);
    maps[len] = 0;
    return len;
}
static uint32_t phex(const char **p) { uint32_t v = 0; for (;; (*p)++) { char c = **p; if (c >= '0' && c <= '9') v = v * 16 + (c - '0'); else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10); else break; } return v; }

/* Each maps line: lo-hi perms off dev inode [path] */
struct region { uint32_t lo, hi; };
static struct region rw[256];
static unsigned rw_n;
static uint32_t lib_base(void) {
    uint32_t base = 0;
    rw_n = 0;
    for (const char *line = maps; *line;) {
        const char *e = line; while (*e && *e != '\n') e++;
        const char *p = line;
        uint32_t lo = phex(&p); p++; uint32_t hi = phex(&p); p++;
        char perm[5]; mcpy(perm, p, 4); perm[4] = 0; p += 5;
        uint32_t off = phex(&p);
        /* path = last field */
        const char *q = e; while (q > line && q[-1] != ' ') q--;
        unsigned plen = (unsigned)(e - q);
        if (!off && perm[0] == 'r' && perm[2] == 'x' && plen >= 18 && !mcmp(e - 18, "/libInfraRemote.so", 18)) base = lo;
        if (perm[0] == 'r' && perm[1] == 'w' && perm[3] == 'p' && rw_n < 256 &&
            (plen == 0 || (q[0] == '[' && q[1] == 'h'))) { rw[rw_n].lo = lo; rw[rw_n].hi = hi; rw_n++; }
        line = *e ? e + 1 : e;
    }
    return base;
}

/* ---------------------------------------------------------------- ptrace freeze (mlv2 guard protocol) */
static long tids[512];
static unsigned ntid, nattached;
static int list_tasks(long *out, unsigned *cnt) {
    mkpath("/proc/", pid, "task");
    int fd = sys3(SYS_open, path, 0x4000, 0), n; unsigned c = 0;
    if (fd < 0) return -90;
    while ((n = sys3(SYS_getdents64, fd, dents, sizeof(dents))) > 0)
        for (int off = 0; off < n;) {
            uint16_t rl = *(uint16_t *)(dents + off + 16);
            const char *name = (const char *)dents + off + 19; long v = 0; int ok = *name != 0;
            for (const char *p = name; *p; p++) { if (*p < '0' || *p > '9') { ok = 0; break; } v = v * 10 + (*p - '0'); }
            if (ok) { if (c >= 512) { sys3(SYS_close, fd, 0, 0); return -91; } out[c++] = v; }
            off += rl;
        }
    sys3(SYS_close, fd, 0, 0);
    *cnt = c;
    return 0;
}
static int resume(void) {
    int r = 0;
    while (nattached) { nattached--; if (sys3(SYS_ptrace, PT_DETACH, tids[nattached], 0)) r = -92; }
    puts_("RESUME result="); dec(r); nl();
    return r;
}
static int attach_one(long t) {
    int st;
    if (sys3(SYS_ptrace, PT_ATTACH, t, 0)) return -93;
    tids[nattached++] = t;
    if (sc(SYS_wait4, t, (long)&st, WALL, 0, 0) != t || (st & 0xff) != 0x7f) return -94;
    return 0;
}
/* Main thread first (needed for /proc/PID/mem), then every other thread. */
static int freeze(int all) {
    long list[512]; unsigned n = 0, n2 = 0;
    nattached = 0;
    int err = attach_one(pid);
    if (err) { resume(); return err; }
    if (!all) return 0;
    err = list_tasks(list, &n);
    if (err) { resume(); return err; }
    for (unsigned i = 0; i < n; i++) if (list[i] != pid && (err = attach_one(list[i]))) { resume(); return err; }
    long after[512];
    err = list_tasks(after, &n2);
    if (err || n2 != n) { resume(); return err ? err : -95; }
    ntid = n;
    puts_("FREEZE threads="); dec(n); nl();
    return 0;
}

/* ---------------------------------------------------------------- memory */
static int memfd = -1;
static int rd(uint32_t a, void *buf, uint32_t n) {
    long long res;
    if (sc(SYS_llseek, memfd, 0, (long)a, (long)&res, 0)) return -1;
    return sys3(SYS_read, memfd, buf, n) == (long)n ? 0 : -1;
}
static int peek(uint32_t a, uint32_t *w) { return sc(SYS_ptrace, PT_PEEK, pid, a, (long)w, 0) ? -1 : 0; }
static int poke_bytes(uint32_t a, const uint8_t *src, uint32_t n) {
    for (uint32_t done = 0; done < n;) {
        uint32_t wa = (a + done) & ~3u, w;
        if (peek(wa, &w)) return -1;
        uint8_t *wb = (uint8_t *)&w;
        for (uint32_t k = (a + done) - wa; k < 4 && done < n; k++, done++) wb[k] = src[done];
        if (sc(SYS_ptrace, PT_POKE, pid, wa, w, 0)) return -1;
    }
    return 0;
}


/* ---------------------------------------------------------------- sites */
struct site { uint32_t off, len; const uint8_t *stock, *new_; const char *name; };
static const struct site SITES[3] = {
    {C2K_AT, C2K_SIZE, C2K_STOCK, C2K_NEW, "ctrl2key"},
    {ALLOC_AT, 4, ALLOC_STOCK, ALLOC_NEW, "alloc"},
    {HOOK_AT, 4, HOOK_STOCK, HOOK_NEW, "hook"},
};
enum { ST_STOCK, ST_V3, ST_OTHER };
static uint8_t cur[C2K_SIZE];
static int site_state(uint32_t base, unsigned i) {
    if (rd(base + SITES[i].off, cur, SITES[i].len)) return -70;
    return !mcmp(cur, SITES[i].stock, SITES[i].len) ? ST_STOCK : !mcmp(cur, SITES[i].new_, SITES[i].len) ? ST_V3 : ST_OTHER;
}
static const char *stname(int s) { return s == ST_STOCK ? "stock" : s == ST_V3 ? "v3" : "UNKNOWN"; }
static int text_state(uint32_t base) {
    int all = -1;
    uint8_t tbh[sizeof(TBH_STOCK)];
    if (rd(base + 0xb8f2, tbh, sizeof(tbh))) return -70;
    int tbh_ok = !mcmp(tbh, TBH_STOCK, sizeof(tbh));
    puts_("TEXT");
    for (unsigned i = 0; i < 3; i++) {
        int s = site_state(base, i);
        if (s < 0) return s;
        puts_(" "); puts_(SITES[i].name); puts_("="); puts_(stname(s));
        all = all < 0 ? s : all == s ? all : ST_OTHER;
    }
    puts_(" tbh="); puts_(tbh_ok ? "stock" : "MODIFIED"); nl();
    return tbh_ok ? all : ST_OTHER;
}

/* Busy if any thread's pc or lr is in a guarded range, or a thumb return address into one sits in the
 * top 4 KiB of its live stack. */
static int guarded(uint32_t base, uint32_t a) {
    return (a >= base + C2K_AT && a < base + C2K_AT + C2K_SIZE) || (a >= base + MSCL_LO && a < base + MSCL_HI);
}
static uint32_t stk[1024];
static int threads_clear(uint32_t base) {
    long list[512]; unsigned n = 0;
    if (list_tasks(list, &n)) return -17;
    for (unsigned i = 0; i < n; i++) {
        uint32_t regs[18];
        if (sc(SYS_ptrace, PT_GETREGS, list[i], 0, (long)regs, 0)) return -17;
        uint32_t pc = regs[15] & ~1u, lr = regs[14], sp = regs[13];
        int busy = (guarded(base, pc) && pc != base + C2K_AT) || ((lr & 1) && guarded(base, lr & ~1u));
        for (unsigned k = 0; !busy && k < 1024; k += 64) {     /* 256-byte steps: stop at the stack end */
            if (rd(sp + 4 * k, stk + k, 256)) break;
            for (unsigned j = k; j < k + 64; j++) if ((stk[j] & 1) && guarded(base, stk[j] & ~1u)) { busy = 1; break; }
        }
        if (busy) { puts_("BUSY tid="); dec(list[i]); puts_(" pc="); hex(pc); puts_(" lr="); hex(lr); nl(); return -17; }
    }
    return 0;
}

static int write_sites(uint32_t base, int to_v3) {
    /* install: body first (the hook target must exist before anything calls it), then alloc, then hook;
     * remove: the reverse. Each site is read back. */
    for (unsigned k = 0; k < 3; k++) {
        unsigned i = to_v3 ? k : 2 - k;
        const uint8_t *want = to_v3 ? SITES[i].new_ : SITES[i].stock;
        uint8_t back[C2K_SIZE];
        if (poke_bytes(base + SITES[i].off, want, SITES[i].len)) return -60 - (int)i;
        if (rd(base + SITES[i].off, back, SITES[i].len) || mcmp(back, want, SITES[i].len)) return -63 - (int)i;
    }
    return 0;
}

int main(int argc, char **argv) {
    int mode = argc < 2 ? -1 : streq(argv[1], "status") ? 0 : streq(argv[1], "install") ? 1 : streq(argv[1], "remove") ? 2 : -1;
    if (mode < 0) { puts_("usage: kpguard3 status|install|remove\n"); flush(); return 2; }
    pid = find_im();
    if (pid <= 0) { puts_("NO_TARGET "); dec(pid); nl(); flush(); return 3; }
    if (read_maps() <= 0) { puts_("NO_MAPS\n"); flush(); return 3; }
    uint32_t base = lib_base();
    puts_("TARGET pid="); dec(pid); puts_(" libInfraRemote.so base="); hex(base); nl();
    if (!base) { puts_("NOT_MAPPED (USB not connected in PC Remote mode)\n"); flush(); return 4; }
    int err = freeze(0);
    if (err) { puts_("ATTACH_FAIL "); dec(err); nl(); flush(); return 5; }
    mkpath("/proc/", pid, "mem");
    memfd = sys3(SYS_open, path, 0, 0);
    int ts = memfd < 0 ? -72 : text_state(base);
    resume();
    if (memfd >= 0) sys3(SYS_close, memfd, 0, 0);
    memfd = -1;
    if (mode == 0) { puts_("STATE "); puts_(ts == ST_V3 ? "keypad-v3" : ts == ST_STOCK ? "stock" : "mixed/unknown"); nl(); flush(); return 0; }
    if (ts != ST_STOCK && ts != ST_V3) { puts_("REFUSE unknown bytes\n"); flush(); return 6; }
    int to_v3 = mode == 1;
    if (to_v3 && ts == ST_V3) { puts_("ALREADY keypad-v3\n"); flush(); return 0; }
    if (!to_v3 && ts == ST_STOCK) { puts_("ALREADY stock\n"); flush(); return 0; }
    for (int attempt = 0; attempt < 8; attempt++) {
        err = freeze(1);
        if (err) { puts_("FREEZE_FAIL "); dec(err); nl(); continue; }
        mkpath("/proc/", pid, "mem");
        memfd = sys3(SYS_open, path, 0, 0);
        err = memfd < 0 ? -72 : threads_clear(base);
        if (!err) {
            static uint8_t sv[3][C2K_SIZE];
            int s = 0;
            for (unsigned i = 0; i < 3; i++) s |= rd(base + SITES[i].off, sv[i], SITES[i].len);
            /* re-verify under the freeze: every site must still hold the expected original bytes */
            for (unsigned i = 0; !s && i < 3; i++) if (mcmp(sv[i], to_v3 ? SITES[i].stock : SITES[i].new_, SITES[i].len)) s = -1;
            err = s ? -73 : write_sites(base, to_v3);
            if (err && !s) {
                int rb = 0;
                for (int i = 2; i >= 0; i--) rb |= poke_bytes(base + SITES[i].off, sv[i], SITES[i].len);
                puts_("ROLLBACK "); puts_(rb ? "FAILED" : "ok"); nl();
            }
        }
        if (memfd >= 0) sys3(SYS_close, memfd, 0, 0);
        memfd = -1;
        resume();
        if (err != -17) break;
    }
    puts_(err ? "FAIL " : (to_v3 ? "INSTALLED keypad-v3" : "REMOVED keypad-v3"));
    if (err) dec(err);
    nl();
    flush();
    return err ? 8 : 0;
}
