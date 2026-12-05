// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine slow, fast, silent;
static std::vector<int16_t> a,b,c;
static void sa(int16_t v) { a.push_back(v); }
static void sb(int16_t v) { b.push_back(v); }
static void sc(int16_t v) { c.push_back(v); }
static void control(uint8_t v) { slow.out(0xe0,0); fast.out(0xe0,0); slow.out(0xe0,v); fast.out(0xe0,v); }
static void span(unsigned n) {
    for (unsigned i=0;i<n;++i) slow.tick();
    fast.advance(n);
    CHECK(slow.in(0xe1)==fast.in(0xe1));
    CHECK(slow.tape().playing()==fast.tape().playing());
    CHECK(slow.tape().atEnd()==fast.tape().atEnd());
    CHECK(a==b);
}
static void clear() { a.clear(); b.clear(); c.clear(); }
int main() {
    std::array<uint8_t,384> image{};
    image[0x13]=1;
    CHECK(slow.tape().insert(image.data(),image.size()));
    CHECK(fast.tape().insert(image.data(),image.size()));
    CHECK(silent.tape().insert(image.data(),image.size()));
    slow.setAudioSink(sa); fast.setAudioSink(sb); silent.setAudioSink(sc);
    slow.powerOn(); fast.powerOn(); silent.powerOn();
    CHECK(slow.tapeMonitor() && fast.tapeMonitor());
    span(4000); for(auto v:a) CHECK(v==0); clear();
    // Start on a PCM boundary (4000 ticks = 48 samples), read high for 667 T.
    control(4); span(10000);
    CHECK(a.size()==120); CHECK(a.front()==2989); // 3000 - 3000/256
    bool pos=false, neg=false;
    for(auto v:a) { pos|=v>0; neg|=v<0; CHECK(v>=-3000 && v<=3000); }
    CHECK(pos && neg); clear();
    // Arbitrarily chunked PLAY, stop, fast forward and rewind/autoplay.
    for(unsigned i=0;i<1000;++i) {
        if(i%17==0) { slow.out(0xe3,4+(i&1)); fast.out(0xe3,4+(i&1)); }
        span((i*79)%1201); clear();
    }
    control(8); span(2000); clear();
    control(2); span(15000); clear();
    control(1); span(200000); clear(); // rewind with auto-play
    // Monitoring must not change the guest's tape state or PC2-only PCM.
    slow.setTapeMonitor(false); fast.setTapeMonitor(false); silent.setTapeMonitor(false);
    slow.powerOn(); fast.powerOn(); silent.powerOn();
    CHECK(!slow.tapeMonitor() && !fast.tapeMonitor());
    control(4); silent.out(0xe0,0); silent.out(0xe0,4);
    for(unsigned i=0;i<200;++i) {
        uint8_t pc2=4+(i&1);
        slow.out(0xe3,pc2); fast.out(0xe3,pc2); silent.out(0xe3,pc2);
        span(253); silent.advance(253);
        CHECK(a==c); CHECK(slow.in(0xe1)==silent.in(0xe1)); clear();
    }
    // Enable mid-pulse and cross multiple sample/pulse boundaries.
    slow.setTapeMonitor(true); fast.setTapeMonitor(true);
    span(1378); silent.advance(1378); CHECK(a!=c);
    CHECK(slow.in(0xe1)==silent.in(0xe1)); clear();
    slow.tape().eject(); fast.tape().eject();
    slow.powerOn(); fast.powerOn(); span(4000000);
    CHECK(a.size()==48000); for(auto v:a) CHECK(v==0);
    std::puts("MZ-2000 tape monitor tests passed");
}
