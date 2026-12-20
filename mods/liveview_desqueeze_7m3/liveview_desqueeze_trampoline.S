/* LiveView Desqueeze 7M3 hook entries (three hooks) (ILCE-7M3 FW 4.04). Addresses are reference-layout addresses
 * (tools/native_camera/mlv2/reference_layout_ilce7m3.txt: libBizFw 0x05596000, libObj 0x062C0000);
 * Mod Loader v2 relocates the .word literals to the live library bases. */
.syntax unified
.thumb

.section .text.ds_tramp, "ax"

/* Hook 1: libBizFw VdfCh::setYUVLayout entry, +0x39464 (reference 0x055CF464), r0 = this, r1 = prm.
 * Original 14 bytes at +0x39464 (verified in libBizFw.so 5ae5eaf8...):
 *   b0b5      push {r4, r5, r7, lr}
 *   92b0      sub sp, #0x48
 *   04af      add r7, sp, #0x10
 *   0546      mov r5, r0
 *   0c46      mov r4, r1
 *   f3f7f0ea  blx 0x2ca50   (PLT OBJAVBBCBASECLASS::getPrintLevel, ARM)
 * The 12-byte jump ends inside the blx, so the hook covers all 14 bytes and resumes at +0x39472. */
.global ds_biz_hook
.thumb_func
ds_biz_hook:
    push {r4, lr}
    bl ds_biz_c
    pop {r4, pc}

/* Replay of the original prologue; the original epilogue returns to ds_biz_orig's caller. */
.global ds_biz_orig
.thumb_func
ds_biz_orig:
    push {r4, r5, r7, lr}
    sub sp, #0x48
    add r7, sp, #0x10
    mov r5, r0
    mov r4, r1
    ldr.w ip, 1f
    blx ip
    ldr.w ip, 2f
    bx ip
.align 2
1:  .word 0x055c2a50  /* libBizFw+0x2ca50 PLT getPrintLevel (ARM state) */
2:  .word 0x055cf473  /* resume at libBizFw+0x39472 (Thumb) */

/* Hook 2: libObj OBJRENDERER::ExecCommandSetYuvLayout send site, +0x2540FA (reference 0x065140FA).
 * Original 14 bytes at +0x2540FA (verified in libObj.so 1117453a...):
 *   3046      mov r0, r6
 *   6649      ldr r1, [pc, #0x198]   (literal 0x0059000e at +0x254298)
 *   07f11402  add.w r2, r7, #0x14    (message on the frame)
 *   2823      movs r3, #0x28
 *   adf61aef  blx 0x101f3c           (PLT ObjAvbbcCmn::OsalSndMsg, ARM)
 * ds_obj_c(this, msg) sends the message (or its split copies) and returns OsalSndMsg's result in r0; execution
 * resumes at +0x254108, which reads only r5 (source struct), never the message. */
.global ds_obj_hook
.thumb_func
ds_obj_hook:
    mov r0, r6
    add.w r1, r7, #0x14
    bl ds_obj_c
    ldr.w ip, 3f
    bx ip
.align 2
3:  .word 0x06514109  /* resume at libObj+0x254108 (Thumb) */

/* Hook 3: libObj OBJRENDERER live layout dispatcher entry, +0x2A2DA4 (reference 0x06562DA4).
 * Callers (exactly two BLs): 0x2A2F06 with r3 = 0xD (override cell, r2 = 0) and 0x2A335E with r2 = [obj+0x37]
 * contMode, r3 = [obj+0x38] target column ([obj+0x38] is recomputed by 0x2A2F88 only when [obj+0x36] != 0; the
 * constructor sets it to 0x0C). [sp] = 5th argument.
 * Original 14 bytes at +0x2A2DA4 (unique in libObj.so 1117453a...; the first 12 bytes occur 5 times):
 *   2de9f047  push.w {r4-r10, lr}
 *   84b0      sub sp, #0x10
 *   04af      add r7, sp, #0x10
 *   0546      mov r5, r0
 *   8846      mov r8, r1
 *   3c6a      ldr r4, [r7, #0x20]   (5th argument; same slot after the balanced push/pop below)
 * None is PC-relative. Resume at +0x2A2DB2 (mov sl, r2), which still needs r2 and r3. */
.global ds_col_hook
.thumb_func
ds_col_hook:
    push {r0, r1, r2, r3, ip, lr}      @ 24 bytes, keeps 8-byte alignment
    mov r0, r2
    mov r1, r3
    bl ds_col_c
    pop {r0, r1, r2, r3, ip, lr}
    push.w {r4, r5, r6, r7, r8, r9, r10, lr}
    sub sp, #0x10
    add r7, sp, #0x10
    mov r5, r0
    mov r8, r1
    ldr r4, [r7, #0x20]
    ldr.w ip, 4f
    bx ip
.align 2
4:  .word 0x06562db3  /* resume at libObj+0x2A2DB2 (Thumb) */
