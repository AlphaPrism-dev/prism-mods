.syntax unified
.thumb

/* Mod Loader v2 hook slots (patched at load time with original code + jump back) */
.global ml_orig_tkhd
.type ml_orig_tkhd, %function
ml_orig_tkhd:
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop

.global ml_orig_stsd
.type ml_orig_stsd, %function
ml_orig_stsd:
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop

.global ml_orig_encopen
.type ml_orig_encopen, %function
ml_orig_encopen:
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop

/* Hook at libmpr.so +0x8612AC (captured camera build; the 2.00 updater build has it at +0x87072C) (r0=model, r1=w_16_16, r2=h_16_16, r3=kind) */
.global tkhd_hook_tramp
.type tkhd_hook_tramp, %function
.thumb_func
tkhd_hook_tramp:
    ldr ip, [sp, #0]
    push {r4, lr}
    sub sp, sp, #8
    str ip, [sp, #0]
    adr r4, ml_orig_tkhd
    orr r4, r4, #1
    bl xavc_size_hook_c
    add sp, sp, #8
    pop {r4, pc}
