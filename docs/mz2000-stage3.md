# Stage 3: read-only cassette bring-up

Copy a single MZT/MZF (128-byte header + exactly the declared nonzero body
length) to `/mz/boot.mzt` or `/mz/boot.mzf` on SD. MZT wins if both exist.
The tape is inserted at boot; F10 while running reloads/ejects the fixed-name
image, F11 cold-resets the machine and rewinds the cassette. Press C in the
IPL menu if needed. The original IPL must perform its own loading and NST;
there is no direct RAM injection or ROM patch.

Signals: E0 PA0..3 rising edges REW/FF/PLAY/STOP (STOP wins), E1 PB6 RDATA,
PB5 cassette present active low, PB4 write protection, PB3 end active low.
PA5/6 active-low auto-rewind / auto-play after rewind are supported for this
single file; APSS, recording, multi-file tapes, WAV and a tape browser are
not implemented. Rewind and FF run at 8x. Pulses use the measured 4 MHz
T-state lengths from MZ-2K Player: short 667+660, long 1332+1330. Header and
body both have a leader, tape mark, two copies, start bits and 16-bit
popcount checksum (MSB first). The image is stored once, not expanded into
pulses. The caller owns the immutable tape image during playback.

Reference: https://github.com/nezipop/mzplayer/blob/65e0b632bf55930fbe6ef9995eba6f7567a5b478/js/tape.js
MIT notice: tests/mz2000/MZPLAYER-LICENSE.txt. Only the pulse format and
observable deck semantics were used; no ROM binaries are included.

Optional diagnostic tape: `tests/mz2000/make_boot_tape.py boot.mzt` generates
an original 256-byte machine-code body with load/start 0000h, suitable for
an IPL-style boot. The code selects green plane 3 and fills its 16000
visible bytes with 55h, then halts with interrupts disabled. Vertical
stripes indicate that the IPL actually loaded and started the body.

Native tests: machine, input, tape (and cpu with MZ_CPU_TEST=ON). The tape
test checks every pulse of a small image through the Machine I/O interface,
not just parser output. Original-ROM tape loading and RP2350 timing still
require hardware validation. PIT, FDC, audio, and other platform ports remain
pending. Do not infer general MZT compatibility from an IPL-style test.
