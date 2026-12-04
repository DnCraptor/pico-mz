#include "Cpu.h"
#include <cstdio>
using mz2000::Machine;
static Machine m;
static uint8_t ipl[2048], font[2048], line[640];
int main() {
    // Z80: open graphic window, select blue plane, write one pixel,
    // enable plane, halt. Executes from synthetic IPL, no copyrighted ROM.
    const uint8_t program[] = {0x3e,0x80,0xd3,0xe8,0x3e,0x01,0xd3,0xf7,
        0x32,0x00,0xc0,0xd3,0xf6,0x76};
    for (unsigned i=0; i<sizeof program; ++i) ipl[i]=program[i];
    m.setRoms(ipl,font); m.powerOn(); mz2000::Cpu cpu(m); cpu.run(10000);
    m.renderLine(0,line,Machine::Monitor::Colour);
    if (line[0]!=1 || line[1]!=0 || m.read(0xc000)!=1) return 1;
    std::puts("MZ-2000 CPU smoke test passed");
}
