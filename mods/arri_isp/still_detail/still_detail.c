/* StillDetail (SMOD v2, plain ON/OFF) -- ILCE-7RM4 FW 1.20 / ILCE-6400 retail still DCV table
 *
 * Replaces Sony's ringing still-photo deconvolution ("sharpening") kernels in
 * /usr/sabin/dcv_psf_table_still.bin (loaded by ILCE-7RM4 1.20 av-cam.bin selector 0x6398deb4,
 * callers 0x63990148 / 0x63990388) with the E0679 natural low-halo zero-DC Difference-of-Gaussians
 * kernels (DoG sigma1=0.45, sigma2=0.90, strength=1.0, matching bionz-core design_natural_still_table):
 *   - Eliminates the stock r=2 positive ringing overshoot ring (+92/+76 -> -132)
 *   - Cuts r=1 negative undershoot by 76% (-1480 -> -353) and peak centre tap by 25% (5624 -> 4200)
 *   - Enforces exact zero-DC sum (0) and 4-way mirror symmetry across all 6x3x20 = 360 zones
 *   - Stacks cleanly alongside /dev/mem color/look mods (zero /dev/mem writes, zero hooks)
 *
 * Zero firmware bytes are embedded in this binary:
 * ON : reads the stock /usr/sabin/dcv_psf_table_still.bin (exact size 57,848 B and retail FNV-1a 32
 *      0xd5955fb2), keeps the camera's own 248-byte header verbatim, expands the 6 aperture entries'
 *      compact 6-tap radial-symmetric 5x5 DoG kernels into all 6x3x20 zones (11x7 + 3 zero pads),
 *      verifies the resulting 57,848-byte image hashes to CORR_FNV_STILL (0x9b1ee6f2), writes it to
 *      /tmp_bt/mods/still_detail/dcv_psf_table_still.bin (tmpfs, lstat64 + O_NOFOLLOW + fstat64),
 *      bind-mounts it over /usr/sabin/dcv_psf_table_still.bin (MS_BIND), and re-verifies visible
 *      content + st_dev/st_ino (rolling back via umount2 on any mismatch).
 * OFF: detaches /usr/sabin/dcv_psf_table_still.bin ONLY when this mod's own staging file is mounted
 *      there (same st_dev/st_ino via stat64, working even after a lost BSS state); foreign mounts
 *      are left untouched. Re-verifies stock FNV-1a after detach.
 * RAM-only: tmpfs file and kernel bind mount; nothing written to flash, /setting, Backup RAM, or
 * /dev/mem. A battery pull removes the mount.
 *
 * Log: /tmp_bt/mods/still_detail.log  "STILL_ON  s=C\n" / "STILL_OFF s=C\n"
 *   m mounted & verified, a already active (own mount, idempotent),
 *   x stock file not recognised (left alone, 0 writes / 0 mounts), r read/size error,
 *   f foreign mount holds corrected bytes (not ours: left alone),
 *   d staging directory missing or not a real directory (symlink refused, 0 writes),
 *   w staging file refused (symlink/non-regular) or write error (0 mounts),
 *   v generated or visible verify failed (rollback detach succeeded, or OFF verify failed),
 *   k visible verify after mount failed AND rollback detach FAILED (own mount may remain),
 *   e ON: mount error / OFF: umount2 error, o mmap2 error,
 *   u OFF: unmounted & stock verified, s OFF: already stock.
 */
#include <stdint.h>

#ifndef STOCK_FNV_STILL
#define STOCK_FNV_STILL 0xd5955fb2u
#endif
#ifndef CORR_FNV_STILL
#define CORR_FNV_STILL 0x9b1ee6f2u
#endif

#define STATE_MAGIC 0x4c545344u /* "DSTL" */
#define STILL_SIZE 57848u
#define STILL_DATA_OFF 248u
#define STILL_OFFSETS_OFF 0xa0u
#define STILL_ENTRIES 6u
#define STILL_CHANNELS 3u
#define STILL_ZONES 20u
#define STILL_STRIDE_HW 80u
#define STILL_STRIDE_B 160u
#define STILL_BLOCK_B (STILL_ZONES * STILL_STRIDE_B)
#define BUF_SZ 0x10000u

#define S_IFMT 0170000u
#define S_IFREG 0100000u
#define S_IFDIR 0040000u
#define O_NOFOLLOW_ARM 0100000

struct still_bss_state {
    uint32_t magic;
    uint32_t active;
    uint32_t apply_count;
    uint32_t last_code;
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define ST ((struct still_bss_state *)__smod_bss)

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long sc5(long n, long a, long b, long c, long d, long e) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7) : "memory");
    return r0;
}

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static const char *dst_path(void) { return "/usr/sabin/dcv_psf_table_still.bin"; }
static const char *mods_dir(void) { return "/tmp_bt/mods"; }
static const char *stage_dir(void) { return "/tmp_bt/mods/still_detail"; }
static const char *src_path(void) { return "/tmp_bt/mods/still_detail/dcv_psf_table_still.bin"; }
static const char *log_path(void) { return "/tmp_bt/mods/still_detail.log"; }

static uint32_t fnv1a(const uint8_t *p, uint32_t n) {
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u;
    return h;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, int32_t v) {
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
}

/* Reads exactly STILL_SIZE bytes (fails on short, oversized, or unreadable files). */
static int read_exact(const char *path, uint8_t *buf) {
    long fd = sc3(5 /* open */, (long)path, 0 /* O_RDONLY */, 0);
    if (fd < 0) return -1;
    uint32_t pos = 0;
    int rc = 0;
    for (;;) {
        long r = sc3(3 /* read */, fd, (long)(buf + pos), (long)(BUF_SZ - pos));
        if (r < 0) { rc = -1; break; }
        if (r == 0) break;
        pos += (uint32_t)r;
        if (pos >= BUF_SZ) { rc = -1; break; }
    }
    sc3(6 /* close */, fd, 0, 0);
    return (rc == 0 && pos == STILL_SIZE) ? 0 : -1;
}

/* struct stat64 (ARM EABI, 104 B): st_dev u64 @0, st_mode u32 @16, st_ino u64 @96 */
static int stat_of(long nr, long arg, uint32_t *mode, uint32_t id[4]) {
    uint32_t st[26];
    if (sc3(nr, arg, (long)st, 0) < 0) return -1;
    if (mode) *mode = st[4];
    if (id) { id[0] = st[0]; id[1] = st[1]; id[2] = st[24]; id[3] = st[25]; }
    return 0;
}

static int own_mount(void) {
    uint32_t a[4], b[4];
    if (stat_of(195 /* stat64 */, (long)src_path(), 0, a)) return 0;
    if (stat_of(195 /* stat64 */, (long)dst_path(), 0, b)) return 0;
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static int ensure_real_dir(const char *path) {
    long r = sc3(39 /* mkdir */, (long)path, 0755, 0);
    if (r < 0 && r != -17 /* EEXIST */) return 0;
    uint32_t mode;
    if (stat_of(196 /* lstat64 */, (long)path, &mode, 0)) return 0;
    return (mode & S_IFMT) == S_IFDIR;
}

static int staging_dir_ok(void) {
    return ensure_real_dir(mods_dir()) && ensure_real_dir(stage_dir());
}

static int write_file(const char *path, const uint8_t *buf, uint32_t len) {
    uint32_t mode;
    if (stat_of(196 /* lstat64 */, (long)path, &mode, 0) == 0 && (mode & S_IFMT) != S_IFREG) return -1;
    long fd = sc3(5 /* open */, (long)path, 01 | 0100 | 01000 | O_NOFOLLOW_ARM, 0644);
    if (fd < 0) return -1;
    if (stat_of(197 /* fstat64 */, fd, &mode, 0) || (mode & S_IFMT) != S_IFREG) {
        sc3(6 /* close */, fd, 0, 0);
        return -1;
    }
    uint32_t pos = 0;
    int rc = 0;
    while (pos < len) {
        long w = sc3(4 /* write */, fd, (long)(buf + pos), (long)(len - pos));
        if (w <= 0) { rc = -1; break; }
        pos += (uint32_t)w;
    }
    sc3(6 /* close */, fd, 0, 0);
    return rc;
}

/* Pure mathematical zero-DC DoG(sigma1=0.45, sigma2=0.90, strength=1.0) radial taps for the 6
 * aperture entries, matching bionz-core::spatial::design_natural_still_table (E0679).
 * Indices: 0=(0,0), 1=(0,1), 2=(1,1), 3=(0,2), 4=(1,2), 5=(2,2).
 * Exact zero-DC invariant per entry: 1*t0 + 4*t1 + 4*t2 + 4*t3 + 8*t4 + 4*t5 == 0.
 * Written as a pure switch function so the object file contains zero GOT/ABS32 relocations. */
static int16_t dog_tap(uint32_t e, uint32_t idx) {
    switch (e * 6u + idx) {
        case 0u:  return  4200; case 1u:  return -353; case 2u:  return -412;
        case 3u:  return  -132; case 4u:  return  -71; case 5u:  return  -11;
        case 6u:  return  2080; case 7u:  return -175; case 8u:  return -204;
        case 9u:  return   -65; case 10u: return  -35; case 11u: return   -6;
        case 12u: return  3832; case 13u: return -322; case 14u: return -376;
        case 15u: return  -120; case 16u: return  -65; case 17u: return  -10;
        case 18u: return  4796; case 19u: return -403; case 20u: return -471;
        case 21u: return  -150; case 22u: return  -81; case 23u: return  -13;
        case 24u: return  6040; case 25u: return -508; case 26u: return -593;
        case 27u: return  -189; case 28u: return -102; case 29u: return  -16;
        case 30u: return  4728; case 31u: return -397; case 32u: return -464;
        case 33u: return  -148; case 34u: return  -80; case 35u: return  -13;
        default:  return 0;
    }
}

/* Rewrites only the coefficient payload (bytes 248..57848), preserving the verified 248-byte
 * retail header verbatim. Returns 0 on success, -1 on any invalid header offset. */
static int build_natural_still(uint8_t *buf) {
    if (rd32(buf + 0x30u) != STILL_SIZE) return -1;
    if (rd32(buf + 0x60u) != 1u || rd32(buf + 0x64u) != STILL_ENTRIES || rd32(buf + 0x68u) != 1u)
        return -1;
    for (uint32_t e = 0; e < STILL_ENTRIES; e++) {
        uint8_t rec[STILL_STRIDE_B];
        for (uint32_t i = 0; i < STILL_STRIDE_B; i++) rec[i] = 0u;
        for (uint32_t r = 1u; r <= 5u; r++) {
            uint32_t dy = r >= 3u ? (r - 3u) : (3u - r);
            for (uint32_t c = 3u; c <= 7u; c++) {
                uint32_t dx = c >= 5u ? (c - 5u) : (5u - c);
                uint32_t a = dy < dx ? dy : dx;
                uint32_t b = dy < dx ? dx : dy;
                uint32_t idx = ((b * (b + 1u)) >> 1) + a;
                wr16(rec + (r * 11u + c) * 2u, dog_tap(e, idx));
            }
        }
        for (uint32_t ch = 0; ch < STILL_CHANNELS; ch++) {
            uint32_t off = rd32(buf + STILL_OFFSETS_OFF + (e * STILL_CHANNELS + ch) * 4u);
            if (off < STILL_DATA_OFF || off + STILL_BLOCK_B > STILL_SIZE || (off & 1u)) return -1;
            for (uint32_t z = 0; z < STILL_ZONES; z++) {
                uint8_t *dst = buf + off + z * STILL_STRIDE_B;
                for (uint32_t i = 0; i < STILL_STRIDE_B; i++) dst[i] = rec[i];
            }
        }
    }
    return 0;
}

static int visible_fnv(uint8_t *buf, uint32_t *h) {
    if (read_exact(dst_path(), buf)) return -1;
    *h = fnv1a(buf, STILL_SIZE);
    return 0;
}

static char on_still(uint8_t *buf) {
    uint32_t h;
    if (visible_fnv(buf, &h)) return 'r';
    if (h == CORR_FNV_STILL) {
        if (!own_mount()) return 'f';
        ST->active = 1u;
        return 'a';
    }
    if (h != STOCK_FNV_STILL) return 'x';
    if (build_natural_still(buf) || fnv1a(buf, STILL_SIZE) != CORR_FNV_STILL) return 'v';
    if (!staging_dir_ok()) return 'd';
    if (write_file(src_path(), buf, STILL_SIZE)) return 'w';
    if (sc5(21 /* mount */, (long)src_path(), (long)dst_path(), 0, 4096 /* MS_BIND */, 0) < 0) return 'e';
    if (visible_fnv(buf, &h) || h != CORR_FNV_STILL || !own_mount()) {
        if (sc3(52 /* umount2 */, (long)dst_path(), 2 /* MNT_DETACH */, 0) < 0) {
            ST->active = 1u;
            return 'k';
        }
        return 'v';
    }
    ST->active = 1u;
    return 'm';
}

static char off_still(uint8_t *buf) {
    uint32_t h;
    if (visible_fnv(buf, &h)) return 'r';
    if (h == STOCK_FNV_STILL) {
        ST->active = 0u;
        return 's';
    }
    if (!own_mount()) return h == CORR_FNV_STILL ? 'f' : 'x';
    if (sc3(52 /* umount2 */, (long)dst_path(), 2 /* MNT_DETACH */, 0) < 0) return 'e';
    ST->active = 0u;
    if (visible_fnv(buf, &h) || h != STOCK_FNV_STILL) return 'v';
    return 'u';
}

static void still_apply(int on) {
    if (ST->magic != STATE_MAGIC) {
        ST->magic = STATE_MAGIC;
        ST->active = 0u;
        ST->apply_count = 0u;
        ST->last_code = 0u;
    }
    long buf = sc6(192 /* mmap2 */, 0, BUF_SZ, 3 /* RW */, 0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
    char code = 'o';
    if (!(buf < 0 && buf > -4096)) {
        uint8_t *b = (uint8_t *)buf;
        code = on ? on_still(b) : off_still(b);
        sc3(91 /* munmap */, buf, BUF_SZ, 0);
    }
    ST->apply_count++;
    ST->last_code = (uint32_t)(uint8_t)code;

    char line[16];
    const char *tmpl = "STILL_ON  s=?\n";
    for (int k = 0; k < 14; k++) line[k] = tmpl[k];
    if (!on) { line[6] = 'O'; line[7] = 'F'; line[8] = 'F'; }
    line[12] = code;
    long fd = sc3(5 /* open */, (long)log_path(), 01 | 0100 | 02000 | O_NOFOLLOW_ARM, 0644);
    if (fd >= 0) {
        sc3(4 /* write */, fd, (long)line, 14);
        sc3(6 /* close */, fd, 0, 0);
    }
}

__attribute__((visibility("default"))) void still_detail_on(int reason) {
    (void)reason;
    still_apply(1);
}

__attribute__((visibility("default"))) void still_detail_off(int reason) {
    (void)reason;
    still_apply(0);
}
