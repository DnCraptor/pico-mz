// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
using mz2000::Beeper;
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static unsigned samples=0, pos=0, neg=0;
static void sink(int16_t v) { ++samples; pos += v>0; neg += v<0; }
int main() {
    Beeper b; int16_t v=0;
    // The 84th tick crosses the first sample boundary (250/3 ticks).
    for(unsigned i=0;i<83;++i) CHECK(!b.tick(false,v));
    CHECK(b.tick(true,v) && v==48); // only 1/250 of the sample was high
    // The remaining 2/250 units from that tick are carried into next sample.
    for(unsigned i=0;i<82;++i) CHECK(!b.tick(false,v));
    CHECK(b.tick(false,v) && v==96); // DC estimate remains below one LSB
    b.reset(); unsigned n=0;
    for(unsigned i=0;i<4000000;++i) if(b.tick(false,v)) { ++n; CHECK(v==0); }
    CHECK(n==48000);
    b.reset();
    for(unsigned i=0;i<4000000;++i) b.tick(true,v);
    CHECK(v==0); // constant high is DC, not a permanent PCM bias
    m.setAudioSink(sink); m.powerOn();
    for(unsigned i=0;i<400000;++i) {
        if(i%2000==0) m.out(0xe3, ((i/2000)&1) ? 4 : 5);
        m.tick();
    }
    CHECK(samples==4800 && pos>1800 && neg>1800);
    const unsigned previous=samples;
    m.setAudioSink(nullptr); for(unsigned i=0;i<1000;++i) m.tick(); CHECK(samples==previous);
    std::puts("MZ-2000 beeper tests passed");
}
