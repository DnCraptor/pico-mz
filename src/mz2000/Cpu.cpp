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
bool Cpu::saveState(uint8_t* data,unsigned size) const {
    if (!data || size!=CpuState::Size) return false;
    std::memset(data,0,size);
    uint8_t* p=data+CpuState::HeaderSize;
    const uint16_t words[]={cpu_.af,cpu_.bc,cpu_.de,cpu_.hl,cpu_.af2,cpu_.bc2,cpu_.de2,cpu_.hl2,
        cpu_.ix,cpu_.iy,cpu_.sp,cpu_.pc,cpu_.wz,cpu_.ir,cpu_.step,cpu_.addr};
    for(unsigned i=0;i<16;++i) CpuState::put16(p+2*i,words[i]);
    p[32]=cpu_.dlatch; p[33]=cpu_.opcode; p[34]=cpu_.hlx_idx; p[35]=cpu_.im;
    p[36]=uint8_t(unsigned(cpu_.prefix_active)|unsigned(cpu_.iff1)<<1|unsigned(cpu_.iff2)<<2|
        unsigned(stalled_)<<3);
    CpuState::put64(p+40,cpu_.pins); CpuState::put64(p+48,cpu_.int_bits); CpuState::put64(p+56,pins_);
    CpuState::seal(data,CpuState::Chips);
    return true;
}
CpuState::Result Cpu::validateState(const uint8_t* data,unsigned size) {
    using S=CpuState;
    const auto check=S::validate(data,size,S::Chips);
    if(check!=S::Result::Ok) return check;
    const uint8_t* p=data+S::HeaderSize;
    // The pinned core has decoder cases 0..1684 and special steps 1685..1708.
    // Check before entering z80_tick: its default case is unreachable.
    static_assert(Z80_M1_T4==1708,"CHIPS CPU-state version requires pinned decoder");
    const uint64_t internal=S::get64(p+40), intr=S::get64(p+48), external=S::get64(p+56);
    if(S::get16(p+28)>Z80_M1_T4 || p[34]>2 || p[35]>2 || p[36]>15 ||
        !S::zero(p+37,3) || !S::zero(p+64,16) ||
        ((internal|external)&~Z80_PIN_MASK) || (intr&~(Z80_INT|Z80_NMI))) return S::Result::Invalid;
    if((p[36]&8) && (!(external&(Z80_MREQ|Z80_IORQ)) || !(external&(Z80_RD|Z80_WR))))
        return S::Result::Invalid;
    return S::Result::Ok;
}
CpuState::Result Cpu::restoreState(const uint8_t* data,unsigned size) {
    using S=CpuState;
    const auto check=validateState(data,size);
    if(check!=S::Result::Ok) return check;
    const uint8_t* p=data+S::HeaderSize;
    const uint64_t internal=S::get64(p+40), intr=S::get64(p+48), external=S::get64(p+56);
    cpu_.af=S::get16(p); cpu_.bc=S::get16(p+2); cpu_.de=S::get16(p+4); cpu_.hl=S::get16(p+6);
    cpu_.af2=S::get16(p+8); cpu_.bc2=S::get16(p+10); cpu_.de2=S::get16(p+12); cpu_.hl2=S::get16(p+14);
    cpu_.ix=S::get16(p+16); cpu_.iy=S::get16(p+18); cpu_.sp=S::get16(p+20); cpu_.pc=S::get16(p+22);
    cpu_.wz=S::get16(p+24); cpu_.ir=S::get16(p+26); cpu_.step=S::get16(p+28); cpu_.addr=S::get16(p+30);
    cpu_.dlatch=p[32]; cpu_.opcode=p[33]; cpu_.hlx_idx=p[34]; cpu_.im=p[35];
    cpu_.prefix_active=p[36]&1; cpu_.iff1=p[36]&2; cpu_.iff2=p[36]&4; stalled_=p[36]&8;
    cpu_.pins=internal; cpu_.int_bits=intr; pins_=external;
    return S::Result::Ok;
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
