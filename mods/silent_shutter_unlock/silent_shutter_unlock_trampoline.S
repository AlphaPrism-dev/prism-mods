#if defined(TARGET_ILCE7M3_404)
/* ILCE-7M3 4.04 libObj.so (ref base 0x062c0000): ExcMgr evaluator +0xb3f520, strobe gate +0xaee45a. */
#define SILENT_RESUME_VA   0x06dff52d
#define SILENT_STROBE_VA   0x06dae45a
#define SILENT_EXC_R0      0xc046
#define SILENT_NO_DEFINH   1
#elif defined(TARGET_ILCE7RM4_120)
/* ILCE-7RM4 1.20 libObj.so (ref base 0x0614e000): ExcMgr evaluator +0xc5610c, strobe gate +0xb4239e. */
#define SILENT_RESUME_VA   0x06da4119
#define SILENT_STROBE_VA   0x06c9039e
#define SILENT_EXC_R0      0xc041
#define SILENT_NO_DEFINH   1
#elif defined(TARGET_ILCE7RM4A_113)
/* ILCE-7RM4A 1.13 libObj.so (ref base 0x0614e000): ExcMgr evaluator +0xc690c0, strobe gate +0xb55352. */
#define SILENT_RESUME_VA   0x06db70cd
#define SILENT_STROBE_VA   0x06ca3352
#define SILENT_EXC_R0      0xc041
#define SILENT_NO_DEFINH   1
#elif defined(TARGET_ILCE6400_8257)
#define SILENT_RESUME_VA   0x0698892d
#define SILENT_INH_TBL_VA  0x056918b8
#define SILENT_STROBE_VA   0x067d4e76
#define SILENT_EXC_R0      0xc0b6
#elif defined(TARGET_A7C_203)
#define SILENT_RESUME_VA   0x069a3d8d
#define SILENT_INH_TBL_VA  0x05692e98
#define SILENT_STROBE_VA   0x06865e34
#define SILENT_EXC_R0      0xc03a
#elif defined(TARGET_A6100)
#define SILENT_RESUME_VA   0x06988c3d
#define SILENT_INH_TBL_VA  0x056918b8
#define SILENT_STROBE_VA   0x067d4dfe
#define SILENT_EXC_R0      0xc0b6
#else
#define SILENT_RESUME_VA   0x069888ad
#define SILENT_INH_TBL_VA  0x056918b8
#define SILENT_STROBE_VA   0x067d4df6
#define SILENT_EXC_R0      0xc0b6
#endif

.syntax unified
.thumb
.section .text

.balign 4
.global silent_orig_check
.hidden silent_orig_check
.thumb_func
silent_orig_check:
    push.w {r4, r5, r6, r7, r8, lr}
    mov r4, r0
    movw r0, #SILENT_EXC_R0
    add r7, sp, #0
    ldr.w pc, [pc, #0]
    .word SILENT_RESUME_VA

#ifndef SILENT_NO_DEFINH
.balign 4
.global silent_get_inh_ref_tbl
.hidden silent_get_inh_ref_tbl
.thumb_func
silent_get_inh_ref_tbl:
    ldr r0, .Linh_ref_tbl
    bx lr
.align 2
.Linh_ref_tbl:
    .word SILENT_INH_TBL_VA
#endif

.balign 4
.global silent_get_strobe_gate
.hidden silent_get_strobe_gate
.thumb_func
silent_get_strobe_gate:
    ldr r0, .Lstrobe_gate
    bx lr
.align 2
.Lstrobe_gate:
    .word SILENT_STROBE_VA

.section .note.GNU-stack,"",%progbits
