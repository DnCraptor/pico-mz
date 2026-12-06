#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert a clean 40x2x16x256 D88 to CPC DSK/EDSK for an A/B boot test.
Preserves physical sector order, CHRN and bytes (no bus inversion). Rejects
other geometries, concatenated images, protection/errors and sector copies.
"""
import argparse
import struct
from pathlib import Path


def convert(data, extended):
    def u16(p):
        return struct.unpack_from('<H', data, p)[0]

    def u32(p):
        return struct.unpack_from('<I', data, p)[0]

    if len(data) < 0x2B0 or data[0x1B] != 0 or u32(0x1C) != len(data):
        raise ValueError('expected a single 2D D88 image')
    if data[0x1A]:
        raise ValueError('write-protected D88 is not supported by this converter')
    offsets = [u32(0x20 + 4 * t) for t in range(164)]
    if any(offsets[80:]) or sorted(offsets[:80]) != [0x2B0 + t * 16 * 272 for t in range(80)] or len(data) != 0x2B0 + 80 * 16 * 272:
        raise ValueError('expected exactly 80 tracks, each with 16 sectors of 256 bytes')
    track_size = 256 + 16 * 256
    result = bytearray(256)
    result[:34] = (b'EXTENDED CPC DSK File\r\nDisk-Info\r\n' if extended else
                   b'MV - CPCEMU Disk-File\r\nDisk-Info\r\n')
    result[0x22:0x30] = b'pico-mz'.ljust(14, b' ')
    result[0x30:0x32] = bytes((40, 2))
    if not extended:
        struct.pack_into('<H', result, 0x32, track_size)
    for t, offset in enumerate(offsets[:80]):
        if extended:
            result[0x34 + t] = track_size // 256
        header = bytearray(256)
        header[:12] = b'Track-Info\r\n'
        header[0x10:0x12] = bytes((t // 2, t & 1))
        header[0x13:0x18] = bytes((2, 1, 16, 0x4E, 0xE5))
        payload = bytearray()
        seen = set()
        for i in range(16):
            p = offset + i * 272
            c, h, r, n = data[p:p+4]
            if (c, h, n) != (t // 2, t & 1, 1) or not 1 <= r <= 16 or r in seen or u16(p+4) != 16 or u16(p+14) != 256 or any(data[p+6:p+9]):
                raise ValueError(f'unsupported sector in physical track {t}: {c}/{h}/{r}/{n}')
            seen.add(r)
            q = 0x18 + i * 8
            header[q:q+4] = data[p:p+4]
            if extended:
                struct.pack_into('<H', header, q+6, 256)
            payload.extend(data[p+16:p+272])
        result.extend(header)
        result.extend(payload)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--extended', action='store_true')
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error('source and output must differ')
    try:
        result = convert(args.source.read_bytes(), args.extended)
        # Do not overwrite an existing image, including an aliased source.
        with args.output.open('xb') as out:
            out.write(result)
    except (OSError, ValueError) as e:
        parser.exit(1, f'{e}\n')
    print(f'{args.output}: {len(result)} bytes')


if __name__ == '__main__':
    main()
