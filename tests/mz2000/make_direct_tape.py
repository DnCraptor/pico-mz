#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a two-record MZT to test Alt+Enter with nonzero load and entry."""
import argparse
from pathlib import Path


def record(name, load, entry, body):
    header = bytearray(128)
    header[0] = 1
    header[1:18] = name.encode('ascii').ljust(17, b'\r')
    for offset, value in ((0x12, len(body)), (0x14, load), (0x16, entry)):
        header[offset:offset+2] = value.to_bytes(2, 'little')
    return bytes(header) + body


# Four HALTs at the load address: a successful start at 7004h is essential.
# Same original green-plane diagnostic as make_boot_tape.py.
code = bytes.fromhex('76 76 76 76 f3 31 ff bf 3e ff d3 e0 3e 58 d3 e2 '
                     '3e 80 d3 e8 3e 03 d3 f7 3e 04 d3 f6 3e 00 d3 f4 '
                     '21 00 c0 11 01 c0 01 7f 3e 36 55 ed b0 76 18 fd')
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
args = parser.parse_args()
with args.output.open('xb') as output:
    output.write(record('DIRECT VIDEO', 0x7000, 0x7004, code.ljust(256, b'\0')))
    output.write(record('SECOND RECORD', 0x9000, 0x9000, b'\x76'))
