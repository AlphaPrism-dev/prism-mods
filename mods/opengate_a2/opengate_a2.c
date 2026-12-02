/* OpenGateA2: SMOD v2 Open Gate mod for Sony ILCE-6400 (captured camera builds).
 *
 * 1. av-cam.bin RAM (26 sites): ExlHelper output_aspect=0 (3:2), DMM_0/1/2 idx4 (3240/3264),
 *    VPI_0/1/2 (3240), and ZIMA DVENC 4K width (3240).
 * 2. libmpr.so data/code patches: MprLibCore::GetPictureSize 4K width (0x870266: 3840->3240)
 *    and 4 u16 (3840, 2160) pairs.
 * 3. libmpr.so hooks (captured camera build bb31351c, base 0x07144000):
 *    - +0x271128 (0x073b5128): AviSeqCommon (w,h,flag)->size_id lookup (logs w, h, kind, size_id).
 *    - +0x860054 (0x079a4054): tkhd box emitter (rewrites 3840x2160 node+0x64 height to 2560<<16
 *      for 3:2 display, logs node+0x60/0x64).
 * 4. viewUnified2.so P1 (8 cells): Movie 16:9 rear LCD box (0,60,640,360) -> 3:2 (0,26,640,428).
 *
 * Fail-closed: ON writes only if stock bytes match; OFF restores exact stock.
 * Logs to /tmp_bt/mods/opengate_a2.log.
 */
#include <stdint.h>

static void hook_note(int tag, uint32_t a, uint32_t b, uint32_t c, uint32_t r);

typedef uint32_t (*xavc_size_fn_t)(uint32_t obj, uint32_t w, uint32_t h, uint32_t kind, uint32_t out_ptr);
typedef uint32_t (*tkhd_emit_fn_t)(uint32_t node, uint32_t writer);

__attribute__((visibility("default"))) uint32_t xavc_size_hook_c(
    uint32_t obj, uint32_t w, uint32_t h, uint32_t kind, uint32_t out_ptr) {
    register uint32_t orig_addr __asm__("r4");
    xavc_size_fn_t orig = (xavc_size_fn_t)(uintptr_t)orig_addr;
    uint32_t r = orig(obj, w, h, kind, out_ptr);
    uint32_t id = out_ptr ? *(const volatile uint32_t *)(uintptr_t)out_ptr : 0xffffu;
    hook_note('s', kind, w, (h << 16) | (id & 0xffffu), r);
    return r;
}

__attribute__((visibility("default"))) uint32_t tkhd_emit_hook_c(uint32_t node, uint32_t writer) {
    register uint32_t orig_addr __asm__("r4");
    tkhd_emit_fn_t orig = (tkhd_emit_fn_t)(uintptr_t)orig_addr;
    uint32_t w = 0u, h_in = 0u, h_out = 0u;
    if (node) {
        volatile uint32_t *nw = (volatile uint32_t *)(uintptr_t)(node + 0x60u);
        volatile uint32_t *nh = (volatile uint32_t *)(uintptr_t)(node + 0x64u);
        w = *nw;
        h_in = *nh;
        h_out = h_in;
        if (w == 0x0F000000u && h_in == 0x08700000u) {
            h_out = 0x0A000000u; /* 2560 << 16 (3840 / 1.5 = 2560) */
            *nh = h_out;
        }
    }
    uint32_t r = orig(node, writer);
    hook_note('e', w, h_in, h_out, r);
    return r;
}

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static uint32_t find_lib_base(const char *suffix, int slen) {
    long fd = sc3(5 /* open */, (long)"/proc/self/maps", 0 /* O_RDONLY */, 0);
    if (fd < 0) return 0u;
    char buf[256], line[192];
    int lpos = 0, got;
    uint32_t base = 0u;
    while (!base && (got = (int)sc3(3 /* read */, fd, (long)buf, sizeof(buf))) > 0) {
        for (int k = 0; k < got; k++) {
            char ch = buf[k];
            if (ch != '\n') {
                if (lpos + 1 < (int)sizeof(line)) line[lpos++] = ch;
                continue;
            }
            line[lpos] = 0;
            uint32_t lo = 0u, off = 0u;
            int i = 0;
            while (line[i] && line[i] != '-') {
                char c = line[i++];
                uint32_t d = (c >= '0' && c <= '9') ? (uint32_t)(c - '0') : (uint32_t)((c | 0x20) - 'a' + 10);
                lo = (lo << 4) | d;
            }
            while (line[i] && line[i] != ' ') i++;
            while (line[i] == ' ') i++;
            while (line[i] && line[i] != ' ') i++;
            while (line[i] == ' ') i++;
            while (line[i] && line[i] != ' ') {
                char c = line[i++];
                uint32_t d = (c >= '0' && c <= '9') ? (uint32_t)(c - '0') : (uint32_t)((c | 0x20) - 'a' + 10);
                off = (off << 4) | d;
            }
            if (off == 0u && lpos >= slen) {
                int match = 1;
                for (int s = 0; s < slen; s++) {
                    if (line[lpos - slen + s] != suffix[s]) { match = 0; break; }
                }
                if (match) base = lo;
            }
            lpos = 0;
        }
    }
    sc3(6 /* close */, fd, 0, 0);
    return base;
}

static char swap_phys_u16(long fd, uint32_t pa, uint16_t exp_v, uint16_t tgt_v, uint16_t *seen) {
    long base = sc6(192 /* mmap2 */, 0, 4096, 3 /* PROT_READ|PROT_WRITE */, 1 /* MAP_SHARED */,
                    fd, (long)(pa >> 12));
    if (base < 0 && base > -4096) return 'm';
    volatile uint16_t *p = (volatile uint16_t *)(base + (pa & 0xfffu));
    uint16_t cur = *p;
    char c = 'x';
    if (cur == tgt_v) c = 'a';
    else if (cur == exp_v) {
        *p = tgt_v;
        __asm__ volatile("dsb" ::: "memory");
        cur = *p;
        c = (cur == tgt_v) ? 'w' : 'v';
    }
    *seen = cur;
    sc3(91 /* munmap */, base, 4096, 0);
    return c;
}

static void arm_cacheflush(uint32_t start, uint32_t end) {
    register long r0 __asm__("r0") = (long)start;
    register long r1 __asm__("r1") = (long)end;
    register long r2 __asm__("r2") = 0;
    register long r7 __asm__("r7") = 0x0f0002L; /* __ARM_NR_cacheflush */
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
}

static char swap_proc_u32(uint32_t va, uint32_t exp_v, uint32_t tgt_v) {
    volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)va;
    uint32_t cur = p[0];
    if (cur == tgt_v) return 'a';
    if (cur != exp_v) return 'x';
    uint32_t page = va & ~0xfffu;
    if (sc3(125 /* mprotect */, (long)page, 4096, 7 /* RWX */) < 0) return 'p';
    p[0] = tgt_v;
    __asm__ volatile("dsb" ::: "memory");
    arm_cacheflush(va, va + 4u);
    cur = p[0];
    sc3(125 /* mprotect */, (long)page, 4096, 5 /* RX */);
    return (cur == tgt_v) ? 'w' : 'v';
}

typedef struct { uint32_t pa; uint16_t stock; uint16_t patched; } av_patch_t;
#define AV_PATCH_COUNT 1
static const av_patch_t AV_PATCHES[AV_PATCH_COUNT] = {
    /* ExlHelper output_aspect = 0 (3:2), no sensor crop */
    {0x0376E23Eu, 28421u,  9472u}, /* PA_EXL_MAIN (0x6f05 -> 0x2500) */
};

static const uint32_t VU_CELL_OFFS[8] = {
    0x77D0F0u, 0x77D130u, 0x77D210u, 0x77D250u,
    0x77D450u, 0x77D490u, 0x77D570u, 0x77D5B0u,
};

typedef struct { char b[128]; int n; } lbuf_t;
static void pc(lbuf_t *l, char c) { if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c; }
static void ps(lbuf_t *l, const char *s) { while (*s) pc(l, *s++); }
static void ph(lbuf_t *l, uint32_t v) {
    for (int i = 28; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xfu;
        pc(l, (char)(d < 10 ? '0' + d : 'a' + d - 10));
    }
}

static void ph4(lbuf_t *l, uint32_t v) {
    for (int i = 12; i >= 0; i -= 4) {
        uint32_t d = (v >> i) & 0xfu;
        pc(l, (char)(d < 10 ? '0' + d : 'a' + d - 10));
    }
}

static void log_line(lbuf_t *l) {
    pc(l, '\n');
    long logfd = sc3(5 /* open */, (long)"/tmp_bt/mods/opengate_a2.log",
                     01 | 0100 | 02000 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (logfd >= 0) {
        sc3(4 /* write */, logfd, (long)l->b, (long)l->n);
        sc3(6 /* close */, logfd, 0, 0);
    }
}

static void hook_note(int tag, uint32_t a, uint32_t b, uint32_t c, uint32_t r) {
    lbuf_t l;
    l.n = 0;
    if (tag == 'e') {
        ps(&l, "HOOK e w=");
        ph(&l, a);
        ps(&l, " h_in=");
        ph(&l, b);
        ps(&l, " h_out=");
        ph(&l, c);
    } else {
        ps(&l, "HOOK s kind=");
        ph(&l, a);
        ps(&l, " w=");
        ph(&l, b);
        ps(&l, " h_id=");
        ph(&l, c);
    }
    ps(&l, " r=");
    ph(&l, r);
    log_line(&l);
}

#define DIAG_MAX 8

static void run_mod(int enable) {
    lbuf_t l;
    l.n = 0;
    ps(&l, enable ? "ON av=" : "OFF av=");
    int ok = 0;

    long fd = sc3(5 /* open */, (long)"/dev/mem", 2 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        ps(&l, "err");
    } else {
        uint32_t cw = 0, ca = 0, cx = 0;
        for (int i = 0; i < AV_PATCH_COUNT; i++) {
            uint16_t e = enable ? AV_PATCHES[i].stock : AV_PATCHES[i].patched;
            uint16_t t = enable ? AV_PATCHES[i].patched : AV_PATCHES[i].stock;
            uint16_t seen = 0;
            char c = swap_phys_u16(fd, AV_PATCHES[i].pa, e, t, &seen);
            if (c == 'w') { cw++; ok++; }
            else if (c == 'a') { ca++; ok++; }
            else {
                if (cx < DIAG_MAX) {
                    lbuf_t d;
                    d.n = 0;
                    ps(&d, "DIAG ");
                    pc(&d, c);
                    ps(&d, " i=");
                    ph4(&d, (uint32_t)i);
                    ps(&d, " v=");
                    ph4(&d, c == 'm' ? 0u : seen);
                    log_line(&d);
                }
                cx++;
            }
        }
        pc(&l, 'w'); ph4(&l, cw);
        ps(&l, ",a"); ph4(&l, ca);
        ps(&l, ",x"); ph4(&l, cx);
        sc3(6 /* close */, fd, 0, 0);
    }

    ps(&l, " vu=");
    uint32_t vu_base = find_lib_base("/viewUnified2.so", 16);
    if (!vu_base) {
        ps(&l, "nomap");
    } else {
        for (int i = 0; i < 8; i++) {
            uint32_t cell = vu_base + VU_CELL_OFFS[i];
            char c1 = swap_proc_u32(cell + 0x0Cu,
                                    enable ? 0x404E0000u : 0x403A0000u,
                                    enable ? 0x403A0000u : 0x404E0000u);
            char c2 = swap_proc_u32(cell + 0x1Cu,
                                    enable ? 0x40768000u : 0x407AC000u,
                                    enable ? 0x407AC000u : 0x40768000u);
            pc(&l, c1);
            pc(&l, c2);
            if (c1 == 'w' || c1 == 'a') ok++;
            if (c2 == 'w' || c2 == 'a') ok++;
        }
    }

    ps(&l, " mpr=stock");
    ps(&l, " ok=");
    ph(&l, (uint32_t)ok);
    log_line(&l);
}

__attribute__((visibility("default"))) void oga2_on(void) { run_mod(1); }
__attribute__((visibility("default"))) void oga2_off(void) { run_mod(0); }
