# First RP2350 firmware (stage 2)

This is a boot bring-up, not the finished emulator. Only RP2350 HDMI-DVI is
selected in this stage. Main.cpp is kept as the donor for the later menu,
audio, gamepad, PSRAM and platform settings integration; it is not compiled.
The default board is murmulator2; use -DPICO_BOARD=murmulator for M1.

Build with Pico SDK 2.2.0, from the root (fresh build directory):

    cmake -S . -B build-mz-p2 -DPICO_BOARD=murmulator2 -DCMAKE_BUILD_TYPE=Release
    cmake --build build-mz-p2 --parallel

If the host tests already fetched chips, reuse that checkout by adding
-DMZ_CHIPS_INCLUDE_DIR=<absolute path to build-mz-host/_deps/chips-src/chips>.
Otherwise CMake fetches the same pinned revision as stage 1.

SD card (FAT):

    /mz/ipl.rom       2048 bytes
    /mz/cgrom.rom     2048 bytes

Use your own MZ-2000 ROM dumps. MAME lists the IPL as mz20ipl.bin
(CRC32 d7ccf37f); its font.bin (CRC32 6ae6ce8e) is marked BAD_DUMP,
so prefer a verified original CGROM. Rename the files to the names above.
The firmware checks size and read success, not identity/checksum.
No ROM binaries are distributed in this patch.

F10 retries SD/ROM loading when stopped. F11 cold-resets the machine;
F12 selects green/colour monitor. Ctrl+Alt+Del reboots the Pico.
One USB boot keyboard and PS/2 keyboard are supported by the initial input
adapter (hardware validation pending). Esc is mapped to BREAK.

Core 0 runs the emulated CPU in 1 ms slices and composes 640x200 RGB222
frames. Core 1 runs the inherited 800x600 HDMI driver with line doubling.
The single 128000-byte framebuffer may tear; no PSRAM is required by the
machine/framebuffer. Rendering and CPU access to machine VRAM are on core 0.
The 4 MHz timing target is not a measured performance result.

PIT, cassette, FDC, local/HDMI sound, menus, RP2040 and other video paths
remain to be implemented or integrated. The original IPL may wait for an
unimplemented device; IPL menu appearance is the first hardware test goal,
not a confirmed result. Missing ROMs show a diagnostic on HDMI.
