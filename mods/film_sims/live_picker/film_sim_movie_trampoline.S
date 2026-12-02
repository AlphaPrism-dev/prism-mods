/* Movie CC dispatcher replay for the MovieFilmSims container (BM-3.5).
 *
 * The 12 stock bytes at MOVIE_CC_DISPATCH_VA are
 *   70b5        push {r4, r5, r6, lr}
 *   0546        mov  r5, r0
 *   0c46        mov  r4, r1
 *   44f5a4fa    bl   0x63ad4418        (PC-relative: -0x2bbab8 from PC 0x63d8fed0; the raw
 *                                            imm10:imm11:0 field 0x144548 is not the offset --
 *                                            I1/I2 sign extension is applied as in
 *                                            build_movie_macos.sh's decoder)
 *   2846        mov  r0, r5
 * and the resume at +12 is `mov r1, r4`.
 *
 * The `bl` is PC-relative and this code runs from the loader-allocated mod mapping, so replaying
 * those bytes here would call a different address (E9256/E9275). The replay instead calls the
 * decoded absolute callee through r12 and then jumps to the recorded resume address.
 *
 * MOVIE_CC_CALLEE_LO/HI and MOVIE_CC_RESUME_VA come from the build script, which decodes the BL
 * from the emitted MOVIE_CC_HOOK_ORIG and refuses anything that is not a Thumb-2 BL or whose
 * resume is not dispatch + 12. */
.syntax unified
.thumb
.section .text

.balign 4
.global movie_original_cc
.hidden movie_original_cc
.thumb_func
movie_original_cc:
    push.w {r4, r5, r6, lr}
    mov r5, r0
    mov r4, r1
    movw r12, #MOVIE_CC_CALLEE_LO
    movt r12, #MOVIE_CC_CALLEE_HI
    orr.w r12, r12, #1          /* Thumb bit: `blx Rm` switches to ARM without it */
    blx r12
    mov r0, r5
    ldr.w pc, [pc, #0]
    .word MOVIE_CC_RESUME_VA

/* Ends the literal's "$d" region so the linker does not fold it into a data region. Never
 * called. */
.balign 4
.global movie_trampoline_end
.hidden movie_trampoline_end
.thumb_func
movie_trampoline_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
