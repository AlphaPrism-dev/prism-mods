.syntax unified
.thumb
.section .text

.balign 4
.global live_original_event_push
.hidden live_original_event_push
.thumb_func
live_original_event_push:
    push.w {r4, r5, r6, r7, r8, lr}
    sub sp, #16
    mov r4, r0
    add r7, sp, #8
    mov r0, r1
    ldr.w pc, [pc, #0]
.global live_resume_event_push
.hidden live_resume_event_push
live_resume_event_push:
#ifdef TARGET_A6400_V1
    .word 0x0655a5a5
#else
    /* Both ILCE-6400 Ver.2.00 (live/captured) and ILCE-6100 Ver.1.00 resume at libObj + 0x842535. */
    .word 0x0655a535
#endif

/* Ends the literal's "$d" mapping-symbol region. Without it some linkers place the payload
 * straight after the word, so the packer's relocation scan swallows the payload into one data
 * region and the resume address is never relocated (clang/lld, macOS build). Never called. */
.balign 4
.global live_original_render_end
.hidden live_original_render_end
.thumb_func
live_original_render_end:
    push.w {r4, r5, r6, r7, r8, r9, r10, lr}
    add.w r8, r0, #8
    add r7, sp, #0
    mov r4, r0
    ldr.w pc, [pc, #0]
.global live_resume_render_end
.hidden live_resume_render_end
live_resume_render_end:
    .word 0x00000000
.balign 4
.global live_original_ppf_submit
.hidden live_original_ppf_submit
.thumb_func
live_original_ppf_submit:
    push.w {r4, r5, r6, r7, r8, lr}
    sub sp, #0x10
    mov r5, r0
    add r7, sp, #0x10
    ldr r3, [r0, #0x30]
    ldr.w pc, [pc, #0]
.global live_resume_ppf_submit
.hidden live_resume_ppf_submit
live_resume_ppf_submit:
    .word 0x00000000
.global live_p_view_mgr_slot
.hidden live_p_view_mgr_slot
live_p_view_mgr_slot:
    .word 0x00000000
.global live_id_gen_get_slot
.hidden live_id_gen_get_slot
live_id_gen_get_slot:
    .word 0x00000000
.global live_pa_to_va_slot
.hidden live_pa_to_va_slot
live_pa_to_va_slot:
    .word 0x00000000

.balign 4
.global live_trampoline_end
.hidden live_trampoline_end
.thumb_func
live_trampoline_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
