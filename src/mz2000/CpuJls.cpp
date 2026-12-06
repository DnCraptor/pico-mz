// SPDX-License-Identifier: GPL-3.0-or-later
// Z80_JLS bus adapter, with event-driven machine time. The donor has static
// registers: this backend supports one active Z80 (as in the firmware).
#include "Cpu.h"
#include "HotCode.h"
#include "Z80_JLS/z80.h"

namespace {
using mz2000::Machine;
struct Bus {
    Machine* machine = nullptr;
    unsigned spent = 0, synced = 0;
    bool reset = false;
    Machine::MemoryPage pages[32]{};

    void remap(unsigned first = 0) {
        for (unsigned p = first; p < 32; ++p) pages[p] = machine->memoryPage(p);
    }
    void checkReset() {
        if (machine->takeReset() != Machine::Reset::None) {
            reset = true;
            remap();
        }
    }
    uint8_t read(uint16_t a) const {
        const uint8_t* p = pages[a >> 11].read;
        return p ? p[a & 0x7ff] : 0xff;
    }
    void write(uint16_t a, uint8_t v) {
        uint8_t* p = pages[a >> 11].write;
        if (p) p[a & 0x7ff] = v;
        else machine->write(a, v);
    }

    void sync() {
        machine->advance(spent - synced);
        synced = spent;
        checkReset();
    }
    void add(unsigned ticks) {
        spent += ticks;
        // A delayed BST may change the memory map; do not defer it across
        // the next memory access even when this slice has not ended.
        if (machine->resetDue(spent - synced)) sync();
    }
    void transfer(uint16_t address, unsigned ticks) {
        // Sample contention in the second T-state, as a bus-level
        // approximation. Preserve the full address on I/O cycles too.
        const unsigned wait = !pages[address >> 11].contended ? 0 :
            machine->waitTicks(address, spent - synced + 2);
        add(wait + ticks);
    }
};
static Bus bus;
}

uint8_t MZ_HOT(jls_fetch) Z80Ops::fetchOpcode(uint16_t a) {
    bus.transfer(a, 4);
    return bus.read(a);
}
uint8_t MZ_HOT(jls_read) Z80Ops::peek8(uint16_t a) {
    bus.transfer(a, 3);
    return bus.read(a);
}
void MZ_HOT(jls_write) Z80Ops::poke8(uint16_t a, uint8_t v) {
    bus.transfer(a, 3);
    bus.write(a, v);
}
uint16_t MZ_HOT(jls_read16) Z80Ops::peek16(uint16_t a) {
    const uint8_t lo = peek8(a);
    return uint16_t(lo | (unsigned(peek8(uint16_t(a + 1))) << 8));
}
void MZ_HOT(jls_write16) Z80Ops::poke16(uint16_t a, RegisterPair v) {
    poke8(a, v.byte8.lo);
    poke8(uint16_t(a + 1), v.byte8.hi);
}
uint8_t MZ_HOT(jls_in) Z80Ops::inPort(uint16_t a) {
    bus.transfer(a, 4);
    bus.sync();
    return bus.machine->in(a);
}
void MZ_HOT(jls_out) Z80Ops::outPort(uint16_t a, uint8_t v) {
    bus.transfer(a, 4);
    bus.sync();
    // Keyboard row selection does not change the memory map; only E8's
    // bank enable/type and F7's graphics plane can change its upper pages.
    const unsigned port = a & 0xff;
    const bool remap = port == 0xf7 ||
        (port == 0xe8 && ((bus.machine->in(0xe8) ^ v) & 0xc0));
    bus.machine->out(a, v);
    if (remap) bus.remap(24);
    bus.checkReset();
}
void MZ_HOT(jls_internal) Z80Ops::addressOnBus(uint16_t, int32_t ticks) {
    // MZ WAIT applies to actual bus transfers, not internal address cycles.
    bus.add(unsigned(ticks));
}
void Z80Ops::interruptHandlingTime(int32_t ticks) { bus.add(unsigned(ticks)); }
bool Z80Ops::isActiveINT() { return false; } // no CPU IRQ in current machine model
void Z80Ops::addTstates(int32_t ticks, bool) { bus.add(unsigned(ticks)); }

namespace mz2000 {
void Cpu::reset() {
    static bool created = false;
    if (!created) { Z80::create(); created = true; }
    else Z80::reset();
    debt_ = 0;
}
void Cpu::start(uint16_t pc, uint16_t sp) {
    reset();
    Z80::setRegPC(pc);
    Z80::setRegSP(sp);
}
void MZ_HOT(jls_run) Cpu::run(unsigned ticks) {
    if (ticks <= debt_) { debt_ -= ticks; return; }
    const unsigned limit = ticks - debt_;
    bus.machine = &machine_;
    bus.spent = bus.synced = 0;
    bus.reset = false;
    // No deferred time from another slice. Handle external reset requests.
    if (machine_.takeReset() != Machine::Reset::None) Z80::reset();
    bus.remap();
    while (bus.spent < limit) {
        Z80::execute();
        // Synchronize at I/O, at reset, or after at most one raster line
        // plus the bounded last instruction/WAIT, never per individual T.
        if (bus.spent - bus.synced >= Machine::LineTicks) bus.sync();
        if (bus.reset) { bus.sync(); Z80::reset(); bus.reset = false; }
    }
    bus.sync();
    if (bus.reset) { Z80::reset(); bus.reset = false; }
    debt_ = bus.spent - limit;
}
}
