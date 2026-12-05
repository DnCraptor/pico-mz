// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
using mz2000::Pit8253;
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static void program(Pit8253& p, unsigned ch, unsigned mode, uint16_t count, bool bcd=false) {
    p.write(3, uint8_t((ch<<6) | 0x30 | (mode<<1) | unsigned(bcd)));
    p.write(ch, uint8_t(count)); p.write(ch, uint8_t(count>>8));
}
static unsigned read(Pit8253& p, unsigned ch) {
    p.write(3, uint8_t(ch<<6));
    const unsigned low=p.read(ch); return low | (unsigned(p.read(ch))<<8);
}
static void clocks(Pit8253& p, unsigned n) { while (n--) p.clock(0); }
int main() {
    Pit8253 p;
    // Mode 0: load on next clock, count to zero, gate pauses, count wraps.
    program(p,0,0,3); CHECK(!p.output(0)); p.gate(0,false);
    p.clock(0); CHECK(read(p,0)==3); clocks(p,4); CHECK(read(p,0)==3);
    p.gate(0,true); clocks(p,2); CHECK(read(p,0)==1 && !p.output(0));
    clocks(p,1); CHECK(read(p,0)==0 && p.output(0));
    clocks(p,1); CHECK(read(p,0)==0xffff);
    p.reset(); program(p,0,0,0); clocks(p,1); CHECK(read(p,0)==0);
    clocks(p,65535); CHECK(!p.output(0) && read(p,0)==1);
    clocks(p,1); CHECK(p.output(0));
    // Mode 1: trigger and retrigger; gate low does not pause one-shot.
    p.reset(); program(p,0,1,4); clocks(p,10); CHECK(p.output(0));
    p.pulseGates(); clocks(p,1); CHECK(!p.output(0)); clocks(p,2);
    p.pulseGates(); clocks(p,1); CHECK(read(p,0)==4 && !p.output(0));
    p.gate(0,false); clocks(p,4); CHECK(p.output(0));
    // Mode 2: active period continues after rewrite, low for one clock.
    p.reset(); program(p,0,2,4); clocks(p,1); CHECK(read(p,0)==4);
    clocks(p,1); p.write(0,6); p.write(0,0);
    clocks(p,2); CHECK(!p.output(0) && read(p,0)==1);
    clocks(p,1); CHECK(p.output(0) && read(p,0)==6);
    clocks(p,5); CHECK(!p.output(0)); p.gate(0,false); CHECK(p.output(0));
    p.gate(0,true); clocks(p,1); CHECK(read(p,0)==6);
    // Mode 3: odd/even duty, reload on each transition, even count readback.
    p.reset(); program(p,0,3,5); clocks(p,1); CHECK(read(p,0)==4);
    clocks(p,2); CHECK(p.output(0) && read(p,0)==0);
    clocks(p,1); CHECK(!p.output(0)); clocks(p,1); CHECK(!p.output(0));
    clocks(p,1); CHECK(p.output(0));
    p.reset(); program(p,0,7,6); clocks(p,1); clocks(p,2); CHECK(p.output(0));
    clocks(p,1); CHECK(!p.output(0)); clocks(p,3); CHECK(p.output(0));
    // Mode 4/5: one-clock strobes; mode 5 waits for gate trigger.
    for(unsigned mode=4;mode<=5;++mode) {
        p.reset(); program(p,0,mode,3);
        if(mode==5) { clocks(p,10); CHECK(p.output(0)); p.pulseGates(); }
        clocks(p,1); clocks(p,2); CHECK(p.output(0));
        clocks(p,1); CHECK(!p.output(0)); clocks(p,1); CHECK(p.output(0));
        clocks(p,12); CHECK(p.output(0));
    }
    // Access modes, latched snapshot (not overwritten by a second latch).
    p.reset(); program(p,0,0,0x1234); clocks(p,1); p.write(3,0);
    CHECK(p.read(0)==0x34); clocks(p,0x200); p.write(3,0);
    CHECK(p.read(0)==0x12 && read(p,0)==0x1034);
    p.write(3,0x10); p.write(0,0x12); clocks(p,1); CHECK(p.read(0)==0x12);
    p.write(3,0x20); p.write(0,0x12); clocks(p,1); CHECK(p.read(0)==0x12);
    // Valid BCD, zero = 10000, decimal borrow.
    p.reset(); program(p,0,0,0x0100,true); clocks(p,2); CHECK(read(p,0)==0x0099);
    clocks(p,99); CHECK(read(p,0)==0 && p.output(0));
    p.reset(); program(p,0,0,0,true); clocks(p,2); CHECK(read(p,0)==0x9999);
    // Cascade: OUT0 falling clocks 1, OUT1 falling clocks 2.
    p.reset(); program(p,2,0,2); program(p,1,2,2); program(p,0,2,4);
    clocks(p,4); CHECK(read(p,1)==2); // first OUT0 falling loads counter 1
    clocks(p,4); CHECK(read(p,1)==1 && read(p,2)==2);
    clocks(p,8); CHECK(read(p,2)==1 && !p.output(2));
    clocks(p,8); CHECK(read(p,2)==0 && p.output(2));
    // Machine-level port decode and independent /128 divider, including frame wrap.
    m.powerOn(); m.out(0xe7,0x30); m.out(0xe4,0xff); m.out(0xe4,0xff);
    constexpr unsigned ticks=Machine::FrameTicks*4+79;
    for(unsigned i=0;i<ticks;++i) m.tick();
    m.out(0xe7,0); const unsigned low=m.in(0xe4);
    CHECK((low | (unsigned(m.in(0xe4))<<8)) == 65535-(ticks/128-1));
    m.out(0xe7,0x32); m.out(0xe4,5); m.out(0xe4,0); m.out(0xf3,0);
    for(unsigned i=0;i<128;++i) m.tick();
    m.out(0xe7,0);
    CHECK(m.in(0xe4)==5 && m.in(0xe4)==0);
    std::puts("MZ-2000 PIT tests passed");
}
