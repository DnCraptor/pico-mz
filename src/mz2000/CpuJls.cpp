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
bool Cpu::saveState(uint8_t* data,unsigned size) const {
    if (!data || size!=CpuState::Size) return false;
    std::memset(data,0,size);
    uint8_t* p=data+CpuState::HeaderSize;
    const uint16_t words[]={Z80::getRegAF(),Z80::getRegBC(),Z80::getRegDE(),Z80::getRegHL(),
        Z80::getRegAFx(),Z80::getRegBCx(),Z80::getRegDEx(),Z80::getRegHLx(),
        Z80::getRegIX(),Z80::getRegIY(),Z80::getRegSP(),Z80::getRegPC(),Z80::getMemPtr()};
    for(unsigned i=0;i<13;++i) CpuState::put16(p+2*i,words[i]);
    p[26]=Z80::regI; p[27]=Z80::regR; p[28]=Z80::opCode; p[29]=Z80::prefixOpcode;
    p[30]=uint8_t(Z80::modeINT);
    CpuState::put16(p+32,uint16_t(unsigned(Z80::regRbit7)|unsigned(Z80::ffIFF1)<<1|
        unsigned(Z80::ffIFF2)<<2|unsigned(Z80::pendingEI)<<3|unsigned(Z80::activeNMI)<<4|
        unsigned(Z80::halted)<<5|unsigned(Z80::pinReset)<<6|unsigned(Z80::flagQ)<<7|
        unsigned(Z80::lastFlagQ)<<8|unsigned(Z80::execDone)<<9));
    CpuState::put32(p+36,debt_);
    CpuState::seal(data,CpuState::Jls);
    return true;
}
CpuState::Result Cpu::validateState(const uint8_t* data,unsigned size) {
    using S=CpuState;
    const auto check=S::validate(data,size,S::Jls);
    if(check!=S::Result::Ok) return check;
    const uint8_t* p=data+S::HeaderSize;
    const unsigned prefix=p[29], flags=S::get16(p+32);
    if ((prefix && prefix!=0xdd && prefix!=0xed && prefix!=0xfd) || p[30]>2 || p[31] ||
        flags>0x3ff || !S::zero(p+34,2) || !S::zero(p+40,40)) return S::Result::Invalid;
    return S::Result::Ok;
}
CpuState::Result Cpu::restoreState(const uint8_t* data,unsigned size) {
    using S=CpuState;
    const auto check=validateState(data,size);
    if(check!=S::Result::Ok) return check;
    const uint8_t* p=data+S::HeaderSize;
    const unsigned flags=S::get16(p+32);
    Z80::setRegAF(S::get16(p)); Z80::setRegBC(S::get16(p+2));
    Z80::setRegDE(S::get16(p+4)); Z80::setRegHL(S::get16(p+6));
    Z80::setRegAFx(S::get16(p+8)); Z80::setRegBCx(S::get16(p+10));
    Z80::setRegDEx(S::get16(p+12)); Z80::setRegHLx(S::get16(p+14));
    Z80::setRegIX(S::get16(p+16)); Z80::setRegIY(S::get16(p+18));
    Z80::setRegSP(S::get16(p+20)); Z80::setRegPC(S::get16(p+22)); Z80::setMemPtr(S::get16(p+24));
    Z80::regI=p[26]; Z80::regR=p[27]; Z80::opCode=p[28]; Z80::prefixOpcode=p[29];
    Z80::modeINT=Z80::IntMode(p[30]);
    Z80::regRbit7=flags&1; Z80::ffIFF1=flags&2; Z80::ffIFF2=flags&4;
    Z80::pendingEI=flags&8; Z80::activeNMI=flags&16; Z80::halted=flags&32;
    Z80::pinReset=flags&64; Z80::flagQ=flags&128; Z80::lastFlagQ=flags&256; Z80::execDone=flags&512;
    debt_=S::get32(p+36);
    // run() remaps the bus and clears spent/synced before the next slice.
    // Do not reset the core or consume Machine::takeReset() here.
    return S::Result::Ok;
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
