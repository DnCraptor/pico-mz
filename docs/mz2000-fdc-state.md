# MZ-2000 FDC snapshot, v1

`FdcState` preserves the controller at a completed command boundary, not an
in-flight transfer. Its fixed 80-byte representation does not include the
8 KiB shared track cache, partial sector data, formatting tokens, pointers,
file handles or the disk contents. It works without PSRAM.

## Command boundary and external media

- `ready()` is a cheap, side-effect-free preflight. `Busy` means the guest must
  finish the current read, write, format or multiple-sector search naturally.
  The snapshot code must not issue a Force Interrupt, reset the controller,
  synthesize missing bytes, or write partial data to the image.
- Successful writer callbacks already flush complete writes (`diskWriteAt()`
  calls FatFs `f_sync()`); there is no dirty completed track to serialize.
  A failed writer callback latches an I/O fault until remount/eject, including
  across controller reset. Snapshot operations reject the fault.
- For the outer snapshot manager: keep the request pending while the emulated
  CPU/peripherals run, then stop them together at the first eligible execution
  boundary. Bound the wait; report Busy rather than force completion if the
  command does not finish. This also applies before loading a snapshot, so a
  current in-flight write is not discarded by restore.
- After stopping, check physical `f_size()` against `Fdc::imageSize(drive)` for
  all open disk images, and synchronize any writable file before fingerprinting.
  Platform I/O errors abort the snapshot. The core knows only the physical
  length passed at mount; its bounded writer cannot resize the file.
- Both save and validation fingerprint the **entire** mounted file using a
  512-byte scratch buffer, including any trailing bytes after the first D88
  disk. For a mounted disk, the format, effective RO/RW access, size and CRC32
  must match in the same drive. A missing saved disk is ignored: its drive
  stays empty, its physical cylinder is reset, and a missing selected disk
  has no saved rotational phase or command status. Media are mounted by the
  caller, not by the codec. No disk
  writes occur in save, validate or restore.
- Restore rejects bad or mismatched data before changing FDC state. It
  invalidates the shared track cache; the next normal command reloads the
  corresponding track. No incomplete guest operation exists in a valid
  snapshot. Path names belong in the outer snapshot manager.

## Binary layout (little endian)

| Offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII `MZFDC001` |
| 8 | 4 | IEEE CRC32 of bytes 12..79 |
| 12 | 48 | Four 12-byte media descriptors, drive order 0..3 |
| 60 | 4 | Physical cylinders 0..81 |
| 64 | 1 | Selected drive |
| 65 | 1 | Side |
| 66 | 1 | Track register |
| 67 | 1 | Sector register |
| 68 | 1 | Data register |
| 69 | 1 | Last command register |
| 70 | 1 | Stored status (not live INDEX/TRACK0/NOT READY bits) |
| 71 | 1 | bit 0 Type I, bit 1 motor, bit 2 single density, bit 3 positive step direction |
| 72 | 4 | Rotation phase in emulated T-states |
| 76 | 4 | Next READ ADDRESS index |

Each media descriptor contains physical size (u32), CRC32 (u32), format
(u8: 0 D88, 1 RAW2D, 2 DSK), flags (u8: 0 absent, 1 RO, 3 RW), and two zero
reserved bytes. All twelve bytes are zero for an empty drive. CRC32 is a
non-cryptographic identity check, not an authentication mechanism.

The current controller has no implemented IRQ latch or per-byte DRQ deadline;
no such fictitious state is encoded. Active DRQ, delayed first DRQ, multiple-
sector search and write staging are excluded by the command-boundary rule.
