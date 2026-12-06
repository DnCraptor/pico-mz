#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate three original S-BASIC programs in one MZT (no external ROMs)."""
import argparse
import struct
from pathlib import Path


def record(name):
    # MZ-1Z001 intermediate code: inclusive line length (LE16), line number,
    # PRINT token 80 88, quoted ASCII, CR, followed by a zero-length line.
    text = b'\x80\x88"' + name + b'"\r'
    body = struct.pack('<HH', len(text) + 4, 10) + text + b'\0\0'
    header = bytearray(128)
    header[0] = 2  # S-BASIC text, not IPL machine code
    header[1:18] = name.ljust(17, b'\r')
    struct.pack_into('<HHH', header, 0x12, len(body), 0x545c, 0)
    return header + body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    with args.output.open('xb') as f:
        f.write(b''.join(record(name) for name in (b'FIRST', b'SECOND', b'THIRD')))


if __name__ == '__main__':
    main()
