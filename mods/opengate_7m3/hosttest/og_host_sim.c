/* Host simulator for mods/opengate_7m3/opengate_7m3.c (built with -DOG_HOST_SIM=1; never packaged).
 *
 * The mod's syscalls and av-cam stores land here instead of the kernel:
 *   /dev/mem        a malloc'd image of physical memory [pa0, pa0 + len) (av-cam.bin at PA 0x035C6000 plus the
 *                   boot-built rows the test seeds); mmap2 returns a pointer into it, so MAP_SHARED semantics hold;
 *                   read()/pread()/pwrite() on it are counted as violations.
 *   /proc/self/maps one line for a malloc'd libmpr.so image (optional).
 *   log file        an in-memory buffer.
 *   mmap.debug      a test-set string.
 * og_sim_store() performs (and records) every av-cam store: address, width, alignment, inside a live mapping.
 * mmap2 accepts PROT_READ|PROT_WRITE (writer) and PROT_READ (Probe); every PROT_READ mapping is counted
 * (mmaps_ro) and a store that lands in one is counted as stores_ro (the Probe must keep it at 0).
 * Fault injection: fail the n-th mmap2, corrupt the store at one PA, refuse mprotect, and a foreign write (another
 * agent changing av-cam RAM) performed just before the n-th mmap2 returns.
 * Driven from Python with ctypes (tests/test_opengate_7m3_mod.py). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t og_sim_bss[1024] __attribute__((aligned(8)));

static uint8_t *mem;
static uint32_t mem_pa0, mem_len;
static uint8_t *mpr;
static size_t mpr_len;
static char maps_txt[256];
static char logbuf[1 << 20];
static size_t loglen;
static char mmdbg[8] = "0\n";

#define MAXLIVE 8
static uint8_t *live[MAXLIVE];
static long live_prot[MAXLIVE];

struct og_sim_stats {
    int32_t open_devmem, open_flags, read_devmem, mmaps, munmaps, max_live, bad_munmap, mmap_refused;
    int32_t stores, stores_w1, stores_w2, stores_w4, unaligned, outside_map, mprotects, max_live_now;
    int32_t mmaps_ro, mmaps_rw, stores_ro;
};
static struct og_sim_stats st;

#define MAXREC 4096
static uint32_t rec_pa[MAXREC];
static uint8_t rec_w[MAXREC];
static int32_t nrec;

static int32_t fail_mmap_at = -1;          /* 1-based index of the mmap2 call to fail */
static uint32_t corrupt_pa = 0xffffffffu;  /* the first store to this PA stores value ^ 0xff */
static int32_t corrupt_count;
static int32_t fail_mprotect;
static int32_t poke_mmap_at = -1;          /* 1-based index of the mmap2 call before which poke_* is written */
static uint32_t poke_pa;
static uint8_t poke_buf[8];
static uint32_t poke_len;

enum { FD_DEVMEM = 3, FD_MAPS = 4, FD_LOG = 5, FD_MMDBG = 6 };
static size_t maps_pos, mmdbg_pos;

uint8_t *og_sim_mem_alloc(uint32_t pa0, uint32_t len) {
    free(mem);
    mem = calloc(1, len);
    mem_pa0 = pa0;
    mem_len = len;
    return mem;
}

uint8_t *og_sim_mpr_alloc(size_t len) {
    free(mpr);
    mpr = NULL;
    mpr_len = 0;
    maps_txt[0] = 0;
    if (!len) return NULL;
    /* page-aligned so mprotect-style rounding stays inside the image */
    if (posix_memalign((void **)&mpr, 4096, len)) return NULL;
    memset(mpr, 0, len);
    mpr_len = len;
    snprintf(maps_txt, sizeof maps_txt,
             "%lx-%lx r-xp 00000000 fc:0f 26739      /usr/lib/libmpr.so\n"
             "%lx-%lx rw-p 00bc9000 fc:0f 26739      /usr/lib/libmpr.so\n",
             (unsigned long)(uintptr_t)mpr, (unsigned long)((uintptr_t)mpr + len),
             (unsigned long)((uintptr_t)mpr + len + 0x7000), (unsigned long)((uintptr_t)mpr + len + 0x2e000));
    return mpr;
}

void og_sim_reset(int clear_bss) {
    memset(&st, 0, sizeof st);
    memset(live, 0, sizeof live);
    nrec = 0;
    loglen = 0;
    logbuf[0] = 0;
    fail_mmap_at = -1;
    corrupt_pa = 0xffffffffu;
    corrupt_count = 0;
    fail_mprotect = 0;
    poke_mmap_at = -1;
    poke_len = 0;
    strcpy(mmdbg, "0\n");
    if (clear_bss) memset(og_sim_bss, 0, sizeof og_sim_bss);
}

void og_sim_set_cfg(int mode, int guard_off, int dfelog_sel, int pal_allow, int rcfit) {
    og_sim_bss[4] = (uint8_t)mode;
    og_sim_bss[5] = (uint8_t)guard_off;
    og_sim_bss[6] = (uint8_t)dfelog_sel;   /* DFE_OFF 0, DFE_EVERY 1, DFE_MODECHG 2 */
    og_sim_bss[7] = (uint8_t)pal_allow;    /* v27 = v24 layout: PAL B is cfg[3] (v25/v26 cfg[4]) */
    og_sim_bss[8] = (uint8_t)rcfit;        /* v21 RC fit: 0 Auto, 1 Stock 16:9; v27 cfg[4] (v25/v26 cfg[5]) */
    og_sim_bss[9] = 0;                     /* spare (v25/v26 RC fit) */
}

void og_sim_fail_mmap_at(int32_t n) { fail_mmap_at = n; }
void og_sim_corrupt_store(uint32_t pa) { corrupt_pa = pa; }
void og_sim_fail_mprotect(int32_t on) { fail_mprotect = on; }
void og_sim_poke_at_mmap(int32_t n, uint32_t pa, const uint8_t *data, uint32_t len) {
    poke_mmap_at = n;
    poke_pa = pa;
    poke_len = len > sizeof poke_buf ? (uint32_t)sizeof poke_buf : len;
    memcpy(poke_buf, data, poke_len);
}
void og_sim_set_mmdbg(const char *s) { snprintf(mmdbg, sizeof mmdbg, "%s", s); }
const char *og_sim_log(void) { logbuf[loglen] = 0; return logbuf; }
const struct og_sim_stats *og_sim_stats(void) { return &st; }
int32_t og_sim_nrec(void) { return nrec; }
uint32_t og_sim_rec_pa(int32_t i) { return rec_pa[i]; }
uint8_t og_sim_rec_w(int32_t i) { return rec_w[i]; }
int32_t og_sim_corrupt_hits(void) { return corrupt_count; }

static int live_count(void) {
    int n = 0;
    for (int i = 0; i < MAXLIVE; i++) n += live[i] != NULL;
    return n;
}

static uint32_t pa_of(const volatile void *p) { return (uint32_t)((const uint8_t *)p - mem) + mem_pa0; }

void og_sim_store(volatile void *p, int width, uint32_t v) {
    const uint8_t *b = (const uint8_t *)p;
    int in_map = 0;
    for (int i = 0; i < MAXLIVE; i++)
        if (live[i] && b >= live[i] && b + width <= live[i] + 4096) {
            in_map = 1;
            if (!(live_prot[i] & 2)) st.stores_ro++;
        }
    st.stores++;
    if (!in_map) st.outside_map++;
    if (((uintptr_t)b - (uintptr_t)mem) % (uintptr_t)width) st.unaligned++;
    if (width == 1) st.stores_w1++; else if (width == 2) st.stores_w2++; else st.stores_w4++;
    uint32_t pa = pa_of(p);
    if (nrec < MAXREC) { rec_pa[nrec] = pa; rec_w[nrec] = (uint8_t)width; nrec++; }
    if (pa == corrupt_pa) { v ^= 0xffu; corrupt_count++; corrupt_pa = 0xffffffffu; }  /* first store only */
    if (width == 4) *(volatile uint32_t *)p = v;
    else if (width == 2) *(volatile uint16_t *)p = (uint16_t)v;
    else *(volatile uint8_t *)p = (uint8_t)v;
}

long og_sim_syscall(long n, long a, long b, long c, long d, long e, long f) {
    (void)d;
    switch (n) {
    case 5: {                                                     /* open */
        const char *path = (const char *)a;
        if (!strcmp(path, "/dev/mem")) { st.open_devmem++; st.open_flags = (int32_t)b; return FD_DEVMEM; }
        if (!strcmp(path, "/proc/self/maps")) { maps_pos = 0; return FD_MAPS; }
        if (!strcmp(path, "/tmp_bt/mods/opengate_7m3.log")) return FD_LOG;
        if (!strcmp(path, "/sys/module/mmap/parameters/debug")) { mmdbg_pos = 0; return mmdbg[0] ? FD_MMDBG : -2; }
        return -2;
    }
    case 3: {                                                     /* read */
        if (a == FD_DEVMEM) { st.read_devmem++; return -22; }
        const char *src = a == FD_MAPS ? maps_txt : a == FD_MMDBG ? mmdbg : NULL;
        size_t *pos = a == FD_MAPS ? &maps_pos : &mmdbg_pos;
        if (!src) return -9;
        size_t len = strlen(src), k = len - *pos < (size_t)c ? len - *pos : (size_t)c;
        if (k > 100) k = 100;                                     /* short reads: line re-assembly */
        memcpy((void *)b, src + *pos, k);
        *pos += k;
        return (long)k;
    }
    case 4:                                                       /* write */
        if (a == FD_DEVMEM) { st.read_devmem++; return -22; }
        if (a == FD_LOG && loglen + (size_t)c < sizeof logbuf - 1) {
            memcpy(logbuf + loglen, (const void *)b, (size_t)c);
            loglen += (size_t)c;
        }
        return c;
    case 6: return 0;                                             /* close */
    case 180: case 181: st.read_devmem++; return -22;             /* pread64 / pwrite64: forbidden */
    case 192: {                                                   /* mmap2 */
        st.mmaps++;
        if (a != 0 || b != 4096 || (c != 3 && c != 1) || d != 1 || e != FD_DEVMEM) { st.mmap_refused++; return -22; }
        if (fail_mmap_at > 0 && st.mmaps == fail_mmap_at) { st.mmap_refused++; return -12; }
        if (poke_mmap_at > 0 && st.mmaps == poke_mmap_at && poke_pa >= mem_pa0 &&
            poke_pa + poke_len <= mem_pa0 + mem_len)
            memcpy(mem + (poke_pa - mem_pa0), poke_buf, poke_len);
        uint64_t pa = (uint64_t)f << 12;
        if (pa < mem_pa0 || pa + 4096 > (uint64_t)mem_pa0 + mem_len) { st.mmap_refused++; return -22; }
        uint8_t *p = mem + (pa - mem_pa0);
        if (c == 1) st.mmaps_ro++; else st.mmaps_rw++;
        for (int i = 0; i < MAXLIVE; i++)
            if (!live[i]) { live[i] = p; live_prot[i] = c; break; }
        int lc = live_count();
        if (lc > st.max_live) st.max_live = lc;
        return (long)(uintptr_t)p;
    }
    case 91: {                                                    /* munmap */
        st.munmaps++;
        for (int i = 0; i < MAXLIVE; i++)
            if (live[i] && (uintptr_t)live[i] == (uintptr_t)a && b == 4096) { live[i] = NULL; return 0; }
        st.bad_munmap++;
        return -22;
    }
    case 125:                                                     /* mprotect */
        st.mprotects++;
        return fail_mprotect ? -22 : 0;
    case 241: case 242: case 0x0f0002: return 0;
    default:
        fprintf(stderr, "og_host_sim: unexpected syscall %ld\n", n);
        abort();
    }
}

int32_t og_sim_live_now(void) { return live_count(); }
