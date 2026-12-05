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
    std::puts("MZ-2000 CPU smoke and PIT sound tests passed");
}
