/* ConPutWriteStill interposition for WiFiSync: one trampoline per camera profile.
 *
 * At ON the mod (capture_hook_install in wifisync_mod.c) replaces the first 12
 * bytes of MprMonCtrl::ConPutWriteStill in the running libmpr.so (the offset
 * of the camera profile it selected: +0x008791A4 in 8.2.5.7, +0x00869D24 in
 * 8.2.6.0 (ILCE-6400 and ILCE-6100), +0x00869F18 in the ILCE-6400A 8.2.7.6,
 * +0x0084AA04 in the ILCE-7RM3A; the same 12 bytes in all five)
 * with a 12-byte Thumb jump to that profile's trampoline, and puts them back
 * at OFF.
 *
 *   +0  push.w {r4,r5,r6,r7,r8,lr}
 *   +4  mov    r5, r1
 *   +6  add    r7, sp, #0
 *   +8  mov    r4, r0
 *   +a  ldr    r1, [pc, #0x100]  (the word at +0x10C)
 *   +c  mov    r8, r5            <- resume here (+0x0C)
 *
 * Each trampoline saves the caller-saved registers, calls ws_hook_note()
 * (O(1) capture counter + timestamp), replays the overwritten prologue
 * (+0..+b) and resumes at +0x0C.
 *
 * The PC-relative load is replayed as a load through the word's address:
 * r1 gets the word at +0x10C as the running libmpr.so holds it. In the five
 * libmpr.so files (DT_TEXTREL) that word carries R_ARM_RELATIVE: the dynamic
 * linker added the load base to it, and it points at a log string that the
 * callee reads when the MprMonCtrl byte at [this+8] is non-zero. The
 * single-build packages and the first multi-profile one passed the raw file
 * word (each profile's literal_word) instead, a wrong pointer in that case.
 *
 * Both words of a trampoline hold reference-layout addresses (the resume
 * address with the Thumb bit); Mod Loader v2's RLC1 table shifts them by
 * (runtime libmpr base - reference), which is right on every body: the
 * loader finds libmpr.so by name.
 *
 * The trampolines and their table come from wifisync_camera_profiles.h
 * (generated from camera_profiles/<id>.json); ws_capture_hooks lists their
 * offsets from itself (Thumb bit included), in profile order, for the C side.
 */
.syntax unified
.thumb
.section .text

#include "wifisync_camera_profiles.h"

.macro WS_CAPTURE_TRAMPOLINE idx, litaddr, resume
.balign 4
.global ws_capture_hook_\idx
.hidden ws_capture_hook_\idx
.thumb_func
ws_capture_hook_\idx:
    push    {r0, r1, r2, r3, r12, lr}
    bl      ws_hook_note
    pop     {r0, r1, r2, r3, r12, lr}
    push.w  {r4, r5, r6, r7, r8, lr}
    mov     r5, r1
    add     r7, sp, #0
    mov     r4, r0
    ldr     r1, 1f
    ldr     r1, [r1]
    ldr.w   pc, 2f
.balign 4
1:  .word   \litaddr
2:  .word   \resume
.endm

/* Before the trampolines, so that every offset (Thumb bit included) is a
 * small positive word, never taken for a library address by pack_mod_v2. */
.balign 4
.global ws_capture_hooks
.hidden ws_capture_hooks
ws_capture_hooks:
WS_CAPTURE_OFFSETS

WS_CAPTURE_TRAMPOLINES

.section .note.GNU-stack,"",%progbits
