@ Table-driven replacement for InfraRemoteUsb::CtrlCode2InputKey(unsigned short code, signed char value)
@ (libInfraRemote.so, ILCE-6400 FW 2.00 / 8.2.5.7, file 0xb522, 274 bytes). Written in place over the
@ original body; position independent (pc-relative, alignment-agnostic). Same contract as the original: r0 = control code,
@ r1 = value (sign-extended byte), returns the remote index in r0 (0 = none). Leaf, no stack.
@ Each row: .hword code, .byte index_if_value<=0, index_if_value>0.
    .syntax unified
    .thumb
    .text
    .global ctrl2key
    .type ctrl2key, %function
    .thumb_func
ctrl2key:
    uxth    r0, r0
here:
    mov     r2, pc                      @ Thumb: this instruction's address + 4, no word alignment,
    adds    r2, #(table - here - 4)     @ so the body works at the 2-mod-4 address 0xb522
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
table:                                  @ rows are 4 bytes, halfword aligned is enough
    @ stock rows (byte-for-byte the original mapping)
    .hword 0x5007; .byte 0x08, 0x09     @ F-number -/+
    .hword 0x5010; .byte 0x03, 0x04     @ exposure compensation -/+
    .hword 0xD200; .byte 0x06, 0x07     @ flash compensation -/+
    .hword 0xD20D; .byte 0x0F, 0x10     @ shutter speed -/+
    .hword 0xD21E; .byte 0x0A, 0x0B     @ ISO -/+
    .hword 0xD2C1; .byte 0x0D, 0x0D     @ S1
    .hword 0xD2C2; .byte 0x0E, 0x0E     @ S2
    .hword 0xD2C3; .byte 0x01, 0x01     @ AEL
    .hword 0xD2C4; .byte 0x02, 0x02     @ AFL
    .hword 0xD2C8; .byte 0x14, 0x14     @ PC movie rec
    .hword 0xD2C9; .byte 0x05, 0x05     @ FEL
    .hword 0xD2CB; .byte 0x20, 0x20     @ focus magnifier
    .hword 0xD2CC; .byte 0x20, 0x20     @ focus magnifier cancel
    .hword 0xD2CD; .byte 0x21, 0x21     @ remote up
    .hword 0xD2CE; .byte 0x22, 0x22     @ remote down
    .hword 0xD2CF; .byte 0x23, 0x23     @ remote left
    .hword 0xD2D0; .byte 0x24, 0x24     @ remote right
    .hword 0xD2D1; .byte 0x25, 0x25     @ MF adjust
    .hword 0xD2D2; .byte 0x27, 0x27     @ AF/MF hold
    .hword 0xD2D3; .byte 0x28, 0x28     @ pixel-shift cancel
    .hword 0xD2D9; .byte 0x29, 0x29     @ AWB lock
    @ keypad rows (v2): new codes -> remote indices. 0x1A-0x1F are absent from the stock
    @ PhyKeyConfig(0x1A) table, so a stale text patch (heap re-created at reconnect) sends nothing;
    @ 0x13/0x15/0x26 are present but their KEY_REMOTE codes have no viewUnified2 subscriber.
    .hword 0xD2F1; .byte 0x1A, 0x1A     @ MENU
    .hword 0xD2F2; .byte 0x1B, 0x1B     @ Fn
    .hword 0xD2F3; .byte 0x1C, 0x1C     @ C1
    .hword 0xD2F5; .byte 0x1D, 0x1D     @ Center / Enter
    .hword 0xD2F6; .byte 0x1E, 0x1E     @ Playback
    .hword 0xD2F7; .byte 0x1F, 0x1F     @ body Up
    .hword 0xD2F8; .byte 0x13, 0x13     @ body Down
    .hword 0xD2F9; .byte 0x15, 0x15     @ body Left
    .hword 0xD2FA; .byte 0x26, 0x26     @ body Right
    .hword 0x0000
