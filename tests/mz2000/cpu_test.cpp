#include "Cpu.h"
#include "MachineCoreState.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <cstdio>
using mz2000::Machine;
static Machine m;
static uint8_t ipl[2048], font[2048], line[640];
static unsigned samples=0, positive=0, negative=0;
static void audio(int16_t v) { ++samples; positive += v>0; negative += v<0; }
using mz2000::CpuState;
using mz2000::MachineCoreState;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
using CpuImage=std::array<uint8_t,CpuState::Size>;
using CoreImage=std::array<uint8_t,MachineCoreState::Size>;
static CoreImage coreBefore,coreAfter,coreReplay;
static bool readCore(void* ctx,uint32_t off,uint8_t* dst,unsigned n) {
    const auto& a=*static_cast<CoreImage*>(ctx);
    if(off>a.size() || n>a.size()-off) return false;
    std::memcpy(dst,a.data()+off,n); return true;
}
static bool writeCore(void* ctx,uint32_t off,const uint8_t* src,unsigned n) {
    auto& a=*static_cast<CoreImage*>(ctx);
    if(off>a.size() || n>a.size()-off) return false;
    std::memcpy(a.data()+off,src,n); return true;
}
static void cpuStateTest(mz2000::Cpu& cpu) {
    // Prefix boundaries (JLS), individual microsteps and WAIT (CHIPS),
    // stack/alternate registers, I/O side effects, and HALT. Start in RAM.
    const uint8_t program[]={
        0xdd,0x21,0x00,0xc0,        // LD IX,C000h
        0xfd,0x21,0x00,0x60,        // LD IY,6000h
        0x31,0x00,0x90,             // LD SP,9000h
        0x3e,0x80,0xd3,0xe8,        // graphics window on
        0x3e,0x01,0xd3,0xf7,0xd3,0xf6,
        0xdd,0x36,0x00,0x81,        // LD (IX),81h, with video WAIT
        0xdd,0xcb,0x00,0x06,        // RLC (IX)
        0x08,0xd9,0x21,0x34,0x12,0xe5,0xd1,0xd9,0x08,
        0x3e,0x14,0xd3,0xe7,0x3e,0x20,0xd3,0xe4,
        0xdb,0xe4,0x32,0x00,0x60,0xfb,0x37,0x3f,0x76
    };
    m.setAudioSink(nullptr);
    CHECK(m.loadDat(program,sizeof program)); cpu.reset();
    CpuImage before{},after{},replay{},bad{};
    // Walk the first prefix at one-T-state boundaries, then make larger
    // jumps through the remaining code, and take snapshots in HALT too.
    for(unsigned i=0;i<26;++i) {
        CHECK(cpu.saveState(before.data(),before.size()));
        const auto id=CpuState::get32(before.data()+8);
        bad=before; bad[CpuState::HeaderSize]^=1;
        CHECK(cpu.restoreState(bad.data(),bad.size())==CpuState::Result::Invalid);
        bad=before; CpuState::seal(bad.data(),id==CpuState::Jls?CpuState::Chips:CpuState::Jls);
        CHECK(cpu.restoreState(bad.data(),bad.size())==CpuState::Result::WrongBackend);
        bad=before; bad[CpuState::HeaderSize+(id==CpuState::Jls?29:34)]=0xff;
        CpuState::seal(bad.data(),id);
        CHECK(cpu.restoreState(bad.data(),bad.size())==CpuState::Result::Invalid);
        CHECK(cpu.restoreState(before.data(),before.size()-1)==CpuState::Result::Invalid);
        CHECK(cpu.saveState(replay.data(),replay.size()) && replay==before);
        CHECK(MachineCoreState::save(m,writeCore,&coreBefore)==MachineCoreState::Result::Ok);
        const unsigned n=i<10?1:i<20?17:250;
        cpu.run(n);
        CHECK(cpu.saveState(after.data(),after.size()));
        CHECK(MachineCoreState::save(m,writeCore,&coreAfter)==MachineCoreState::Result::Ok);
        // Destroy the CPU state as well as memory/ports, then restore.
        m.powerOn(); cpu.reset();
        CHECK(MachineCoreState::restore(m,readCore,&coreBefore,coreBefore.size())==MachineCoreState::Result::Ok);
        CHECK(cpu.restoreState(before.data(),before.size())==CpuState::Result::Ok);
        CHECK(cpu.saveState(replay.data(),replay.size()) && replay==before);
        cpu.run(n);
        CHECK(cpu.saveState(replay.data(),replay.size()) && replay==after);
        CHECK(MachineCoreState::save(m,writeCore,&coreReplay)==MachineCoreState::Result::Ok);
        CHECK(coreReplay==coreAfter);
    }
    CHECK(m.read(0xc000)==3); // indexed write + RLC, not just a frozen CPU
    std::puts("CPU state: deterministic CORE/CPU replay and rejected corruption passed");
}
int main() {
    // Z80: open graphic window, select blue plane, write one pixel,
    // enable plane, halt. Executes from synthetic IPL, no copyrighted ROM.
    const uint8_t program[] = {0x3e,0x80,0xd3,0xe8,0x3e,0x01,0xd3,0xf7,
        0x32,0x00,0xc0,0xd3,0xf6,0x76};
    for (unsigned i=0; i<sizeof program; ++i) ipl[i]=program[i];
    m.setRoms(ipl,font); m.powerOn(); mz2000::Cpu cpu(m); cpu.run(10000);
    m.renderLine(0,line,Machine::Monitor::Colour);
    if (line[0]!=1 || line[1]!=0 || m.read(0xc000)!=1) return 1;
    // Same PIT polling loop as the boot-sound tape (without screen setup).
    const uint8_t sound[] = {0x3e,0x00,0xd3,0xe8,0x3e,0x14,0xd3,0xe7,
        0x3e,0x20,0xd3,0xe4,0xdb,0xe4,0xfe,0x11,0x3e,0x04,
        0x38,0x01,0x3c,0xd3,0xe3,0x18,0xf3};
    for (unsigned i=0; i<sizeof sound; ++i) ipl[i]=sound[i];
    m.setAudioSink(audio); m.powerOn(); cpu.reset(); cpu.run(400000);
    if (samples!=4800 || positive<1500 || negative<1500) return 1;
    // Cold IPL writes a small program through the upper RAM alias, then
    // NST switches to normal mapping and resets PC to zero.
    const uint8_t boot[] = {0x21,0x00,0x80,0x36,0x3e,0x23,0x36,0x5a,
        0x23,0x36,0x32,0x23,0x36,0x00,0x23,0x36,0x20,0x23,0x36,0x76,
        0x3e,0x02,0xd3,0xe2,0x76};
    for (unsigned i=0; i<sizeof boot; ++i) ipl[i]=boot[i];
    m.setAudioSink(nullptr); m.powerOn(); cpu.reset();
    for (unsigned i=0;i<1000;++i) cpu.run(17);
    if (m.iplMode() || m.read(0x2000)!=0x5a) return 1;
    // Many short slices must not accumulate instruction-end overrun.
    const unsigned delta=(m.frameTick()+Machine::FrameTicks-17000)%Machine::FrameTicks;
#ifdef MZ_Z80_JLS
    if (delta>Machine::LineTicks+32) return 1;
#else
    if (delta!=0) return 1;
#endif
    // Execute the raw binary directly from 0000h, not through IPL or tape.
    const uint8_t dat[] = {0x3e,0xa5,0x32,0x00,0x40,0x76};
    if (!m.loadDat(dat,sizeof dat)) return 1;
    cpu.reset(); cpu.run(1000);
    if (m.iplMode() || m.read(0x4000)!=0xa5) return 1;
    // MZT direct boot: HALT at load address, code starts one byte later.
    // PUSH/POP also verifies the stack chosen below the loaded body.
    uint8_t tape[128+12]{};
    tape[0]=1; tape[0x12]=12; tape[0x15]=0x60;
    tape[0x16]=1; tape[0x17]=0x60;
    const uint8_t body[]={0x76,0x21,0x34,0x12,0xe5,0xd1,0x7a,0x32,0x00,0x40,0x76,0x00};
    for(unsigned i=0;i<sizeof body;++i) tape[128+i]=body[i];
    uint16_t entry,stack;
    if(!m.tape().insert(tape,sizeof tape)||!m.bootTape(entry,stack)) return 1;
    cpu.start(entry,stack); cpu.run(1000);
    if(m.read(0x4000)!=0x12||m.read(0x5ffe)!=0x34||m.read(0x5fff)!=0x12) return 1;
    cpuStateTest(cpu);
    std::puts("MZ-2000 CPU smoke, PIT sound, NST, DAT/MZT and slice timing tests passed");
}
