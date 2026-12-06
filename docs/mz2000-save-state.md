# MZ-2000 Save State, version 1

Ctrl+F1..F8 saves and Alt+F1..F8 loads slots 1..8 directly from the
running guest, once per F-key press. A short status line appears on the
guest display; the media browser is not opened unless restoration is
partial. The same chords also work in F10; in that case the browser
remains open. F1 alone opens browser help. Ctrl+Shift+F8 toggles tape audio.

Select any `.mzs` file in the F10 browser and press Enter to restore it
without reset and resume the guest. The file can be a copied/renamed slot,
a previous version's `state.mzs`, or any compatible named snapshot in the
browsable `/mz` tree. No new permanent help lines are added to the browser.
Host monitor selection, keyboard state, video buffers and UI state are not
part of the guest snapshot.

## Consistent media boundary

A request waits at `Cpu::run()` boundaries for the tape recorder and FDC to
become idle, running the guest for up to three seconds with guest input
released. F10/Esc cancels. A pending request uses slices of at most 128
T-states. No command is forcibly finished, no partial sector is committed,
no incomplete cassette recording is serialized. A timeout reports an error
and returns to the originating mode (guest or browser). The scheduler does
not advance the guest during snapshot I/O and rebases its wall clock after
I/O; a successful save does not reset the emulated frame counter.

The platform checks open media lengths with FatFs and synchronizes writable
files before calculating identity CRCs. Save/load rejects controller write
faults. A saved cassette/disk that is no longer mounted is ignored on load;
the corresponding deck/drive remains empty. Matching mounted images restore
their position normally. A different mounted image (including changed content
or access mode) is still rejected: eject it or mount the matching image.
The format does not store file paths or automatically remount media. The
snapshot does not contain disk or cassette image contents. Writes made since
saving are never rolled back.

## Container

All fields little endian. Fixed layout, no padding or pointers:

| Offset | Length | Section |
| ---: | ---: | --- |
| 0 | 32 | Container header |
| 32 | 116864 | CORE v1 |
| 116896 | 96 | CPU v1 |
| 116992 | 48 | TAPE v1 |
| 117040 | 80 | FDC v1 |

Total: 117120 bytes. Header contains the eight bytes `MZSTATE1`, four u32
section lengths in the above order (offsets 8..23), total u32 at 24, and
IEEE CRC32 of header bytes 0..27 at 28. Every section has its existing
CRC and validation rules. No extra full RAM/VRAM copy is allocated.

Load preflights all sections including full CORE and ROM fingerprints,
backend-specific CPU validation and mounted-media identities before the
first guest mutation. CORE independently verifies its streaming restore.
A failure after the first mutation returns `Partial`; the browser blocks
resume, saving and media editing until a good load or explicit F11 cold
reset. The snapshot file must remain immutable throughout the load.

## SD publication and recovery

Each slot N (1..8) has `/mz/state_N.mzs`, `/mz/state_N.bak` and
`/mz/state_N.tmp`. Save writes the temporary file, checks exact length,
syncs and closes it before publishing. Existing current is renamed to
backup (replacing that slot's old backup); temporary is then renamed to
current. If interrupted between renames, the quick-load chord falls back
to that slot's backup only when current is missing. A failed final rename
leaves the preceding state available as backup. Copy a backup to an MZS
filename to select it explicitly in the browser. Temporary and backup
files are not listed; ordinary MZS files are. Named loads never fall back
to another file. The old single-slot files are not overwritten or migrated.
The FAT filesystem cannot guarantee atomic replacement under arbitrary
power loss; do not remove power while saving.

See [CORE](mz2000-core-state.md), [CPU](mz2000-cpu-state.md),
[TAPE](mz2000-tape-state.md), [FDC](mz2000-fdc-state.md).
