# Sharp MZ-2000 machine core, stage 1

Base repository: DnCraptor/pico-mz, main at
`bbeaf0cc9b9b0d225db53923eeb76eb288eb954f`.

This stage is intentionally independent of Pico SDK and the inherited Korvet
platform layer. The existing `Main.cpp` refers to `Pal.h`, `Emulation.h` and
`src/pico` files that are absent in the base tree. No existing file is replaced
or modified. The top-level firmware build is not enabled by this stage.

## Native tests

```
cmake -S tests/mz2000 -B build-mz-host
cmake --build build-mz-host
ctest --test-dir build-mz-host --output-on-failure
```

Optional real Z80 smoke test, with a pinned fetch of floooh/chips:

```
cmake -S tests/mz2000 -B build-mz-cpu -DMZ_CPU_TEST=ON
cmake --build build-mz-cpu
ctest --test-dir build-mz-cpu --output-on-failure
```

For an offline build pass `-DMZ_CHIPS_INCLUDE_DIR=/path/to/chips/chips`
with `z80.h` from revision `7ef8776f637a6424ac615da64de6b968b06de791`.
The adapter owns the sole CHIPS_IMPL translation unit. The tests use synthetic
ROM and font data; no proprietary ROMs are distributed. The machine test was
executed with the native compiler. The CPU test and Pico firmware were not
executed in the preparation environment (dependency checkout unavailable).

## Machine interface

- 64 KiB RAM, 3 x 16 KiB graphics, 2 KiB text; IPL and font are caller-owned
  read-only arrays, each 2048 bytes. Do not allocate Machine on a Pico stack.
- `setRoms`, `powerOn`, then construct `Cpu` and call `run(ticks)` in batches.
  The machine clock advances for every requested tick, including bus stalls.
- `renderLine` outputs exactly 640 indexed pixels for each native scanline
  (200 lines). Palette bits are blue=1, red=2, green=4. Green monitor uses 0/4.
  Physical video timing, scaling, borders and OSD are platform responsibilities.
  Do not call rendering concurrently with writes; serialize or snapshot.
- IPL/normal mapping, graphics bank, 40/80 columns, plane mask and priority,
  blanking, keyboard matrix and NST/BST transitions are modeled. The initial
  RAM fill is deterministic zero, not a hardware power-on noise model.
- WAIT is modeled as a deferred bus transfer. It is not yet verified at the
  individual Z80 M-cycle level; the free window derives from measured timings
  reported by MZ-2K Player. The simplified 8255 behavior targets normal MZ-2000
  firmware configuration, not all modes of an arbitrary 8255 chip.

Remaining work: actual 8253, full PIO/8255 semantics as needed, cassette and
floppy controllers, ROM/media loading, host key mapping, audio output, hardware
video adaptation and platform loop. Validate boot and timing on actual ROMs.

## Cassette audio monitor regression

The `tape_monitor` test covers RDATA during playback and WDATA during
recording, mixed with PC2 at 48 kHz. It compares single-T-state and batched
execution, checks monitor muting during REC, and verifies that PB6 does not
expose WDATA. On hardware, Ctrl+Shift+F8 toggles both playback and recording audio.

## References / attribution

Machine behavior and measured timing based on MZ-2K Player by nezipop,
`js/mz.js`, revision `65e0b632bf55930fbe6ef9995eba6f7567a5b478`:
https://github.com/nezipop/mzplayer/blob/65e0b632bf55930fbe6ef9995eba6f7567a5b478/js/mz.js

MZ-2K Player MIT notice is retained in `MZPLAYER-LICENSE.txt` for the adapted
behavior. Also consulted MAME's BSD-3-Clause machine driver for corroboration:
https://github.com/mamedev/mame/blob/master/src/mame/sharp/mz2000.cpp

The optional CPU dependency is https://github.com/floooh/chips, zlib/libpng
license, copyright 2021 Andre Weissflog; its notice is in the dependency header.
