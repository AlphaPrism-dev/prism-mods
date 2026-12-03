/* kpguard: RAM-only "remote keypad" patch for PC Remote on ILCE-6400 FW 2.00 (8.2.5.7).
 *
 *   kpguard status    report the state of the three patch sites; no writes
 *   kpguard install   stock -> keypad (all im.elf threads stopped, read back, rolled back on error)
 *   kpguard remove    keypad -> stock (same protocol); text and heap restored byte for byte
 *
 * Target: the single process whose comm is "im.elf"; libInfraRemote.so is mapped there only while
 * USB is connected in PC Remote mode, at an ASLR-chosen base read from /proc/PID/maps.
 *
 * Patch sites (file offsets inside libInfraRemote.so, sha256 5e4685fb...662b):
 *   1. CtrlCode2InputKey body 0xb522: replaced in place by a table lookup (kp_patch.h C2K_NEW,
 *      unicorn-proven identical for every stock code) that also maps the new codes 0xD2F1-0xD2FA.
 *   2. actionControlDevice tbh table 0xb8f6: the halfword of each new index changes from the no-op
 *      handler 0xbc76 to 0xbbfc (value 1 = press then release in the same call, nothing else).
 *   3. The PhyKeyConfig(0x1A) heap copy that SendEvtToInput reads (InfraRemoteUsb +4/+8):
 *      nine {idx, phys} entries become {new index, body key}. Indices 0x1A-0x1F do not exist in the
 *      stock table (they take the slots of idx 0x2F-0x34, which nothing sends), so after a USB
 *      reconnect (fresh stock heap copy, text still patched) those codes send nothing; run
 *      install again to re-arm. 0x13/0x15/0x26 have no viewUnified2 subscriber when stale.
 * Nothing is written to a file, to Backup or to NAND. The heap copy is freed at USB disconnect,
 * the text pages are private copy-on-write pages of this one process: a reboot leaves no trace.
 *
 * Freestanding (raw EABI syscalls), static, no libc. Build: see build.sh.
 */
#include <stdint.h>
#include "kp_patch.h"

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

/* Find the PhyKeyConfig(0x1A) copy: 46 entries {idx, phys}, idx 1..0x19 then 0x20..0x34, and the
 * InfraRemoteUsb fields {table, count} pointing at it. Only present pages are read (pagemap). */
static uint8_t page[4096];
static uint32_t cand[8];
static unsigned ncand;
static int pagemap_fd = -1;
static int present(uint32_t a) {
    long long res; uint32_t e[2];
    if (sc(SYS_llseek, pagemap_fd, 0, (long)((a >> 12) * 8), (long)&res, 0)) return 0;
    if (sys3(SYS_read, pagemap_fd, e, 8) != 8) return 0;
    return (e[1] >> 31) & 1;
}
/* Every slot holds either its stock {idx, 0x1A0000idx} or, for our slots, our {idx, phys}. */
static int table_at(const uint32_t *w) {
    for (unsigned k = 0; k < TBL_COUNT; k++) {
        uint32_t idx = w[2 * k], ph = w[2 * k + 1];
        uint32_t want = k < 25 ? k + 1 : k + 7;
        if (idx == want && ph == 0x1A000000u + want) continue;
        int ours = 0;
        for (unsigned m = 0; m < NKEYS; m++) if (KEYS[m].slot == k && KEYS[m].idx == idx && KEYS[m].phys == ph) ours = 1;
        if (!ours) return 0;
    }
    return 1;
}
static uint32_t owner_at;
static int find_table(uint32_t *table) {
    static uint32_t buf[2048 + TBL_COUNT * 2];
    ncand = 0; owner_at = 0;
    mkpath("/proc/", pid, "pagemap");
    pagemap_fd = sys3(SYS_open, path, 0, 0);
    if (pagemap_fd < 0) return -80;
    for (int pass = 0; pass < 2; pass++)
        for (unsigned r = 0; r < rw_n; r++)
            for (uint32_t a = rw[r].lo; a < rw[r].hi; a += 4096) {
                if (!present(a) || rd(a, page, 4096)) continue;
                const uint32_t *w = (const uint32_t *)page;
                if (pass == 0) {
                    /* entries may straddle the page end: read the tail too when a start matches */
                    for (unsigned i = 0; i < 1024; i += 2)
                        if (w[i] == 1 && w[i + 1] == 0x1A000001u && ncand < 8) {
                            if (rd(a + i * 4, buf, TBL_COUNT * 8) == 0 && table_at(buf)) cand[ncand++] = a + i * 4;
                        }
                } else {
                    for (unsigned i = 0; i + 1 < 1024; i++)
                        for (unsigned c = 0; c < ncand; c++)
                            if (w[i] == cand[c] && w[i + 1] == TBL_COUNT) {
                                puts_("OWNER table="); hex(cand[c]); puts_(" fields_at="); hex(a + i * 4 - 4); nl();
                                if (owner_at) owner_at = 0xFFFFFFFFu; else { owner_at = a + i * 4 - 4; *table = cand[c]; }
                            }
                }
            }
    sys3(SYS_close, pagemap_fd, 0, 0);
    puts_("TABLE candidates="); dec(ncand); nl();
    if (!owner_at) return -81;
    if (owner_at == 0xFFFFFFFFu) return -82;   /* ambiguous: refuse */
    return 0;
}

/* ---------------------------------------------------------------- sites */
enum { ST_STOCK, ST_KEYPAD, ST_OTHER };
static uint8_t cur_fn[C2K_SIZE], cur_tbh[TBH_SIZE], cur_op[4];
static uint8_t want_tbh[TBH_SIZE];
static void build_tbh(void) {
    mcpy(want_tbh, TBH_STOCK, TBH_SIZE);
    for (unsigned m = 0; m < NKEYS; m++) { unsigned o = 2 * (KEYS[m].idx - 1); want_tbh[o] = TBH_CLICK & 0xff; want_tbh[o + 1] = TBH_CLICK >> 8; }
}
static int text_state(uint32_t base) {
    if (rd(base + TBH_OP_AT, cur_op, 4) || rd(base + C2K_AT, cur_fn, C2K_SIZE) || rd(base + TBH_AT, cur_tbh, TBH_SIZE)) return -70;
    if (mcmp(cur_op, TBH_OP, 4)) return ST_OTHER;
    int fs = !mcmp(cur_fn, C2K_STOCK, C2K_SIZE) ? ST_STOCK :
             (!mcmp(cur_fn, C2K_NEW, C2K_NEW_SIZE) && !mcmp(cur_fn + C2K_NEW_SIZE, C2K_STOCK + C2K_NEW_SIZE, C2K_SIZE - C2K_NEW_SIZE)) ? ST_KEYPAD : ST_OTHER;
    int ts = !mcmp(cur_tbh, TBH_STOCK, TBH_SIZE) ? ST_STOCK : !mcmp(cur_tbh, want_tbh, TBH_SIZE) ? ST_KEYPAD : ST_OTHER;
    puts_("TEXT ctrl2key="); puts_(fs == ST_STOCK ? "stock" : fs == ST_KEYPAD ? "keypad" : "UNKNOWN");
    puts_(" tbh="); puts_(ts == ST_STOCK ? "stock" : ts == ST_KEYPAD ? "keypad" : "UNKNOWN"); nl();
    return fs == ts ? fs : ST_OTHER;
}
static int heap_state(uint32_t table) {
    uint32_t w[TBL_COUNT * 2];
    if (rd(table, w, sizeof(w))) return -71;
    int stock = 1, keypad = 1;
    for (unsigned m = 0; m < NKEYS; m++) {
        uint32_t id = w[2 * KEYS[m].slot], ph = w[2 * KEYS[m].slot + 1];
        if (id != KEYS[m].stock_idx || ph != KEYS[m].stock_phys) stock = 0;
        if (id != KEYS[m].idx || ph != KEYS[m].phys) keypad = 0;
        puts_("  slot "); dec(KEYS[m].slot); puts_(" idx "); hex(id); puts_(" phys "); hex(ph); puts_(" "); puts_(KEYS[m].name); nl();
    }
    puts_("HEAP "); puts_(stock ? "stock" : keypad ? "keypad" : "MIXED"); nl();
    return stock ? ST_STOCK : keypad ? ST_KEYPAD : ST_OTHER;
}
/* Refuse while any thread is stopped inside the rewritten function (its first instruction is fine). */
static int pcs_clear(uint32_t base) {
    long list[512]; unsigned n = 0;
    if (list_tasks(list, &n)) return -17;
    for (unsigned i = 0; i < n; i++) {
        uint32_t regs[18];
        if (sc(SYS_ptrace, PT_GETREGS, list[i], 0, (long)regs, 0)) return -17;
        uint32_t pc = regs[15] & ~1u;
        if (pc > base + C2K_AT && pc < base + C2K_AT + C2K_SIZE) { puts_("BUSY tid="); dec(list[i]); puts_(" pc="); hex(pc); nl(); return -17; }
    }
    return 0;
}

static int write_all(uint32_t base, uint32_t table, int to_keypad) {
    uint32_t w[TBL_COUNT * 2];
    const uint8_t *fn = to_keypad ? C2K_NEW : C2K_STOCK;
    unsigned fnlen = to_keypad ? C2K_NEW_SIZE : C2K_SIZE;
    const uint8_t *tb = to_keypad ? want_tbh : TBH_STOCK;
    int err = 0;
    if (table) {
        if (rd(table, w, sizeof(w))) return -71;
        for (unsigned m = 0; m < NKEYS; m++) {
            w[2 * KEYS[m].slot] = to_keypad ? KEYS[m].idx : KEYS[m].stock_idx;
            w[2 * KEYS[m].slot + 1] = to_keypad ? KEYS[m].phys : KEYS[m].stock_phys;
        }
        if (poke_bytes(table, (const uint8_t *)w, sizeof(w))) err = -60;
    }
    /* Order: heap first, then the dispatch table, then the code map; each read back. */
    if (!err && poke_bytes(base + TBH_AT, tb, TBH_SIZE)) err = -61;
    if (!err && poke_bytes(base + C2K_AT, fn, fnlen)) err = -62;
    uint8_t back[C2K_SIZE];
    if (!err && (rd(base + TBH_AT, back, TBH_SIZE) || mcmp(back, tb, TBH_SIZE))) err = -63;
    if (!err && (rd(base + C2K_AT, back, fnlen) || mcmp(back, fn, fnlen))) err = -64;
    uint32_t wb[TBL_COUNT * 2];
    if (!err && table && (rd(table, wb, sizeof(wb)) || mcmp(wb, w, sizeof(w)))) err = -65;
    return err;
}

int main(int argc, char **argv) {
    int mode = argc < 2 ? -1 : streq(argv[1], "status") ? 0 : streq(argv[1], "install") ? 1 : streq(argv[1], "remove") ? 2 : -1;
    if (mode < 0) { puts_("usage: kpguard status|install|remove\n"); flush(); return 2; }
    build_tbh();
    pid = find_im();
    if (pid <= 0) { puts_("NO_TARGET "); dec(pid); nl(); flush(); return 3; }
    if (read_maps() <= 0) { puts_("NO_MAPS\n"); flush(); return 3; }
    uint32_t base = lib_base();
    puts_("TARGET pid="); dec(pid); puts_(" libInfraRemote.so base="); hex(base); puts_(" rw_regions="); dec(rw_n); nl();
    if (!base) { puts_("NOT_MAPPED (USB not connected in PC Remote mode)\n"); flush(); return 4; }
    int err = freeze(0);                          /* main thread only: scan while the camera runs */
    if (err) { puts_("ATTACH_FAIL "); dec(err); nl(); flush(); return 5; }
    mkpath("/proc/", pid, "mem");
    memfd = sys3(SYS_open, path, 0, 0);
    uint32_t table = 0;
    int ts = memfd < 0 ? -72 : text_state(base);
    int terr = memfd < 0 ? -72 : find_table(&table);
    int hs = terr ? -1 : heap_state(table);
    puts_("TABLE "); if (terr) { puts_("not found "); dec(terr); } else { puts_("at "); hex(table); puts_(" owner fields at "); hex(owner_at); } nl();
    resume();
    if (memfd >= 0) sys3(SYS_close, memfd, 0, 0);
    memfd = -1;
    int rc = 0;
    if (mode == 0) { puts_("STATE "); puts_(ts == ST_KEYPAD && hs == ST_KEYPAD ? "keypad" : ts == ST_STOCK && (hs == ST_STOCK || terr) ? "stock" : "mixed/unknown"); nl(); flush(); return 0; }
    if (ts == ST_OTHER || ts < 0 || (!terr && hs == ST_OTHER)) { puts_("REFUSE unknown bytes\n"); flush(); return 6; }
    if (mode == 1 && terr) { puts_("REFUSE no unique key table\n"); flush(); return 7; }
    int to_keypad = mode == 1;
    if (to_keypad && ts == ST_KEYPAD && hs == ST_KEYPAD) { puts_("ALREADY keypad\n"); flush(); return 0; }
    if (!to_keypad && ts == ST_STOCK && (terr || hs == ST_STOCK)) { puts_("ALREADY stock\n"); flush(); return 0; }
    /* Short write phase with every thread stopped. */
    for (int attempt = 0; attempt < 5; attempt++) {
        err = freeze(1);
        if (err) { puts_("FREEZE_FAIL "); dec(err); nl(); continue; }
        mkpath("/proc/", pid, "mem");
        memfd = sys3(SYS_open, path, 0, 0);
        err = memfd < 0 ? -72 : pcs_clear(base);
        if (!err) {
            /* snapshot originals for rollback */
            static uint8_t sv_fn[C2K_SIZE], sv_tbh[TBH_SIZE]; static uint32_t sv_tbl[TBL_COUNT * 2];
            int s = rd(base + C2K_AT, sv_fn, C2K_SIZE) | rd(base + TBH_AT, sv_tbh, TBH_SIZE) |
                    (terr ? 0 : rd(table, sv_tbl, sizeof(sv_tbl)));
            err = s ? -73 : write_all(base, terr ? 0 : table, to_keypad);
            if (err && !s) {
                int rb = poke_bytes(base + C2K_AT, sv_fn, C2K_SIZE) | poke_bytes(base + TBH_AT, sv_tbh, TBH_SIZE) |
                         (terr ? 0 : poke_bytes(table, (uint8_t *)sv_tbl, sizeof(sv_tbl)));
                puts_("ROLLBACK "); puts_(rb ? "FAILED" : "ok"); nl();
            }
        }
        if (memfd >= 0) sys3(SYS_close, memfd, 0, 0);
        memfd = -1;
        resume();
        if (err != -17) break;
    }
    puts_(err ? "FAIL " : (to_keypad ? "INSTALLED keypad" : "REMOVED keypad"));
    if (err) dec(err);
    nl();
    rc = err ? 8 : 0;
    flush();
    return rc;
}
