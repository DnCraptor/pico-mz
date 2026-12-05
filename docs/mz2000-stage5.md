# MZ-2000 stage 5: PIT and beeper

Hardware reference: `mamedev/mame`, `src/mame/sharp/mz2000.cpp` and
`src/devices/machine/pit8253.cpp`; `nezipop/mzplayer`, `js/mz.js` and
`js/pit8253.js` (see the existing MIT notice in tests/mz2000).

The 8253 is driven by Z80 T-states, including wait states. A free-running
/128 divider clocks channel 0 at 31.25 kHz; the falling edges of OUT0
and OUT1 clock the following channels. F0h-F3h pulse gates 0 and 1.
E4h-E7h are the three counters and control port. No PIT interrupt is
connected. A cold reset clears the timer; NST/BST reset the CPU only.
Modes 0-5, valid packed BCD, binary zero counts, latch and byte accesses
are implemented. Invalid BCD digits, undefined count=1 in modes 2/3,
and sub-clock timing of GATE/control signals are not hardware-verified.

The 8255 PC2 bit is independent of the timer. Each CPU tick spans three
units of a 250-unit PCM window, producing exactly 48000 samples per
4 million ticks. Integrate the high-time, split the boundary tick and
remove DC before delivering signed 16-bit mono samples. The existing
HDMI ring transmits identical left/right samples. `MZ_HDMI_AUDIO=OFF`
restores video-only operation; both timing options derive CTS from the
selected pixel clock. Real-time CPU throughput, audio underruns and HDMI
scanline deadlines with data islands enabled require hardware testing.

Generate the diagnostic and copy it as `/mz/boot.mzt` to the SD card:

    python tests/mz2000/make_sound_tape.py boot-sound.mzt

The original IPL reads the tape and starts the program. The screen is
striped as in the video diagnostic. The program polls counter 0 in mode 2
with divisor 32, setting/clearing PC2 on opposite halves of the period.
Expected tone is 31250/32 = 976.5625 Hz at nominal emulated speed. F11
restarts the IPL; F10 reloads the selected tape. No external program or
ROM is embedded in this test file. The firmware still needs the user's
IPL and CGROM.

Host tests: `pit`, `beeper`, and the optional `cpu` integration test.
