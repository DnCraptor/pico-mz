#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate an original IPL-style MZT boot diagnostic, without external ROMs."""
import argparse
from pathlib import Path

# DI; LD SP,BFFF; LD A,FF; OUT (E0),A; LD A,58; OUT (E2),A;
# LD A,80; OUT (E8),A; LD A,03; OUT (F7),A; LD A,04; OUT (F6),A;
# LD A,00; OUT (F4),A; LD HL,C000; LD DE,C001; LD BC,3E7F;
# LD (HL),55; LDIR; HALT; JR -3 (halt again).
code = bytes.fromhex("f3 31 ff bf 3e ff d3 e0 3e 58 d3 e2 3e 80 d3 e8 "
                     "3e 03 d3 f7 3e 04 d3 f6 3e 00 d3 f4 21 00 c0 "
                     "11 01 c0 01 7f 3e 36 55 ed b0 76 18 fd")
body = code.ljust(256, b"\x00")
header = bytearray(128)
header[0] = 1
header[1:17] = b"MZ VIDEO TEST".ljust(16, b"\r")
header[0x12:0x14] = len(body).to_bytes(2, "little")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
args = parser.parse_args()
args.output.write_bytes(header + body)
