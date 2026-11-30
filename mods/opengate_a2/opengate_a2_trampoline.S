.syntax unified
.thumb

/* Mod Loader v2 hook stubs: exact 12-byte position-independent prologue + jump back.
 * Note: core.c redirects the target to *_tramp but does not populate ml_orig_* slots,
 * so each stub must carry its own 12-byte prologue and return jump.
 */
.balign 4
.global ml_orig_xavc_size
.type ml_orig_xavc_size, %function
.thumb_func
ml_orig_xavc_size:
    .byte 0x2d, 0xe9, 0xf0, 0x41  /* push.w {r4, r5, r6, r7, r8, lr} */
    .byte 0xb6, 0xb0              /* sub sp, #0xd8 */
    .byte 0x00, 0xaf              /* add r7, sp, #0 */
    .byte 0x0c, 0x46              /* mov r4, r1 */
    .byte 0x15, 0x46              /* mov r5, r2 */
    ldr.w pc, [pc, #0]
.global ml_ret_xavc_size
ml_ret_xavc_size:
    .word 0x073b5135              /* 0x07144000 + 0x00271128 + 12 + 1 */

.balign 4
.global ml_orig_tkhd_emit
.type ml_orig_tkhd_emit, %function
.thumb_func
ml_orig_tkhd_emit:
    .byte 0x2d, 0xe9, 0xf8, 0x43  /* stmdb sp!, {r3-r9, lr} */
    .byte 0x05, 0x46              /* mov r5, r0 */
    .byte 0x00, 0xaf              /* add r7, sp, #0 */
    .byte 0x0c, 0x46              /* mov r4, r1 */
    .byte 0x00, 0x68              /* ldr r0, [r0, #0] */
    ldr.w pc, [pc, #0]
.global ml_ret_tkhd_emit
ml_ret_tkhd_emit:
    .word 0x079a4061              /* 0x07144000 + 0x00860054 + 12 + 1 */

/* Hook 1: libmpr.so +0x271128 (captured) — AviSeqCommon (w, h, flag) -> size_id lookup */
.global xavc_size_tramp
.type xavc_size_tramp, %function
.thumb_func
xavc_size_tramp:
    ldr ip, [sp, #0]
    push {r4, lr}
    sub sp, sp, #8
    str ip, [sp, #0]
    adr r4, ml_orig_xavc_size
    orr r4, r4, #1
    bl xavc_size_hook_c
    add sp, sp, #8
    pop {r4, pc}

/* Hook 2: libmpr.so +0x860054 (captured) — tkhd box emitter (r0 = trak/tkhd node, r1 = writer) */
.global tkhd_emit_tramp
.type tkhd_emit_tramp, %function
.thumb_func
tkhd_emit_tramp:
    push {r4, lr}
    adr r4, ml_orig_tkhd_emit
    orr r4, r4, #1
    bl tkhd_emit_hook_c
    pop {r4, pc}
