#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a disposable D88 and a direct-load Z80 Write Track diagnostic."""
import argparse
from pathlib import Path

HEADER = 0x2b0
SPAN = 16 * 272
SIZE = HEADER + 80 * SPAN


def disk_image(formatted=False):
    image = bytearray(HEADER)
    image[:16] = b'FDC FORMAT TEST\0'
    image[28:32] = SIZE.to_bytes(4, 'little')
    for t in range(80):
        image[32 + 4*t:36 + 4*t] = len(image).to_bytes(4, 'little')
        for r in (range(16, 0, -1) if t == 1 and formatted else range(1, 17)):
            h = bytearray(16)
            h[:5] = bytes((t // 2, t % 2, r, 1, 16))
            h[15] = 1
            image.extend(h)
            if t == 1 and formatted:
                image.extend(bytes((0x40 + r,)) * 256)
            elif t == 1 and r == 1:
                image.extend(bytes(range(256)))
            else:
                image.extend(bytes((0x33,)) * 256)
    assert len(image) == SIZE
    return image


def format_stream():
    # Controller-bus bytes. The Z80 must invert every byte on port DBh.
    v = bytearray(b'\x4e' * 80 + b'\0' * 12 + b'\xf6' * 3 + b'\xfc' + b'\x4e' * 50)
    for r in range(16, 0, -1):
        v.extend(b'\0' * 12 + b'\xf5' * 3 + bytes((0xfe, 0, 1, r, 1, 0xf7)))
        v.extend(b'\x4e' * 22 + b'\0' * 12 + b'\xf5' * 3 + b'\xfb')
        v.extend(bytes((0x40 + r,)) * 256 + b'\xf7' + b'\x4e' * 54)
    # Each F7 occupies two actual bytes on the track.
    physical = len(v) + v.count(0xf7)
    assert physical < 6250
    v.extend(b'\x4e' * (6250 - physical))
    return bytes(v)


def program():
    code = bytearray()
    labels, fixups = {}, []

    def emit(s):
        code.extend(bytes.fromhex(s))

    def label(s):
        labels[s] = len(code)

    def branch(op, name, relative=False):
        code.append(op)
        fixups.append((len(code), name, relative))
        code.extend(b'\0' if relative else b'\0\0')

    # Direct DAT load: Normal RAM, PC=0. Restrict all writes to drive 4,
    # cylinder 0, side 1 and first check all 256 bytes of sentinel sector 1.
    emit('f3 31 ff bf 3e ff d3 e0 3e 58 d3 e2')
    emit('3e 87 d3 dc 3e 01 d3 dd af d3 de 3e ff d3 d8')
    emit('3e fe d3 da 3e 7f d3 d8 06 00 0e ff')
    label('sentinel')
    branch(0xcd, 'drq')
    emit('db db b9')
    branch(0xc2, 'fail')
    emit('0d')
    branch(0x10, 'sentinel', True)
    branch(0xcd, 'finish')
    emit('3e 0b d3 d8')  # WRITE TRACK F4h, CPU bus inverted
    branch(0x21, 'stream')  # LD HL,stream
    v = format_stream()
    code.extend(b'\x01' + len(v).to_bytes(2, 'little'))  # LD BC,token count
    label('write')
    emit('e5')  # PUSH HL; drq uses HL as timeout
    branch(0xcd, 'drq')
    emit('e1 7e d3 db 23 0b 78 b1')
    branch(0x20, 'write', True)
    branch(0xcd, 'finish')
    emit('16 01')  # D = sector ID, read back all sectors
    label('sector')
    emit('7a 2f d3 da 3e 7f d3 d8 06 00 7a c6 40 2f 4f')
    label('readback')
    branch(0xcd, 'drq')
    emit('db db b9')
    branch(0xc2, 'fail')
    branch(0x10, 'readback', True)
    branch(0xcd, 'finish')
    emit('14 7a fe 11')
    branch(0x20, 'sector', True)
    # Same display convention as the sector-write diagnostic.
    emit('3e 03 d3 f7 3e 04 d3 f6 16 55')
    branch(0xc3, 'display')
    label('fail')
    emit('3e 2f d3 d8 3e 02 d3 f7 3e 02 d3 f6 16 ff')
    label('display')
    emit('3e 07 d3 dc 3e 80 d3 e8 af d3 f4 21 00 c0 72')
    emit('11 01 c0 01 7f 3e ed b0 76 18 fd')
    label('drq')
    emit('21 ff ff')
    label('poll')
    emit('db d8 2f e6 03 fe 03 c8 fe 01')
    branch(0xc2, 'fail')
    emit('2b 7c b5')
    branch(0x20, 'poll', True)
    branch(0xc3, 'fail')
    label('finish')
    emit('db d8 2f b7 c8')
    branch(0xc3, 'fail')
    label('stream')
    code.extend(b ^ 0xff for b in v)
    for offset, name, relative in fixups:
        target = labels[name]
        if relative:
            distance = target - offset - 1
            if not -128 <= distance <= 127:
                raise ValueError('relative branch out of range')
            code[offset] = distance & 0xff
        else:
            code[offset:offset + 2] = target.to_bytes(2, 'little')
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    disk = args.directory / 'fdc-format-test.d88'
    dat = args.directory / 'fdc-format-test.dat'
    if args.verify:
        if disk.read_bytes() != disk_image(True):
            raise SystemExit('FAIL: image differs from expected formatted track')
        print(f'PASS: all {SIZE} bytes verified, only cylinder 0 side 1 changed')
        return
    if disk.exists() or dat.exists():
        raise SystemExit('Refusing to overwrite existing diagnostic files')
    with disk.open('xb') as f:
        f.write(disk_image())
    with dat.open('xb') as f:
        f.write(program())
    print(f'Created {disk} and {dat}')


if __name__ == '__main__':
    main()
