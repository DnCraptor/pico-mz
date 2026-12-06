# Save State: CPU section, version 1

`Cpu::saveState` and `restoreState` operate only between `run()` calls,
with the machine paused. These calls serialize the CPU only; restore the
matching CORE section and all other devices before resuming. Invalid CPU
sections do not alter the CPU. No pointer, lookup table, C++ object padding,
or host input state is serialized. No hot-path work or persistent buffer is
added. The caller supplies exactly 96 bytes.

The state is specific to the pinned engine revision selected by
`cmake/MzZ80.cmake`. Cross-backend restore is deliberately unsupported:
JLS may be between prefix and opcode, and CHIPS may be mid bus cycle.
Future changes to the pinned engines must review the format/version.

All fields little endian. Header (16 bytes): 8-byte `MZCPU01` plus NUL,
backend u32 (1 JLS, 2 CHIPS), payload CRC32 u32 (same IEEE algorithm as
CORE). Payload (80 bytes):

| Offset | JLS | CHIPS |
|---:|---|---|
| 0–25 | AF, BC, DE, HL, AF', BC', DE', HL', IX, IY, SP, PC, WZ (u16 each) | same |
| 26–27 | I, raw R (u8 each) | IR (u16) |
| 28–31 | opcode, prefix, IM, zero | decoder step, effective address (u16 each) |
| 32–33 | flags u16 | data latch, opcode |
| 34–35 | zero | HL/IX/IY index, IM |
| 36–39 | slice debt (u32 T-states) | flags u8, three zero bytes |
| 40–47 | zero | core pin mask u64 |
| 48–55 | zero | pending INT/NMI u64 |
| 56–63 | zero | adapter pin mask u64 |
| 64–79 | zero | zero |

JLS flags bits 0–9: R7, IFF1, IFF2, pending EI, NMI, HALT, pin reset,
Q, previous Q, execDone. JLS bus mapping is derived on the next `run()`;
spent/synced and reset flag are slice-local, synchronized before return.
CMake generates a local copy of the pinned JLS header with a friend
adapter, used consistently by both translation units. Donor files are
unchanged. The pinned configuration disables optional debugger callbacks.

CHIPS flags bits 0–3: prefix active, IFF1, IFF2, outstanding WAIT.
The current decoder step is preserved, not replaced by an instruction
boundary. HALT and bus history are carried in pin masks. Valid decoder
steps are 0–1708 in the pinned implementation. Both pin masks are retained
because the adapter may have supplied read data or stalled a transfer.

CRC detects corruption, not maliciously crafted snapshots. Decode checks
size, version, backend, reserved bytes, and execution-state ranges before
writing any CPU field. Restoring does not issue any I/O or CPU reset and
must not consume the pending reset in CORE.

Host tests: `cpu_state_codec` is always built; the optional `cpu_test`
exercises deterministic replay of CPU+CORE after running and restoring
from prefix/microstep boundaries, WAIT, I/O and HALT. Run it with
`-DMZ_CPU_TEST=ON -DMZ_Z80_BACKEND=JLS` and separately with `CHIPS`.
This is not yet a complete save-state container or F10 feature.
