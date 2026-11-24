.syntax unified
.thumb
.section .text

.balign 4
.global tagger_orig_set_tags
.hidden tagger_orig_set_tags
.thumb_func
tagger_orig_set_tags:
    push.w {r4, r5, r6, r7, r8, lr}
    sub sp, #16
    mov r5, r1
    ldr r1, .Ldelta
    mov r4, r0
    ldr.w pc, [pc, #0]
    .word 0x066b9461
.balign 4
.Ldelta:
    .word 0x006cf442

.section .note.GNU-stack,"",%progbits
