/* SPDX-License-Identifier: GPL-3.0-or-later
 * MZ RGB111: exact pair LUT, planar TMDS, no SIO/interpolator accesses.
 * r0 = table, r1 = packed row, r2 = output, r3 = number of pairs.
 * Caller passes 320 or 400 pairs, both divisible by 4.
 * Same ABI and transitions as the portable MzTmds.h implementation.
 */
#if defined(__ARM_ARCH_8M_MAIN__) && defined(__thumb__)
.syntax unified
.cpu cortex-m33
.thumb
.section .time_critical.mz_tmds_encode_pairs_m33,"ax",%progbits
.align 2
.global mz_tmds_encode_pairs_m33
.type mz_tmds_encode_pairs_m33,%function
.thumb_func
mz_tmds_encode_pairs_m33:
    push.w {r4-r11, lr}
    add.w r4, r2, r3, lsl #2       /* green lane */
    add.w r5, r4, r3, lsl #2       /* red lane */
    add.w r6, r1, r3               /* input end */
    mov.w r7, #0x08000000          /* zero disparity: 128 << 20 */
    mov r8, r7
    mov r9, r7
    mov.w r12, #0x11
.macro mz_pair
    ldrb.w r10, [r1], #1
    and.w r11, r10, #0x11
    orr.w r11, r11, r7, lsr #20
    ldr.w r7, [r0, r11, lsl #2]
    and.w r11, r12, r10, lsr #2
    orr.w r11, r11, r8, lsr #20
    ldr.w r8, [r0, r11, lsl #2]
    and.w r11, r12, r10, lsr #1
    orr.w r11, r11, r9, lsr #20
    ldr.w r9, [r0, r11, lsl #2]
    ubfx r11, r7, #0, #20
    str.w r11, [r2], #4
    ubfx r11, r8, #0, #20
    str.w r11, [r4], #4
    ubfx r11, r9, #0, #20
    str.w r11, [r5], #4
.endm
1:
    .rept 4
    mz_pair
    .endr
    cmp r1, r6
    bne.w 1b
    pop.w {r4-r11, pc}
.size mz_tmds_encode_pairs_m33, .-mz_tmds_encode_pairs_m33
#endif
