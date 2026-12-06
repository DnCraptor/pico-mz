# Save State: CORE section, version 1

This is the machine-core serializer, not a user-visible Save State feature.
CPU registers/internal execution state, cassette transport/recording, FDC
(including in-flight commands), and mounted media are not included. The outer
snapshot manager must restore those components before resuming execution.

`MachineCoreState::save` and `restore` operate on a paused `Machine` and use
exact, random-access reader/writer callbacks. They do not allocate a second
RAM/VRAM image. No changes to the CPU/peripheral hot paths are required.

## Binary layout (little-endian)

The section has a fixed size of 116864 bytes. Header (32 bytes):

| Offset | Length | Field |
|---:|---:|---|
| 0 | 8 | `MZCORE1` followed by NUL |
| 8 | 4 | version, 1 |
| 12 | 4 | payload length, 116832 |
| 16 | 4 | IPL ROM CRC32 (zero if absent) |
| 20 | 4 | character ROM CRC32 (zero if absent) |
| 24 | 4 | bit 0 IPL present, bit 1 font present |
| 28 | 4 | payload CRC32 |

CRC32 is the reflected IEEE polynomial `0xedb88320`, initial and final XOR
`0xffffffff`. ROM fingerprints cover exactly 2048 bytes each. They detect
ordinary mismatches/corruption, not malicious modification.

Payload (offsets relative to byte 32):

| Offset | Length | Field |
|---:|---:|---|
| 0 | 96 | control data |
| 96 | 65536 | RAM, normal physical order |
| 65632 | 49152 | graphics planes B, R, G (16384 bytes each) |
| 114784 | 2048 | text VRAM |

Control data:

- Bytes 0–6: PA, PC, E8, F4, F5, F6, F7.
- Byte 7: IPL map (bit 0), cassette monitor enabled (bit 1).
- Byte 8: pending reset (0 none, 1 Normal, 2 IPL); bytes 9–11 reserved zero.
- Bytes 12–15: raster phase; bytes 16–19: remaining BST delay (T-states).
- Bytes 20–79: three PIT counters, 20 bytes per counter. Relative offsets:
  reload/count/half (u32 at 0/4/8), latch (u16 at 12), access/mode/pending LSB/
  state (u8 at 14/15/16/17), flags (u8 at 18: BCD, OUT, GATE, valid, latched,
  readLow, writeLow in bits 0–6), reserved zero at 19.
- Byte 80: PIT divider; bytes 81–83 reserved zero.
- Bytes 84–95: PCM phase, integrated area, DC filter state (u32 each).

The section contains no host addresses, compiler-dependent struct padding,
framebuffer copies, or physical input state. Restore leaves ROM and audio
callbacks connected, releases the host keyboard and invalidates both video
slots. It sets control registers directly rather than replaying I/O writes.

## Error contract

The writer invalidates the header, writes the payload, then writes the final
header. The caller is responsible for exclusive/temporary file creation,
flushing, close and publishing; never overwrite a known-good save in place.

Restore first validates size, version, ROM identity, control ranges and the
entire payload CRC using a 512-byte scratch buffer. These failures do not
change the machine. A second pass copies the verified payload into RAM/VRAM
and checks its CRC again. The reader must supply immutable bytes across both
passes. If a second-pass read fails or data changes, the result is `Partial`:
the caller **must not resume the guest**, and must restore a good snapshot or
cold-reset. A second full machine buffer would be needed for atomic rollback.

The format is intentionally only the CORE section. A complete save-state
container still needs backend-specific CPU state (including JLS hidden flags
and prefixes, CHIPS in-flight bus/microstep state), tape/FDC state, media
identity and write-back policy, and the paused F10 file-management interface.
