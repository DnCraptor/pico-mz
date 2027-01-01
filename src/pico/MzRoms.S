// SPDX-License-Identifier: GPL-3.0-or-later
// IPL и CGROM из sdcard/MZ, как есть. Пути задаёт CMakeLists.txt.
    .syntax unified
    .section .rodata.mz_roms, "a", %progbits

    .global mz_builtin_ipl
    .type mz_builtin_ipl, %object
    .balign 4
mz_builtin_ipl:
    .incbin MZ_IPL_ROM
    .size mz_builtin_ipl, . - mz_builtin_ipl
    .if (. - mz_builtin_ipl) != 2048
    .error "ipl.rom: 2048 bytes expected"
    .endif

    .global mz_builtin_cgrom
    .type mz_builtin_cgrom, %object
    .balign 4
mz_builtin_cgrom:
    .incbin MZ_CGROM_ROM
    .size mz_builtin_cgrom, . - mz_builtin_cgrom
    .if (. - mz_builtin_cgrom) != 2048
    .error "cgrom.rom: 2048 bytes expected"
    .endif
