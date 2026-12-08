.syntax unified
.thumb
.section .text

.balign 4
.global mt_original_release
.hidden mt_original_release
.thumb_func
mt_original_release:
    push.w {r4,r5,r6,r7,r8,r9,r10,lr}
    sub sp, #0x20
    mov.w r8, #0x14
    movs r2, #1
    ldr.w pc, [pc, #0]
#ifdef TARGET_ILCE6400A
    .word 0x0659aea5
#elif defined(TARGET_ILCE6400_8257)
    .word 0x06309dcd
#elif defined(TARGET_ILCE7RM4A)
    .word 0x06773ef5   /* libObj.so + 0x625ef4 (ILCE-7RM4A 1.13) */
#elif defined(TARGET_ILCE7M3)
    .word 0x068a6de5
#elif defined(TARGET_A7C_203)
    .word 0x0633004d
#elif defined(TARGET_A6100)
    .word 0x06309d55   /* libObj.so + 0x5f1d54 (ILCE-6100 1.00) */
#else
    .word 0x06309d55
#endif

.balign 4
.global mt_original_press
.hidden mt_original_press
.thumb_func
mt_original_press:
    push.w {r4,r5,r6,r7,r8,r9,r10,lr}
    sub sp, #0x20
    mov.w r9, #0x14
    movs r2, #1
    ldr.w pc, [pc, #0]
#ifdef TARGET_ILCE6400A
    .word 0x0659afb1
#elif defined(TARGET_ILCE6400_8257)
    .word 0x06309ed9
#elif defined(TARGET_ILCE7RM4A)
    .word 0x06774001   /* libObj.so + 0x626000 (ILCE-7RM4A 1.13) */
#elif defined(TARGET_ILCE7M3)
    .word 0x068a6ef1
#elif defined(TARGET_A7C_203)
    .word 0x06330159
#elif defined(TARGET_A6100)
    .word 0x06309e61   /* libObj.so + 0x5f1e60 (ILCE-6100 1.00) */
#else
    .word 0x06309e61
#endif


#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
.balign 4
.global mt_original_tp_set
.hidden mt_original_tp_set
.thumb_func
mt_original_tp_set:
    stmdb sp!, {r4, r5, r6, r7, r8, lr}
    sub sp, #0x40
    add r7, sp, #0x10
    mov r6, r0
    mov r5, r1
    ldr.w pc, [pc, #0]
#ifdef TARGET_ILCE7M3
    .word 0x069f0a51
#elif defined(TARGET_A7C_203)
    .word 0x06481551
#endif
#endif

.section .note.GNU-stack,"",%progbits
