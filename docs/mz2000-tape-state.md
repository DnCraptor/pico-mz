# Save State: TAPE section, version 1

`TapeState::save`, `validate` and `restore` are called on a paused cassette
mechanism. A section is 48 bytes. It describes the transport only; MZT/MZF
bytes remain on SD. No full image buffer is needed. Read-only memory-backed
media are supported for host tests. The obsolete writable RAM-cassette API
is deliberately not supported.

The outer snapshot manager must store the cassette path separately, mount the
same file with the saved RO/RW permission and verify its actual length on SD
before calling `validate`/`restore`. Files must remain immutable outside the
emulator while mounted, and unchanged between validation and restore. The
serializer checks the mounted committed size, record count and CRC32 of every
byte of that prefix, not the physical length behind the reader callback.
A newly appended record invalidates an older snapshot; loading a state never
truncates, modifies, creates or rewrites the cassette. A different file with
identical content and permissions is equivalent at this device layer.

## Layout (little endian)

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | `MZTAPE1` plus NUL |
| 8 | 4 | CRC32 of bytes 12–47 |
| 12 | 4 | committed image size |
| 16 | 4 | CRC32 of entire committed image (zero for empty/no media) |
| 20 | 4 | number of records |
| 24 | 4 | zero-based physical record (last record at nonempty EOT) |
| 28 | 4 | pulse index within segment |
| 32 | 4 | T-state offset within pulse/gap |
| 36 | 1 | segment 0–13 data/leader, 14 inter-record gap, 15 EOT |
| 37 | 1 | mode: 0 STOP, 1 PLAY, 2 FF, 3 REW, 4 APSS FF, 5 APSS REW |
| 38 | 1 | last PA control lines |
| 39 | 1 | flags: inserted, writable, REC armed, WDATA (bits 0–3) |
| 40 | 1 | pending APSS button latch (bits 0–1) |
| 41 | 1 | last recorder result, excluding Active |
| 42 | 6 | reserved zero |

CRC32 uses the same reflected IEEE polynomial as CORE and CPU. It detects
ordinary corruption/mismatches, not deliberately constructed collisions.
The scan uses a 512-byte stack buffer and a 16-entry CRC lookup table, only
when paused. File handles, pointers, pulse cache and recorder buffers are not
serialized. The current pulse duration/high phase are derived from the same
record descriptors as playback; cached file bytes are invalidated on restore.
CORE must restore the matching PPI values independently, without replaying
port writes (which could start a motor or trigger recording).

## Result contract

- `Ok`: section saved, verified or restored.
- `Invalid`: malformed section or impossible transport position.
- `WrongMedia`: insertion, write permission, size, record count or CRC mismatch.
- `Busy`: recording in progress; neither save nor restore may interrupt it.
- `Unsupported`: legacy writable RAM cassette.
- `IoError`: media I/O fault or failed read; remount on a latched tape fault.

Save publishes its 48-byte buffer only after a successful fingerprint read.
Validation and restore failure do not change the transport, cached data or
committed tape bytes. Restore performs all fallible reads before assigning
state; no new guest port writes, media sync or file truncation occur. No
additional operations are inserted into the emulation clock loop.

Host coverage: exact RDATA/monitor intervals after restoring PLAY, gap, REW,
APSS both directions and pending button latch; blank cassette and no media;
RO/RW mismatch, same-length content changes, actual append larger than 80 KiB,
malformed positions with recomputed CRC, I/O failures and active recording.
This is not yet a user-visible Save State feature.
