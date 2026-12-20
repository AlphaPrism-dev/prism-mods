/* Movie NR (SMOD v2, ON/OFF + two options) -- ILCE-6400 FW 2.00 public updater (8.2.5.7)
 *
 * RAM-only switches for the two YC noise-reduction blocks that Sony's per-frame video sequence
 * computes from one tuning working copy (GOT slot VA 0x645A6B04 -> VA 0x64338B70, filled at boot
 * from Backup property 0x3002E, 12,544 B):
 *
 * Option "Movie NR" (default Off) -- block 1, CAMNRMOV::job_YC_CalcParam 0x6397EB20 ->
 *   NR::CalcOnOff 0x6397CA18: for ApiIdx 2/4/7 it copies the six on/off bytes 0..5 of the working
 *   copy (stock 01 01 01 01 01 00). Off writes 0 to them (Sony's CamNrMov mode 1 state).
 * Option "2nd NR block" (default Stock) -- block 2, CAMNRSTL::job_YC_CalcParam 0x63977E7C ->
 *   on/off 0x63975820 (ApiIdx 1/2): six switches copied from working copy +0xA60..+0xA65 (stock
 *   01 01 01 01 01 00; +0xA64 = "pbxh_on", +0xA65 = "pbxh_null" per Sony's SetNrOnOff log text)
 *   and six gain gates comparing the query (param +0x5E) with halfword tables indexed by the bank
 *   (param +0x5C): +0x1B00 (q < t), +0x1B10 (q < t), +0x1B20, +0x1B30, +0x1B40, +0x2FA0 (q >= t).
 *   Off writes 0 to the six switches, 0 to the two "q < t" tables and 0xFFFF to the four "q >= t"
 *   tables (8 banks each), so all twelve outputs are 0: the state Sony's own CamNrOnOff == 1 path
 *   writes (0x63977F54). The hardware "set" path (0x63975B98 -> SetNrOnOff 0x63975A4C) then
 *   publishes enables 00 00 00 00 01 00, as for Sony's own off state.
 *
 * The working copy is a CamShadow buffer: CamShadow keeps a pointer to it at 0x64542568 (pointer
 * table 0x64542360, index 130; id tables 0x64541DF4 / 0x645420A4 give 0x3002E NTSC / 0x300D7 PAL)
 * and copies it BACK into Backup on CamShadowWriteBackup(0x3002E or 0) (adjust command 0x0404/0xE2
 * G_SAVE_CAMSHDOW_TO_BKDATA) and on CamShadowFinalize (av-cam teardown task 8). A save while a
 * block is off would store it in Backup, so it would survive a power cycle.
 * So, while ON, that CamShadow pointer is pointed at the property's own live copy in Backup RAM
 * (VA = PA 0x02E80000 + 0x36448 NTSC / 0x4ADD4 PAL + 0x60000000): a CamShadow save then copies
 * Backup onto itself, and a CamShadow load copies Backup onto itself. The NR code keeps reading the
 * working copy through its GOT slot, so the switches stay off. Both blocks sit in the same
 * property, so the one redirect covers both.
 *
 * ON : checks the CamShadow id/pointer slot and that the working copy equals the Backup live copy
 *      (all 12,544 B, Backup RAM is only read), points the CamShadow slot at the live copy, saves
 *      every word it may write (2 + 26 words), then writes the state the options ask for.
 * Option change while ON: re-reads the CamShadow slot first; if it no longer holds the live copy
 *      (something put it back while ON), the saved words are written back and the ON is redone
 *      from the start (preflight, redirect, save) or refused (slot elsewhere: left alone, cs_tab).
 *      Then writes the new state from the saved words (no new save). An ON does the same check.
 * OFF: writes every saved word back (all of them, past a failed one), then, only if all are back,
 *      points the CamShadow slot back at the working copy. Whatever could not be restored stays
 *      pending (saved words kept, redirect kept) and is retried by the next OFF or ON; such an OFF
 *      logs st=fail, never st=ok. An ON never saves words while a restore is pending.
 * Backup RAM is mapped read-only and never written by the mod.
 *
 * Safety: ORIL build header, GOT slot value, every on/off byte of a block must be 0 or 1 before
 * that block is switched off (fail-closed: block 1 refuses ON, block 2 stays stock), read-back of
 * each write, rollback to the saved words on a write error. Limit: block 2's four "q >= t" gates
 * are closed with t = 0xFFFF, so a query of exactly 65,535 would still pass them.
 * Log: /tmp_bt/mods/movie_nr.log
 */
#include <stdint.h>

#define NR_STATE_MAGIC      0x524E564Du /* "MVNR" */
#define AVCAM_PHYS_BASE     0x035C6000u
#define ORIL_MAGIC_0        0xEA00000Au
#define ORIL_MAGIC_1        0x4C49524Fu /* "ORIL" */
#define ORIL_VERSION        0x00000004u

#if defined(NR_UNIVERSAL)
#define NR_WORK_LEN         0x3100u
#define VA2PA               0x60000000u
#define S2_SW_OFF           0x0A60u
#define S2_THR_LT_TABLES    2u
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define BK_RAM_PA           0x02E80000u

struct nr_target_desc {
    uint32_t oril_b8;
    uint32_t oril_bc;
    uint32_t got_slot_pa;
    uint32_t work_va;
    uint32_t s2_thr_words;
    uint32_t cs_ptr_nr_pa;
    uint32_t cs_id_ntsc_pa;
    uint32_t cs_id_pal_pa;
    uint32_t cs_is_pal_pa;
    uint32_t bk_live_ntsc_off;
    uint32_t bk_live_pal_off;
};

static const struct nr_target_desc nr_targets[6] = {
    {0x644D3380u, 0x000CEE64u, 0x045A6B04u, 0x64338B70u, 24u, 0x04542568u, 0x04541FFCu, 0x045422ACu, 0x0448FBB4u, 0x00036448u, 0x0004ADD4u}, /* ilce_6400_8257 */
    {0x64560700u, 0x000D7A20u, 0x0463CB48u, 0x643C4540u, 24u, 0x045D1338u, 0x045D0DC4u, 0x045D1078u, 0x043BD430u, 0x0003CB88u, 0x00051554u}, /* zv_e10 */
    {0x64588400u, 0x000CA5C4u, 0x046574ECu, 0x643EC99Cu, 24u, 0x045FB0F0u, 0x045FAB7Cu, 0x045FAE30u, 0x04544D29u, 0x00038348u, 0x0004CD14u}, /* ilce_7c_203 */
    {0x64696C80u, 0x000BCC34u, 0x047581CCu, 0x64341BF8u, 24u, 0x047080CCu, 0x04707B68u, 0x04707E1Cu, 0x04685DC4u, 0x000353A4u, 0x00049D30u}, /* ilce_7m3_404 */
    {0x645B1A00u, 0x000C8B1Cu, 0x0467EFF4u, 0x6441ED1Cu, 20u, 0x04623888u, 0x04623314u, 0x046235C8u, 0x0456D7CBu, 0x0003C5A8u, 0x00050F34u}, /* ilce_7rm4a_113 */
    {0x6458D180u, 0x000C7228u, 0x04658E40u, 0x643FA924u, 20u, 0x045FDC04u, 0x045FD690u, 0x045FD944u, 0x04549BD9u, 0x000374E8u, 0x0004BE74u}, /* ilce_7rm4_120 */
};
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
static inline const struct nr_target_desc *nr_tgt(void);
#define ORIL_DATA_VA_EXP (nr_tgt()->oril_b8)
#define ORIL_DATA_SZ_EXP (nr_tgt()->oril_bc)
#define NR_GOT_SLOT_PA   (nr_tgt()->got_slot_pa)
#define NR_WORK_VA       (nr_tgt()->work_va)
#define S2_THR_WORDS     (nr_tgt()->s2_thr_words)
#define CS_PTR_NR_PA     (nr_tgt()->cs_ptr_nr_pa)
#define CS_ID_NTSC_PA    (nr_tgt()->cs_id_ntsc_pa)
#define CS_ID_PAL_PA     (nr_tgt()->cs_id_pal_pa)
#define CS_IS_PAL_PA     (nr_tgt()->cs_is_pal_pa)
#define BK_LIVE_NTSC_OFF (nr_tgt()->bk_live_ntsc_off)
#define BK_LIVE_PAL_OFF  (nr_tgt()->bk_live_pal_off)
#elif defined(TARGET_ZVE10)
/* ZV-E10 30110_05.2025031501 (FW 2.02/2.03) av-cam.bin bc6cba98... */
#define ORIL_DATA_VA_EXP    0x64560700u
#define ORIL_DATA_SZ_EXP    0x000D7A20u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x0463CB48u /* GOT slot read by NR::CalcOnOff & CAMNRSTL (GOT base 0x64638120 + 0x4a28) */
#endif
#define NR_WORK_VA          0x643C4540u /* expected slot value */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL) words inside the working copy */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        24u         /* 6 tables x 8 halfwords */
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
#define S2_THR_LT_TABLES    2u          /* the first two are "q < t" gates: off = 0; the rest "q >= t": off = 0xFFFF */

/* CamShadow: index 131 of its id (0x645D0BB8/0x645D0E6C) and pointer (0x645D112C) tables */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x045D1338u /* pointer table 0x645D112C + 131*4 */
#endif
#define CS_ID_NTSC_PA       0x045D0DC4u /* id table 0x645D0BB8 + 131*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x045D1078u /* id table 0x645D0E6C + 131*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x043BD430u /* byte 0: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (Backup.bin layout) */
#define BK_LIVE_NTSC_OFF    0x0003CB88u /* live data of 0x3002E */
#define BK_LIVE_PAL_OFF     0x00051554u /* live data of 0x300D7 */
#elif defined(TARGET_ILCE7C_203)
/* ILCE-7C FW 2.03 av-cam.bin 0c77df57... */
#define ORIL_DATA_VA_EXP    0x64588400u
#define ORIL_DATA_SZ_EXP    0x000CA5C4u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x046574ECu /* GOT slot read by NR::CalcOnOff & CAMNRSTL */
#endif
#define NR_WORK_VA          0x643EC99Cu /* expected slot value */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL) words inside the working copy */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        24u         /* 6 tables x 8 halfwords */
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
#define S2_THR_LT_TABLES    2u          /* first two "q < t" gates: off = 0; rest "q >= t": off = 0xFFFF */

/* CamShadow: index 134 of its id (0x645FA964/0x645FAC18) and pointer (0x645FAED8) tables */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x045FB0F0u /* pointer table 0x645FAED8 + 134*4 */
#endif
#define CS_ID_NTSC_PA       0x045FAB7Cu /* id table 0x645FA964 + 134*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x045FAE30u /* id table 0x645FAC18 + 134*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x04544D29u /* byte 0: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (Backup.bin layout) */
#define BK_LIVE_NTSC_OFF    0x00038348u /* live data of 0x3002E */
#define BK_LIVE_PAL_OFF     0x0004CD14u /* live data of 0x300D7 */
#elif defined(TARGET_ILCE7M3_404)
/* ILCE-7M3 FW 4.04 av-cam.bin e1b0f84e... */
#define ORIL_DATA_VA_EXP    0x64696C80u
#define ORIL_DATA_SZ_EXP    0x000BCC34u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x047581CCu /* GOT slot read by NR::CalcOnOff & CAMNRSTL */
#endif
#define NR_WORK_VA          0x64341BF8u /* expected slot value */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL) words inside the working copy */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        24u         /* 6 tables x 8 halfwords */
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
#define S2_THR_LT_TABLES    2u          /* first two "q < t" gates: off = 0; rest "q >= t": off = 0xFFFF */

/* CamShadow: index 132 of its id (0x64707958/0x64707C0C) and pointer (0x64707EBC) tables */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x047080CCu /* pointer table 0x64707EBC + 132*4 */
#endif
#define CS_ID_NTSC_PA       0x04707B68u /* id table 0x64707958 + 132*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x04707E1Cu /* id table 0x64707C0C + 132*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x04685DC4u /* byte 0: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (Backup.bin layout) */
#define BK_LIVE_NTSC_OFF    0x000353A4u /* live data of 0x3002E */
#define BK_LIVE_PAL_OFF     0x00049D30u /* live data of 0x300D7 */
#elif defined(TARGET_ILCE7RM4_120)
/* ILCE-7RM4 1.20 av-cam.bin 3bef9488... (E2600001; static analysis, no camera dump). */
#define ORIL_DATA_VA_EXP    0x6458D180u
#define ORIL_DATA_SZ_EXP    0x000C7228u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x04658E40u
#endif
#define NR_WORK_VA          0x643FA924u
#define NR_WORK_LEN         0x3100u
#define VA2PA               0x60000000u

#define S2_SW_OFF           0x0A60u
#define S2_THR_WORDS        20u
static const uint16_t s2_thr_off[5] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u};
#define S2_THR_LT_TABLES    2u

#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x045FDC04u
#endif
#define CS_ID_NTSC_PA       0x045FD690u
#define CS_ID_PAL_PA        0x045FD944u
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x04549BD9u
#define BK_RAM_PA           0x02E80000u
#define BK_LIVE_NTSC_OFF    0x000374E8u
#define BK_LIVE_PAL_OFF     0x0004BE74u
#elif defined(TARGET_ILCE7RM4A_113)
/* ILCE-7RM4A 1.13 av-cam.bin 44e0c17b... (static analysis, no camera dump):
 * GOT base 0x6467A51C (= ORIL data end); the NR slot is GOT +0x4AD8, loaded by ~30 functions of the
 * NR module (0x639B9xxx..0x639C2xxx), e.g. NR::CalcOnOff's byte 0..5 copy at 0x639C004E. */
#define ORIL_DATA_VA_EXP    0x645B1A00u
#define ORIL_DATA_SZ_EXP    0x000C8B1Cu

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x0467EFF4u /* GOT slot read by NR::CalcOnOff & CAMNRSTL */
#endif
#define NR_WORK_VA          0x6441ED1Cu /* expected slot value (= CamShadow pointer 131) */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL on/off 0x639BD164, ApiIdx 1/2): switches +0xA60..+0xA65, then five gates
 * (bank + 0xD80/0xD88/0xD90/0xD98/0xDA0) * 2. The 8.2.5.7 sixth gate +0x2FA0 is not read here
 * (no NR-module access to +0x2FA0 in 1.13), so it is not written either. */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        20u         /* 5 tables x 8 halfwords */
static const uint16_t s2_thr_off[5] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u};
#define S2_THR_LT_TABLES    2u          /* first two "q < t" gates: off = 0; rest "q >= t": off = 0xFFFF */

/* CamShadow: index 131 of its id (0x64623108/0x646233BC) and pointer (0x6462367C) tables; GOT
 * +0xA424/+0x6734/+0xAB08; the selector 0x639314DC reads the PAL byte 0x6456D7CB. All 169
 * non-empty pointer entries are spaced by their BK4 property sizes (NR: exactly 0x3100). */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x04623888u /* pointer table 0x6462367C + 131*4 */
#endif
#define CS_ID_NTSC_PA       0x04623314u /* id table 0x64623108 + 131*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x046235C8u /* id table 0x646233BC + 131*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x0456D7CBu /* byte: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (BK4 layout, magic word 0x02E80000) */
#define BK_LIVE_NTSC_OFF    0x0003C5A8u /* live data of 0x3002E (all 28 1.13 BK4 presets) */
#define BK_LIVE_PAL_OFF     0x00050F34u /* live data of 0x300D7 (all 28 1.13 BK4 presets) */
#else
#define ORIL_DATA_VA_EXP    0x644D3380u /* 8.2.5.7 av-cam.bin 90d515cf... */
#define ORIL_DATA_SZ_EXP    0x000CEE64u

#ifndef NR_GOT_SLOT_PA
#define NR_GOT_SLOT_PA      0x045A6B04u /* GOT slot read by NR::CalcOnOff (GOT base + 0x4920) */
#endif
#define NR_WORK_VA          0x64338B70u /* expected slot value */
#define NR_WORK_LEN         0x3100u     /* 12,544 B: size of Backup property 0x3002E / 0x300D7 */
#define VA2PA               0x60000000u

/* block 2 (CAMNRSTL) words inside the working copy */
#define S2_SW_OFF           0x0A60u     /* switches +0xA60..+0xA65 (+0xA66/0xA67 kept) */
#define S2_THR_WORDS        24u         /* 6 tables x 8 halfwords */
static const uint16_t s2_thr_off[6] = {0x1B00u, 0x1B10u, 0x1B20u, 0x1B30u, 0x1B40u, 0x2FA0u};
#define S2_THR_LT_TABLES    2u          /* the first two are "q < t" gates: off = 0; the rest "q >= t": off = 0xFFFF */

/* CamShadow (av-cam 0x638F0A10..0x638F1C00): index 130 of its id and pointer tables */
#ifndef CS_PTR_NR_PA
#define CS_PTR_NR_PA        0x04542568u /* pointer table 0x64542360 + 130*4 */
#endif
#define CS_ID_NTSC_PA       0x04541FFCu /* id table 0x64541DF4 + 130*4 = 0x0003002E */
#define CS_ID_PAL_PA        0x045422ACu /* id table 0x645420A4 + 130*4 = 0x000300D7 */
#define CS_ID_NTSC          0x0003002Eu
#define CS_ID_PAL           0x000300D7u
#define CS_IS_PAL_PA        0x0448FBB4u /* byte 0: 0 NTSC, 1 PAL (selects the id table) */
#define BK_RAM_PA           0x02E80000u /* Backup RAM image (Backup.bin layout) */
#define BK_LIVE_NTSC_OFF    0x00036448u /* live data of 0x3002E */
#define BK_LIVE_PAL_OFF     0x0004ADD4u /* live data of 0x300D7 */
#endif

struct nr_bss_state {
    uint32_t magic;
    uint32_t active;
    uint32_t saved0;          /* stock bytes 0..3 */
    uint32_t saved4;          /* stock bytes 4..7 */
    uint32_t apply_count;
    uint32_t last_error_code; /* 0 ok, 1 open, 2 oril_hdr, 3 got, 4 preflight, 5 write (rolled back), 6 write+rollback, 7 nothing saved,
                                 8 cs_tab (CamShadow id/pointer slot), 9 cs_sync (working copy != Backup), 10 cs_pal, 11 cs_ptr (OFF: slot moved),
                                 12 restore (saved words not all written back: pending), 13 cs_restore (slot not given back: pending) */
    uint32_t cs_live_va;      /* 0 = CamShadow slot not redirected; else the Backup live-copy VA written there */
    uint32_t dirty;           /* 1 = saved words valid and not all written back yet (never re-saved while 1) */
    uint32_t s2_sw0;          /* block 2: stock +0xA60..+0xA63 */
    uint32_t s2_sw4;          /* block 2: stock +0xA64..+0xA67 */
    uint32_t s2_thr[24];      /* block 2: stock gate tables (S2_THR_WORDS used; 24 keeps opt at 140) */
    uint32_t s2_pad;
    uint8_t  opt[4];          /* submenu values (offset 140): [0] Movie NR 0 Off / 1 Stock, [1] 2nd NR block 0 Stock / 1 Off */
#ifdef NR_UNIVERSAL
    uint32_t target_idx;      /* TGT1 bss_idx_off = 144, --bss 148 */
#endif
};

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define NR_BSS ((struct nr_bss_state *)__smod_bss)
_Static_assert(__builtin_offsetof(struct nr_bss_state, opt) == 140, "--submenu-bss-off 140");
#ifdef NR_UNIVERSAL
_Static_assert(__builtin_offsetof(struct nr_bss_state, target_idx) == 144, "NR target_idx");
static inline const struct nr_target_desc *nr_tgt(void) {
    uint32_t idx = NR_BSS->target_idx;
    return &nr_targets[idx < 6u ? idx : 0u];
}
#else
_Static_assert(S2_THR_WORDS <= 24u, "s2_thr storage");
#endif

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

typedef struct {
    char b[200];
    int  n;
} lbuf_t;

static void lb_ch(lbuf_t *l, char c) {
    if (l->n < (int)sizeof(l->b) - 1) l->b[l->n++] = c;
}

static void lb_str(lbuf_t *l, const char *s) {
    while (*s) lb_ch(l, *s++);
}

static void lb_hex(lbuf_t *l, uint32_t v) {
    for (int sh = 28; sh >= 0; sh -= 4) {
        uint32_t nib = (v >> sh) & 0xfu;
        lb_ch(l, (char)(nib < 10u ? ('0' + nib) : ('a' + nib - 10u)));
    }
}

static void lb_flush(const lbuf_t *l) {
    long fd = sc3(5 /* open */, (long)"/tmp_bt/mods/movie_nr.log", 01 | 0100 | 02000, 0644);
    if (fd >= 0) {
        if (sc3(19 /* lseek */, fd, 0, 2 /* SEEK_END */) >= 65536) {
            static const char note[] = "[log] truncated at 64 KiB\n";
            sc3(6 /* close */, fd, 0, 0);
            fd = sc3(5 /* open */, (long)"/tmp_bt/mods/movie_nr.log", 01 | 0100 | 01000 /* O_TRUNC */, 0644);
            if (fd >= 0) sc3(4 /* write */, fd, (long)note, (long)sizeof(note) - 1);
        }
        if (fd >= 0) {
            sc3(4 /* write */, fd, (long)l->b, (long)l->n);
            sc3(6 /* close */, fd, 0, 0);
        }
    }
}

static int phys_read_u32(long mem_fd, uint32_t pa, uint32_t *out) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, mem_fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    *out = *(const volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    sc3(91 /* munmap */, page, 4096, 0);
    return 0;
}

static int phys_write_u32(long mem_fd, uint32_t pa, uint32_t want) {
    if ((pa & 3u) != 0u) return -1;
    long page = sc6(192 /* mmap2 */, 0, 4096, 3, 1, mem_fd, (long)(pa >> 12));
    if (page < 0 && page > -4096) return -1;
    volatile uint32_t *p = (volatile uint32_t *)((uint32_t)page + (pa & 0xfffu));
    int rc = 0;
    if (*p != want) {
        *p = want;
        __asm__ volatile("dsb sy" ::: "memory");
        if (*p != want) rc = -1;
    }
    sc3(91 /* munmap */, page, 4096, 0);
    return rc;
}

/* 0 when the n bytes at pa_a and pa_b are equal (both word aligned); both mapped read-only, a page at a time */
static int phys_equal(long mem_fd, uint32_t pa_a, uint32_t pa_b, uint32_t n) {
    long pg_a = -1, pg_b = -1;
    uint32_t cur_a = 0xFFFFFFFFu, cur_b = 0xFFFFFFFFu;
    int rc = 0;
    if (((pa_a | pa_b | n) & 3u) != 0u) return -1;
    for (uint32_t i = 0; i < n && rc == 0; i += 4u) {
        uint32_t a = pa_a + i, b = pa_b + i;
        if ((a >> 12) != cur_a) {
            if (pg_a >= 0 || pg_a < -4095) sc3(91 /* munmap */, pg_a, 4096, 0);
            pg_a = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1, mem_fd, (long)(a >> 12));
            if (pg_a < 0 && pg_a > -4096) { rc = -1; pg_a = -1; break; }
            cur_a = a >> 12;
        }
        if ((b >> 12) != cur_b) {
            if (pg_b >= 0 || pg_b < -4095) sc3(91 /* munmap */, pg_b, 4096, 0);
            pg_b = sc6(192 /* mmap2 */, 0, 4096, 1 /* PROT_READ */, 1, mem_fd, (long)(b >> 12));
            if (pg_b < 0 && pg_b > -4096) { rc = -1; pg_b = -1; break; }
            cur_b = b >> 12;
        }
        if (*(const volatile uint32_t *)((uint32_t)pg_a + (a & 0xfffu)) !=
            *(const volatile uint32_t *)((uint32_t)pg_b + (b & 0xfffu))) rc = 1;
    }
    if (pg_a >= 0 || pg_a < -4095) sc3(91 /* munmap */, pg_a, 4096, 0);
    if (pg_b >= 0 || pg_b < -4095) sc3(91 /* munmap */, pg_b, 4096, 0);
    return rc;
}

/* CamShadow preflight for ON: returns 0 and the Backup live-copy VA, or an error code (8/9/10) */
static int phys_read_u8(long mem_fd, uint32_t pa, uint8_t *out) {
    uint32_t v = 0;
    if (phys_read_u32(mem_fd, pa & ~3u, &v) != 0) return -1;
    *out = (uint8_t)((v >> ((pa & 3u) * 8u)) & 0xFFu);
    return 0;
}

static uint32_t cs_preflight(long mem_fd, uint32_t *live_va) {
    uint8_t pal_b = 0;
    uint32_t id = 0, ptr = 0;
    if (phys_read_u8(mem_fd, CS_IS_PAL_PA, &pal_b) != 0 || pal_b > 1u) return 10u;
    uint32_t pal = (uint32_t)pal_b;
    if (phys_read_u32(mem_fd, pal ? CS_ID_PAL_PA : CS_ID_NTSC_PA, &id) != 0 ||
        id != (pal ? CS_ID_PAL : CS_ID_NTSC)) return 8u;
    if (phys_read_u32(mem_fd, CS_PTR_NR_PA, &ptr) != 0 || ptr != NR_WORK_VA) return 8u;
    uint32_t live_pa = BK_RAM_PA + (pal ? BK_LIVE_PAL_OFF : BK_LIVE_NTSC_OFF);
    if (phys_equal(mem_fd, NR_WORK_VA - VA2PA, live_pa, NR_WORK_LEN) != 0) return 9u;
    *live_va = live_pa + VA2PA;
    return 0u;
}

static int check_oril_identity(long mem_fd) {
    long page = sc6(192 /* mmap2 */, 0, 4096, 1, 1, mem_fd, (long)(AVCAM_PHYS_BASE >> 12));
    if (page < 0 && page > -4096) return -1;
    const volatile uint32_t *w = (const volatile uint32_t *)(uint32_t)page;
    int ok = (w[0] == ORIL_MAGIC_0 && w[1] == ORIL_MAGIC_1 && w[2] == ORIL_VERSION &&
              w[0xB8u / 4u] == ORIL_DATA_VA_EXP && w[0xBCu / 4u] == ORIL_DATA_SZ_EXP);
    sc3(91 /* munmap */, page, 4096, 0);
    return ok ? 0 : -1;
}

/* every byte of the six on/off switches is 0 or 1 */
static int flags_ok(uint32_t w0, uint32_t w4) {
    if ((w0 & 0xFEFEFEFEu) != 0u) return 0;
    if ((w4 & 0x0000FEFEu) != 0u) return 0;
    return 1;
}

/* the words the mod may write, in a fixed order: [0..1] block 1, [2..3] block 2 switches, [4..27] gate tables */
#define NW (4u + S2_THR_WORDS)
static uint32_t word_pa(uint32_t work_pa, uint32_t k) {
    if (k < 2u) return work_pa + 4u * k;
    if (k < 4u) return work_pa + S2_SW_OFF + 4u * (k - 2u);
    k -= 4u;
    return work_pa + s2_thr_off[k / 4u] + 4u * (k % 4u);
}

static uint32_t saved_word(const struct nr_bss_state *s, uint32_t k) {
    if (k == 0u) return s->saved0;
    if (k == 1u) return s->saved4;
    if (k == 2u) return s->s2_sw0;
    if (k == 3u) return s->s2_sw4;
    return s->s2_thr[k - 4u];
}

static void save_word(struct nr_bss_state *s, uint32_t k, uint32_t v) {
    if (k == 0u) s->saved0 = v;
    else if (k == 1u) s->saved4 = v;
    else if (k == 2u) s->s2_sw0 = v;
    else if (k == 3u) s->s2_sw4 = v;
    else s->s2_thr[k - 4u] = v;
}

static uint32_t want_word(const struct nr_bss_state *s, uint32_t k, int mov_off, int stl_off) {
    if (k < 2u) {
        if (!mov_off) return saved_word(s, k);
        return k == 0u ? 0u : (s->saved4 & 0xFFFF0000u);
    }
    if (!stl_off) return saved_word(s, k);
    if (k == 2u) return 0u;
    if (k == 3u) return s->s2_sw4 & 0xFFFF0000u;
    return ((k - 4u) / 4u) < S2_THR_LT_TABLES ? 0u : 0xFFFFFFFFu;
}

/* write every saved word back, past any failure; returns how many could not be written */
static uint32_t restore_words(long fd, const struct nr_bss_state *s, uint32_t work_pa, uint32_t *written) {
    uint32_t fail = 0u;
    for (uint32_t k = 0; k < NW; k++) {
        uint32_t cur = 0u, want = saved_word(s, k);
        if (phys_read_u32(fd, word_pa(work_pa, k), &cur) == 0 && cur == want) continue;
        (*written)++;
        if (phys_write_u32(fd, word_pa(work_pa, k), want) != 0) fail++;
    }
    return fail;
}

/* give CamShadow its working copy back (call only once every saved word is back):
 * 0 done (or already back), 11 slot moved elsewhere (left alone, no longer ours),
 * 13 slot still ours but could not be written (redirect kept, retried by the next OFF/ON) */
static uint32_t cs_give_back(long fd, struct nr_bss_state *s) {
    uint32_t ptr = 0u;
    if (!s->cs_live_va) return 0u;
    if (phys_read_u32(fd, CS_PTR_NR_PA, &ptr) != 0) return 13u;
    if (ptr == NR_WORK_VA) {
        s->cs_live_va = 0u;
        return 0u;
    }
    if (ptr != s->cs_live_va) {
        s->cs_live_va = 0u;
        return 11u;
    }
    if (phys_write_u32(fd, CS_PTR_NR_PA, NR_WORK_VA) != 0) return 13u;
    s->cs_live_va = 0u;
    return 0u;
}

static void nr_refuse(long fd, struct nr_bss_state *s, lbuf_t *l, uint32_t code, int lost, const char *what) {
    sc3(6 /* close */, fd, 0, 0);
    s->last_error_code = code;
    lb_str(l, "- ");
    if (lost) lb_str(l, "cs_lost ");
    lb_str(l, what);
    lb_ch(l, '\n');
    lb_flush(l);
}

static void nr_apply(int enable, int reason) {
    struct nr_bss_state *s = NR_BSS;
    if (s->magic != NR_STATE_MAGIC) {
        uint8_t o0 = s->opt[0], o1 = s->opt[1];
        volatile uint32_t *w = (volatile uint32_t *)s;
        for (uint32_t i = 0; i < sizeof(*s) / 4u; i++) w[i] = 0u;
        s->magic = NR_STATE_MAGIC;
        s->opt[0] = o0;
        s->opt[1] = o1;
    }
    int mov_off = s->opt[0] != 1u;   /* 0 = Off (default), 1 = Stock; anything else = Off */
    int stl_off = s->opt[1] == 1u;   /* 0 = Stock (default), 1 = Off; anything else = Stock */
    lbuf_t l;
    l.n = 0;
    lb_str(&l, enable ? "NR_ON rsn=" : "NR_OFF rsn=");
    lb_ch(&l, (char)('0' + (reason & 7)));
    lb_str(&l, " mov=");
    lb_ch(&l, enable && mov_off ? 'o' : 's');
    lb_str(&l, " stl=");

    long fd = sc3(5 /* open */, (long)"/dev/mem", 02 | 04010000 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) {
        s->last_error_code = 1u;
        lb_str(&l, "- err=open\n");
        lb_flush(&l);
        return;
    }
    uint32_t got = 0, w0 = 0, w4 = 0;
    uint32_t code = 0u;
    const uint32_t work_pa = NR_WORK_VA - VA2PA;
    if (check_oril_identity(fd) != 0) {
        code = 2u;
    } else if (phys_read_u32(fd, NR_GOT_SLOT_PA, &got) != 0 || got != NR_WORK_VA) {
        code = 3u;
    } else if (phys_read_u32(fd, work_pa, &w0) != 0 || phys_read_u32(fd, work_pa + 4u, &w4) != 0 ||
               (!s->active && !flags_ok(w0, w4))) {
        code = 4u;
    }
    if (code) {
        sc3(6 /* close */, fd, 0, 0);
        s->last_error_code = code;
        lb_str(&l, "- cur=");
        lb_hex(&l, w0);
        lb_ch(&l, '/');
        lb_hex(&l, w4);
        lb_str(&l, code == 2u ? " err=oril_hdr\n" : code == 3u ? " err=got\n" : " err=preflight\n");
        lb_flush(&l);
        return;
    }

    const int busy = s->active || s->dirty || s->cs_live_va; /* anything applied or still pending */
    uint32_t written = 0u, pend = 0u, cs_err = 0u;
    int lost = 0;
    if (enable && s->active) {
        /* every ON and option change re-reads CamShadow's slot: the redirect must still be ours */
        uint32_t ptr = 0u;
        if (phys_read_u32(fd, CS_PTR_NR_PA, &ptr) != 0 || ptr != s->cs_live_va) {
            lost = 1;
            s->active = 0u; /* start over below: words back, then preflight + redirect, or refuse */
        }
    }
    if (s->dirty && (!enable || !s->active)) {
        /* OFF, a lost redirect, or a restore still pending from an earlier call: words back first */
        pend = restore_words(fd, s, work_pa, &written);
        if (pend == 0u) s->dirty = 0u;
    }

    if (!enable) {
        if (!busy) {
            sc3(6 /* close */, fd, 0, 0);
            s->last_error_code = 0u;
            lb_str(&l, "- st=ok w=0 (not active)\n");
            lb_flush(&l);
            return;
        }
        if (pend == 0u) cs_err = cs_give_back(fd, s); /* the slot only once every word is back */
        s->active = 0u;
    } else if (pend) {
        nr_refuse(fd, s, &l, 12u, lost, "st=fail err=restore");
        return;
    } else if (!s->active) {
        /* Before any write: point CamShadow's slot at the Backup live copy, so that a CamShadow
         * save or load while ON cannot carry a cleared switch into Backup. The slot is read now,
         * never taken from memory of an earlier call. */
        uint32_t ptr = 0u, live_va = 0u, cs = 0u;
        if (phys_read_u32(fd, CS_PTR_NR_PA, &ptr) != 0) {
            cs = 8u;
        } else if (s->cs_live_va && ptr == s->cs_live_va) {
            live_va = s->cs_live_va; /* still ours: an earlier OFF could not give it back */
        } else {
            s->cs_live_va = 0u;      /* not ours any more (put back, or moved elsewhere) */
            cs = cs_preflight(fd, &live_va);
        }
        if (cs) {
            nr_refuse(fd, s, &l, cs, lost, cs == 8u ? "err=cs_tab" : cs == 9u ? "err=cs_sync" : "err=cs_pal");
            return;
        }
        /* save every word the options may write (unit values, not assumed); never while dirty */
        for (uint32_t k = 0; k < NW; k++) {
            uint32_t v = 0;
            if (phys_read_u32(fd, word_pa(work_pa, k), &v) != 0) {
                nr_refuse(fd, s, &l, 4u, lost, "err=save");
                return;
            }
            save_word(s, k, v);
        }
        s->dirty = 1u;
        if (!s->cs_live_va) {
            if (phys_write_u32(fd, CS_PTR_NR_PA, live_va) != 0) {
                phys_write_u32(fd, CS_PTR_NR_PA, NR_WORK_VA);
                s->dirty = 0u; /* nothing written to the working copy */
                nr_refuse(fd, s, &l, 5u, lost, "err=cs_write");
                return;
            }
            s->cs_live_va = live_va;
        }
    }
    if (enable) {
        /* block 2 is switched off only if its saved switches are plain 0/1 bytes */
        if (stl_off && !flags_ok(s->s2_sw0, s->s2_sw4)) stl_off = -1;
    }
    lb_ch(&l, !enable ? 's' : stl_off == 1 ? 'o' : stl_off < 0 ? 'x' : 's');
    if (stl_off < 0) stl_off = 0;

    int err = 0;
    if (enable) {
        for (uint32_t k = 0; k < NW && !err; k++) {
            uint32_t want = want_word(s, k, mov_off, stl_off);
            uint32_t cur = 0;
            if (phys_read_u32(fd, word_pa(work_pa, k), &cur) != 0) { err = 1; break; }
            if (cur != want) {
                written++;
                if (phys_write_u32(fd, word_pa(work_pa, k), want) != 0) err = 1;
            }
        }
        if (err) {
            /* failed ON: roll back to the saved words; the slot only once every word is back */
            pend = restore_words(fd, s, work_pa, &written);
            if (pend == 0u) {
                s->dirty = 0u;
                cs_err = cs_give_back(fd, s);
            }
        }
    }
    uint32_t n0 = 0, n4 = 0, a0 = 0, a4 = 0, slot = 0;
    phys_read_u32(fd, work_pa, &n0);
    phys_read_u32(fd, work_pa + 4u, &n4);
    phys_read_u32(fd, work_pa + S2_SW_OFF, &a0);
    phys_read_u32(fd, work_pa + S2_SW_OFF + 4u, &a4);
    phys_read_u32(fd, CS_PTR_NR_PA, &slot);
    sc3(6 /* close */, fd, 0, 0);

    s->apply_count++;
    if (!enable) {
        /* st=ok only when every saved word and the slot are back (or the slot is someone else's) */
        s->last_error_code = pend ? 12u : cs_err;
        lb_str(&l, pend ? " st=fail err=restore" : cs_err == 13u ? " st=fail err=cs_restore" :
                   cs_err == 11u ? " st=ok cs_err=moved" : " st=ok");
    } else if (!err) {
        s->active = 1u;
        s->last_error_code = 0u;
        lb_str(&l, " st=ok");
    } else {
        s->active = 0u;
        s->last_error_code = pend ? 6u : cs_err == 13u ? 13u : 5u;
        lb_str(&l, pend ? " st=write_err rb=fail" : " st=write_err rb=ok");
        if (cs_err == 13u) lb_str(&l, " cs_err=write");
        if (cs_err == 11u) lb_str(&l, " cs_err=moved");
    }
    if (lost) lb_str(&l, " cs_lost");
    lb_str(&l, " w=");
    lb_hex(&l, written);
    lb_str(&l, " saved=");
    lb_hex(&l, s->saved0);
    lb_ch(&l, '/');
    lb_hex(&l, s->saved4);
    lb_str(&l, " now=");
    lb_hex(&l, n0);
    lb_ch(&l, '/');
    lb_hex(&l, n4);
    lb_str(&l, " a60=");
    lb_hex(&l, a0);
    lb_ch(&l, '/');
    lb_hex(&l, a4);
    lb_str(&l, " cs=");
    lb_hex(&l, slot); /* the slot value read now */
    lb_ch(&l, '\n');
    lb_flush(&l);
}

__attribute__((visibility("default"))) void nr_on(int reason) {
    nr_apply(1, reason);
}

__attribute__((visibility("default"))) void nr_off(int reason) {
    nr_apply(0, reason);
}

__attribute__((visibility("default"))) void nr_cfg(int reason) {
    if (NR_BSS->magic == NR_STATE_MAGIC && NR_BSS->active) nr_apply(1, reason);
}
