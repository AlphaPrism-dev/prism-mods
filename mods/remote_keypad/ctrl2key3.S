@ Remote keypad v3 for PC Remote, ILCE-6400 FW 2.00 (8.2.5.7), libInfraRemote.so sha256 5e4685fb...662b.
@
@ Replaces, in place, the 274-byte body of InfraRemoteUsb::CtrlCode2InputKey(ushort code, schar value)
@ (file 0xb522, single caller: actionControlDevice 0xb8e4). Linked at its real address 0xb522; every
@ reference is pc-relative, so it runs at any page-aligned load base.
@
@  1. Stock codes: the same lookup as stock (table below, byte-for-byte the stock mapping, proven for the
@     65,523 other codes x 6 values by verify_c2k3.py). Returns the remote index; actionControlDevice goes on
@     exactly as stock.
@  2. Keypad codes 0xD2F1-0xD2FD: the body input is posted straight to InfraInput (queue 0x7A0020, msg
@     0x016A8471, 16 bytes {phys, 0, state, 0}) -- the post that SendEvtToInput 0x98d0 makes after its
@     table lookup, minus the lookup. No remote index, no heap table, no tbh edit: the mapping lives in
@     this text only, so it survives USB reconnects (the heap copy is rebuilt, the text is not).
@     Returns 0, so actionControlDevice takes its stock "no index" exit.
@       keys:   value 1 -> press then release in this call; any other value -> nothing (libgphoto2 2,1 = one click)
@       wheels: value v (signed byte, -128..127) -> |v| detents, each {+-24} then {0}: the exact pair of
@               messages the physical control wheel produces (traced in QEMU, E0825).
@  3. adv_hook: called from MakeSupportedCodeList (0xd28c, was blx memcpy) to copy the stock control
@     list and append the keypad codes, so SDIOGetExtDeviceInfo (0x9202) advertises them.
    .syntax unified
    .equ NKP, 13
    .thumb
    .text
    .hword 0xbf00                   @ link-time filler: the section starts at 0xb520, the body at 0xb522
    .global ctrl2key
    .type ctrl2key, %function
    .thumb_func
ctrl2key:
    uxth    r0, r0
    sub     r2, r0, #0xD200
    subs    r2, #0xF1               @ r2 = code - 0xD2F1
    cmp     r2, #(NKP - 1)
    bls     keypad
    subs    r3, r2, #(0xC0 - 0xF1)  @ r3 = code - 0xD2C0
    cmp     r3, #0x19
    bhi     rows
    adr     r2, bytetab             @ 0xD2C0-0xD2D9: one index for every value
    ldrb    r0, [r2, r3]
    bx      lr
rows:
    adr     r2, stock
1:  ldrh    r3, [r2], #4
    cbz     r3, 2f
    cmp     r3, r0
    bne     1b
    ldrb    r0, [r2, #-2]
    cmp     r1, #0
    it      gt
    ldrbgt  r0, [r2, #-1]
    bx      lr
2:  movs    r0, #0
    bx      lr

keypad:                             @ r1 = value (sign-extended byte), r2 = code - 0xD2F1
    push    {r3, r4, r5, r6, r7, lr}
    adr     r3, phys
    ldrh    r4, [r3, r2, lsl #1]    @ body input (low half)
    movs    r5, #1                  @ state of the "down" message
    movs    r6, #1                  @ number of down/up pairs
    cmp     r2, #(NKP - 2)
    blo     key                     @ the last two codes are the wheels
    orr     r4, r4, #0x10000000
    movs    r5, #24                 @ one detent (value of one physical notch)
    cmp     r1, #0
    beq     9f
    bgt     3f
    negs    r5, r5
    negs    r1, r1
3:  mov     r6, r1                  @ |value| <= 128 (signed byte)
    b       4f
key:
    cmp     r1, #1                  @ key: value 1 only
    bne     9f
4:  mov     r7, r5
    bl      post
    movs    r7, #0
    bl      post
    subs    r6, #1
    bne     4b
9:  movs    r0, #0
    pop     {r3, r4, r5, r6, r7, pc}

@ post: r4 = phys, r7 = state. Same calls and message layout as SendEvtToInput 0x98fc-0x9930.
post:
    push    {r0, lr}                @ [sp] = message pointer slot
    mov     r1, sp
    ldr     r0, =0x7A0020
    movs    r2, #0x10
    movs    r3, #1
    blx     osal_valloc_msg_wait
    cbnz    r0, 5f
    ldr     r1, [sp]                @ message
    movs    r2, #0
    str     r4, [r1]                @ phys
    str     r2, [r1, #4]
    str     r7, [r1, #8]            @ state / signed detent value
    str     r2, [r1, #12]
    ldr     r3, =0x016A8471
    str     r3, [r1, #-4]           @ message id
    ldr     r0, =0x7A0020
    blx     osal_snd_msg
5:  pop     {r0, pc}

@ adv_hook(dst, src, nbytes): memcpy, then append the keypad codes after the copied stock codes.
@ MakeSupportedCodeList allocated (n + 1 + NKP) zeroed halfwords when this hook is installed.
    .global adv_hook
    .thumb_func
adv_hook:
    push    {r4, lr}
    add     r4, r0, r2
    blx     memcpy
    movw    r2, #0xD2F1
    movs    r3, #NKP
6:  strh    r2, [r4], #2
    adds    r2, #1
    subs    r3, #1
    bne     6b
    pop     {r4, pc}

    .ltorg
bytetab:                            @ 0xD2C0 + i -> remote index (stock)
    .byte 0x00, 0x0D, 0x0E, 0x01, 0x02, 0x00, 0x00, 0x00   @ C0 C1 S1 C2 S2 C3 AEL C4 AFL C5-C7 none
    .byte 0x14, 0x05, 0x00, 0x20, 0x20, 0x21, 0x22, 0x23   @ C8 movie C9 FEL CA - CB CC mag CD-CF arrows
    .byte 0x24, 0x25, 0x27, 0x28, 0x00, 0x00, 0x00, 0x00   @ D0 right D1 MF D2 AF/MF hold D3 PS cancel D4-D7
    .byte 0x00, 0x29                                       @ D8 - D9 AWBL
    .balign 2
stock:                              @ code, index if value <= 0, index if value > 0 (stock mapping)
    .hword 0x5007; .byte 0x08, 0x09
    .hword 0x5010; .byte 0x03, 0x04
    .hword 0xD200; .byte 0x06, 0x07
    .hword 0xD20D; .byte 0x0F, 0x10
    .hword 0xD21E; .byte 0x0A, 0x0B
    .hword 0x0000
phys:                               @ 0xD2F1 + i -> body input; the last two are wheels (0x10000000 | value)
    .hword 0x01AB                   @ D2F1 MENU          KEY_TACT_MENU
    .hword 0x7095                   @ D2F2 Fn            KEY_TACT_FN
    .hword 0x0066                   @ D2F3 C1            KEY_TACT_CUSTOM
    .hword 0x01F8                   @ D2F4 C2 / Delete   KEY_TACT_DELETE
    .hword 0x01AC                   @ D2F5 Enter         KEY_TACT_ENTER
    .hword 0x01F7                   @ D2F6 Playback      KEY_TACT_PLAY
    .hword 0x0003                   @ D2F7 Up            KEY_TACT_UP
    .hword 0x0030                   @ D2F8 Down          KEY_TACT_DOWN
    .hword 0x0015                   @ D2F9 Left          KEY_TACT_LEFT
    .hword 0x01AF                   @ D2FA Right         KEY_TACT_RIGHT
    .hword 0x01F9                   @ D2FB DISP          KEY_TACT_DISP
    .hword 0x0016                   @ D2FC control wheel KEY_OTHER_WHEEL  0x10000016 (signed detents)
    .hword 0x0017                   @ D2FD control dial  KEY_OTHER_WHEEL2 0x10000017 (signed detents)
end:
