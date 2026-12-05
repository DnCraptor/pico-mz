#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate an original IPL-style MZT exercising graphics, PIT and beeper."""
import argparse
from pathlib import Path

# Same screen setup and green-plane fill as make_boot_tape.py.
video = bytes.fromhex("f3 31 ff bf 3e ff d3 e0 3e 58 d3 e2 3e 80 d3 e8 "
                      "3e 03 d3 f7 3e 04 d3 f6 3e 00 d3 f4 21 00 c0 "
                      "11 01 c0 01 7f 3e 36 55 ed b0")
# Close video window. Counter 0, mode 2, LSB, divisor 32.
# Poll E4; set PC2 when count >= 17, otherwise clear PC2 (8255 BSR).
# Tone = 31250 / 32 = 976.5625 Hz; no software delay loops or HLE.
sound = bytes.fromhex("3e 00 d3 e8 3e 14 d3 e7 3e 20 d3 e4 "
                      "db e4 fe 11 3e 04 38 01 3c d3 e3 18 f3")
body = (video + sound).ljust(256, b"\x00")
header = bytearray(128)
header[0] = 1
header[1:17] = b"MZ PIT SOUND".ljust(16, b"\r")
header[0x12:0x14] = len(body).to_bytes(2, "little")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
args = parser.parse_args()
args.output.write_bytes(header + body)
