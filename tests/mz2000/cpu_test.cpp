#include "Cpu.h"
#include <cstdio>
using mz2000::Machine;
static Machine m;
static uint8_t ipl[2048], font[2048], line[640];
static unsigned samples=0, positive=0, negative=0;
static void audio(int16_t v) { ++samples; positive += v>0; negative += v<0; }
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
    std::puts("MZ-2000 CPU smoke, PIT sound, NST, DAT/MZT and slice timing tests passed");
}
