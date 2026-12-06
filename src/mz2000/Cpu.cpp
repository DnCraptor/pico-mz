// SPDX-License-Identifier: GPL-3.0-or-later
#include "HotCode.h"
// The pinned chips header declares and defines z80_tick but never calls it.
// Attach the section to both declarations without editing the dependency.
#define z80_tick(...) MZ_HOT(z80_tick) z80_tick(__VA_ARGS__)
#define CHIPS_IMPL
#include "Cpu.h"
#undef z80_tick

namespace mz2000 {
void Cpu::reset() {
    pins_ = z80_init(&cpu_);
    stalled_ = false;
}
void Cpu::start(uint16_t pc, uint16_t sp) {
    reset();
    cpu_.sp = sp;
    pins_ = z80_prefetch(&cpu_, pc);
}
void MZ_HOT(cpu_run) Cpu::run(unsigned ticks) { while (ticks--) tick(); }
void MZ_HOT(cpu_tick) Cpu::tick() {
    // Freeze the CPU at an outstanding bus request while the video clock
    // continues. This is a first approximation to hardware WAIT sampling;
    // no repeated I/O writes or read side effects while stalled.
    machine_.tick();
    if (machine_.takeReset() != Machine::Reset::None) { reset(); return; }
    if (!stalled_) pins_ = z80_tick(&cpu_, pins_);
    const bool memory = (pins_ & Z80_MREQ) != 0;
    const bool io = (pins_ & Z80_IORQ) != 0;
    const bool transfer = (pins_ & (Z80_RD | Z80_WR)) != 0;
    if (!transfer || (!memory && !io)) { stalled_ = false; return; }
    const uint16_t addr = Z80_GET_ADDR(pins_);
    if (machine_.videoWait(addr)) { stalled_ = true; return; }
    stalled_ = false;
    if (pins_ & Z80_RD) {
        const uint8_t v = memory ? machine_.read(addr) : machine_.in(addr);
        Z80_SET_DATA(pins_, v);
    } else if (pins_ & Z80_WR) {
        const uint8_t v = Z80_GET_DATA(pins_);
        if (memory) machine_.write(addr, v);
        else {
            machine_.out(addr, v);
            if (machine_.takeReset() != Machine::Reset::None) reset();
        }
    }
}
}
