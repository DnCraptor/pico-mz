#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a disposable RAW 2D, DSK or EDSK image and a bootable MZT write diagnostic."""
import argparse
from pathlib import Path

# The test only uses drive 4, cylinder 0, side 0, sector 16. Before writing,
# it checks a complete known sector; do not mount other media in drive 4.
OFFSET = 15 * 256
SIZE = 327680
BEFORE = bytes(range(256))
AFTER = bytes((~(0x5a + i)) & 0xff for i in range(256))


def disk_image(data, fmt='raw'):
    if fmt == 'raw':
        image = bytearray(SIZE)
        image[OFFSET:OFFSET + 256] = data
        return image
    extended = fmt == 'edsk'
    image = bytearray(256)
    signature = (b'EXTENDED CPC DSK File\r\nDisk-Info\r\n' if extended
                 else b'MV - CPCEMU Disk-File\r\nDisk-Info\r\n')
    image[:len(signature)] = signature
    image[0x30:0x32] = bytes((40, 2))
    span = 256 + 16 * 256
    if extended:
        image[0x34:0x34 + 80] = bytes((span // 256,)) * 80
    else:
        image[0x32:0x34] = span.to_bytes(2, 'little')
    for t in range(80):
        track = bytearray(span)
        track[:12] = b'Track-Info\r\n'
        track[0x10:0x18] = bytes((t // 2, t % 2, 1, 2, 1, 16, 0x4e, 0))
        for i in range(16):
            # Physical order 16,1,2,...15 deliberately differs from ID order.
            r = (i + 15) % 16 + 1
            p = 0x18 + 8*i
            track[p:p+4] = bytes((t // 2, t % 2, r, 1))
            if extended:
                track[p+6:p+8] = (256).to_bytes(2, 'little')
            if t == 0 and r == 16:
                track[256+i*256:256+(i+1)*256] = data
        image.extend(track)
    return image


def tape_image():
    # Small label/fixup helper, absolute addresses in normal RAM (load=0).
    code = bytearray()
    labels = {}
    fixups = []

    def emit(hex_bytes):
        code.extend(bytes.fromhex(hex_bytes))

    def label(name):
        labels[name] = len(code)

    def branch(opcode, name, relative=False):
        code.append(opcode)
        fixups.append((len(code), name, relative))
        code.extend(b'\0' if relative else b'\0\0')

    # As in make_boot_tape.py: DI; SP=BFFF; normal display and BST disabled.
    emit('f3 31 ff bf 3e ff d3 e0 3e 58 d3 e2')
    emit('3e 87 d3 dc af d3 dd d3 de 3e ff d3 d8')  # drive 4; side 0; MFM; restore
    emit('3e ef d3 da 3e 7f d3 d8 06 00 0e ff')  # sector 16; READ; B=256, C=FF
    label('sentinel')
    branch(0xcd, 'drq')
    emit('db db b9')  # IN A,(DB); CP C
    branch(0xc2, 'fail')
    emit('0d')  # DEC C: raw bytes 0..255 appear inverted to guest
    branch(0x10, 'sentinel', True)  # DJNZ
    branch(0xcd, 'finish')
    emit('3e 5f d3 d8 06 00 0e 5a')  # WRITE SECTOR (A0 on controller bus)
    label('write')
    branch(0xcd, 'drq')
    emit('79 d3 db 0c')  # LD A,C; OUT (DB),A; INC C
    branch(0x10, 'write', True)
    branch(0xcd, 'finish')
    emit('3e 7f d3 d8 06 00 0e 5a')
    label('readback')
    branch(0xcd, 'drq')
    emit('db db b9')
    branch(0xc2, 'fail')
    emit('0c')
    branch(0x10, 'readback', True)
    branch(0xcd, 'finish')
    # PASS = green stripes, FAIL = solid red (solid bright in green mode).
    emit('3e 03 d3 f7 3e 04 d3 f6 16 55')  # D=55 fill value
    branch(0xc3, 'display')
    label('fail')
    emit('3e 2f d3 d8 3e 02 d3 f7 3e 02 d3 f6 16 ff')
    label('display')
    emit('3e 07 d3 dc 3e 80 d3 e8 af d3 f4 21 00 c0 72')  # motor off, VRAM
    emit('11 01 c0 01 7f 3e ed b0 76 18 fd')
    label('drq')
    emit('21 ff ff')  # bounded poll; leaves BC intact
    label('poll')
    emit('db d8 2f e6 03 fe 03 c8 fe 01')  # CPL; AND 3; CP 3; RET Z; CP 1
    branch(0xc2, 'fail')
    emit('2b 7c b5')  # DEC HL; LD A,H; OR L
    branch(0x20, 'poll', True)
    branch(0xc3, 'fail')
    label('finish')
    emit('db d8 2f b7 c8')  # expect successful completed single-sector command
    branch(0xc3, 'fail')
    for offset, name, relative in fixups:
        target = labels[name]
        if relative:
            distance = target - offset - 1
            if not -128 <= distance <= 127:
                raise ValueError('relative branch out of range')
            code[offset] = distance & 0xff
        else:
            code[offset:offset + 2] = target.to_bytes(2, 'little')
    body = code.ljust(256, b'\0')
    header = bytearray(128)
    header[0] = 1
    header[1:17] = b'MZ FDC WRITE'.ljust(16, b'\r')
    header[0x12:0x14] = len(body).to_bytes(2, 'little')
    return header + body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--format', choices=('raw', 'dsk', 'edsk'), default='raw')
    parser.add_argument('--verify', action='store_true', help='verify every byte of the saved image after ejecting it')
    args = parser.parse_args()
    stem = 'fdc-write-test' + ('' if args.format == 'raw' else '-' + args.format)
    disk = args.directory / (stem + ('.2d' if args.format == 'raw' else '.dsk'))
    tape = args.directory / (stem + '.mzt')
    if args.verify:
        expected = disk_image(AFTER, args.format)
        if disk.read_bytes() != expected:
            raise SystemExit('FAIL: saved image differs from expected contents')
        print(f'PASS: only the expected sector changed, all {len(expected)} bytes verified')
        return
    # Never overwrite any user image; require a fresh pair of files.
    if disk.exists() or tape.exists():
        raise SystemExit('Refusing to overwrite existing diagnostic files')
    with disk.open('xb') as f:
        f.write(disk_image(BEFORE, args.format))
    with tape.open('xb') as f:
        f.write(tape_image())
    print(f'Created {disk} and {tape}')


if __name__ == '__main__':
    main()
