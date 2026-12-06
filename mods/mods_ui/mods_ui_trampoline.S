.syntax unified
.thumb
.section .text

@ Replays the 12-byte prologue of InfraInput::SendAttachEvent (libObj.so + 0x860444,
@ reference VA 0x06578444) that the hook overwrites, then continues at +12 (Thumb).
@ Original: push {r4,r5,r7,lr}; sub sp,#16; mov r5,r1; add r7,sp,#16; mov r4,r2; ldr r1,[r1,#32]
.balign 4
.global mui_original_send
.hidden mui_original_send
.thumb_func
mui_original_send:
    push {r4, r5, r7, lr}
    sub sp, #16
    mov r5, r1
    add r7, sp, #16
    mov r4, r2
    ldr r1, [r1, #32]
    ldr.w pc, [pc, #0]
#if defined(TARGET_ILCE6400_8257)
    .word 0x065784c1
#elif defined(TARGET_A7C_203)
    .word 0x065da49d
#else
    .word 0x06578451
#endif

.section .note.GNU-stack,"",%progbits
