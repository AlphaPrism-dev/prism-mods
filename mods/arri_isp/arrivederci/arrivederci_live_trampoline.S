.syntax unified
.thumb
.section .text

.balign 4
.global arri_original_event_push
.hidden arri_original_event_push
.thumb_func
arri_original_event_push:
    push.w {r4, r5, r6, r7, r8, lr}
    sub sp, #16
    mov r4, r0
    add r7, sp, #8
    mov r0, r1
    ldr.w pc, [pc, #0]
#ifdef TARGET_ILCE6400_V1
    .word 0x0655a5a5
#else
    /* ILCE-6400 Ver.2.00 (live/captured) resumes at libObj + 0x842535. */
    .word 0x0655a535
#endif

.balign 4
.global arri_original_osd_draw
.hidden arri_original_osd_draw
.thumb_func
arri_original_osd_draw:
    /* Replay 12-byte prologue of ux::gfxeng::GraphicsEngine::renderFrame (0x0630b400):
     *   b0 b5        push {r4, r5, r7, lr}
     *   04 46        mov  r4, r0
     *   82 b0        sub  sp, #8
     *   00 af        add  r7, sp, #0
     *   4b f0 3c f8  bl   0x06356484 (GraphicsSystem slot +0x0C, 0 args)
     * Then resume at 0x0630b40d (Thumb). Both literals live in libObj.so and are
     * relocated automatically by pack_mod_v2 --reloc-layout.
     */
    push {r4, r5, r7, lr}
    mov r4, r0
    sub sp, #8
    add r7, sp, #0
    ldr.w r3, 1f
    blx r3
    ldr.w pc, 2f
.balign 4
1:  .word 0x06356485
2:  .word 0x0630b40d

.section .note.GNU-stack,"",%progbits
