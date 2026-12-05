// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>

using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine slow, fast;
static std::vector<int16_t> pcmSlow, pcmFast;
static void sinkSlow(int16_t v) { pcmSlow.push_back(v); }
static void sinkFast(int16_t v) { pcmFast.push_back(v); }
static uint32_t rng = 0x1eab349du;
static unsigned rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void span(unsigned n) {
    for (unsigned i=0; i<n; ++i) slow.tick();
    fast.advance(n);
    CHECK(slow.frameTick() == fast.frameTick());
    CHECK(slow.blanking() == fast.blanking());
    CHECK(slow.iplMode() == fast.iplMode());
    CHECK(slow.takeReset() == fast.takeReset());
    CHECK(slow.in(0xe1) == fast.in(0xe1));
    CHECK(slow.tape().playing() == fast.tape().playing());
    CHECK(slow.tape().atEnd() == fast.tape().atEnd());
    CHECK(pcmSlow.size() == pcmFast.size());
    CHECK(pcmSlow == pcmFast);
    pcmSlow.clear(); pcmFast.clear();
}
static void out(uint16_t p, uint8_t v) { slow.out(p,v); fast.out(p,v); }
static uint8_t in(uint16_t p) { auto a=slow.in(p), b=fast.in(p); CHECK(a==b); return a; }
int main() {
    std::array<uint8_t,384> tape{};
    tape[0x12] = 0; tape[0x13] = 1;
    for (unsigned i=128; i<tape.size(); ++i) tape[i]=uint8_t(rnd());
    CHECK(slow.tape().insert(tape.data(),tape.size()));
    CHECK(fast.tape().insert(tape.data(),tape.size()));
    slow.setAudioSink(sinkSlow); fast.setAudioSink(sinkFast);
    slow.powerOn(); fast.powerOn();
    out(0xe0,0); out(0xe0,4); // PLAY
    out(0xe7,0x34); out(0xe4,32); out(0xe4,0); // mode 2, LSB/MSB
    out(0xe7,0x76); out(0xe5,9); out(0xe5,0); // mode 3
    out(0xe7,0xb0); out(0xe6,16); out(0xe6,0); // mode 0
    for (unsigned i=0; i<16000; ++i) {
        span(rnd()%503);
        if (i%5==0) out(0xe3,uint8_t(4+(rnd()&1))); // PC2
        if (i%11==0) { out(0xe7,0); in(0xe4); in(0xe4); }
        if (i%17==0) { out(0xe7,0x40); in(0xe5); in(0xe5); }
        if (i%23==0) { out(0xe7,0x80); in(0xe6); in(0xe6); }
        if (i%191==0) out(0xf0,0); // pulse gate
    }
    // Fast forward/rewind/stop transitions, including rewind into leader.
    out(0xe0,0); out(0xe0,2); span(123456);
    out(0xe0,0); out(0xe0,0x41); span(1234567);
    out(0xe0,0); out(0xe0,8); span(70000);
    // Large PLAY spans cross entire blocks and the end-of-tape action.
    slow.tape().rewind(); fast.tape().rewind();
    out(0xe0,0); out(0xe0,0x24); span(45000000);
    // Delayed reset must use the original span, not its frame remainder.
    out(0xe2,0x0a); span(0); out(0xe2,2);
    span(39999); CHECK(!slow.iplMode()); span(1); CHECK(slow.iplMode());
    out(0xe2,0); out(0xe2,0x0a); span(0); out(0xe2,2);
    span(Machine::FrameTicks+2000); CHECK(slow.iplMode());
    // Exhaustive WAIT equivalence across one complete frame, including wrap.
    out(0xe8,0x80); // graphics window
    for (unsigned i=0;i<Machine::FrameTicks;++i) {
        const unsigned wait=fast.waitTicks(0xc000,0);
        CHECK((wait!=0)==fast.videoWait(0xc000));
        CHECK(fast.waitTicks(0x1000,0)==0);
        CHECK(fast.waitTicks(0xc000,wait)==0);
        if(wait) CHECK(fast.waitTicks(0xc000,wait-1)==1);
        span(1);
    }
    // Explicit pending-time projection and frame wrapping.
    const unsigned phase=fast.frameTick();
    for (unsigned i=0;i<4000;++i) {
        unsigned p=(phase+i)%Machine::FrameTicks, h=p%Machine::LineTicks;
        unsigned expect=(p<218*Machine::LineTicks && h>=2 && h<165)?165-h:0;
        CHECK(fast.waitTicks(0xc000,i)==expect);
    }
    // A direct read page must mirror the reference read path at every byte.
    // Test normal and IPL RAM, all E8 overlays and every graphics bank.
    for (unsigned normal=0; normal<2; ++normal) {
        fast.powerOn();
        if (normal) { fast.out(0xe2,2); fast.takeReset(); }
        for (unsigned mode : {0u,0x80u,0xc0u}) {
            fast.out(0xe8,uint8_t(mode));
            for (unsigned bank=0; bank<4; ++bank) {
                fast.out(0xf7,uint8_t(bank));
                for (unsigned page=0; page<32; ++page) {
                    const auto map=fast.memoryPage(page);
                    for (unsigned i=0;i<2048;++i) {
                        const uint16_t a=uint16_t((page<<11)|i);
                        const uint8_t v=uint8_t(rnd());
                        if (map.write) { CHECK(!map.contended); map.write[i]=v; }
                        else fast.write(a,v);
                        CHECK((map.read?map.read[i]:0xff)==fast.read(a));
                    }
                }
            }
        }
    }
    std::puts("MZ-2000 event batching: PCM, PIT, tape, BST and WAIT equivalent");
}
