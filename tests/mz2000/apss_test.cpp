// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::Machine;
using mz2000::Tape;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m, single, batch;
static std::vector<int16_t> a,b;
static void sa(int16_t v) { a.push_back(v); }
static void sb(int16_t v) { b.push_back(v); }
static void button(Machine& m,uint8_t bit) {
    m.out(0xe0,uint8_t(0xff & ~bit)); m.out(0xe0,0xff);
}
static bool data(Machine& m) { return (m.in(0xe1)&0x40)!=0; }
static void search(Machine& m,uint8_t bit) {
    // MZ-1Z001's APSS preparation is released on the FF press, before
    // the release edge that starts winding in this model.
    m.out(0xe0,0x7f); m.advance(200000);
    m.out(0xe0,uint8_t(0xff & ~bit)); m.advance(1000);
    m.out(0xe0,0xff);
}
static unsigned ones(unsigned v) {
    unsigned n=0; for(;v;v>>=1)n+=v&1;return n;
}
// Independent duration formula: leader and sync, two data copies, 256
// short pulses in between. Includes the two checksum bytes per copy.
static unsigned block(const uint8_t* p,unsigned n,unsigned leader,unsigned mark) {
    unsigned sum=0; for(unsigned i=0;i<n;++i)sum+=ones(p[i]);
    const unsigned longData=sum+ones(sum>>8)+ones(sum&255);
    const unsigned copy=(n+3)*2662+(n+2)*8*1327+longData*(2662-1327);
    return leader*1327+mark*(2662+1327)+2662+2*copy+256*1327;
}
static unsigned append(std::vector<uint8_t>& im,unsigned size,uint8_t seed) {
    unsigned off=im.size(); im.resize(off+128+size);
    im[off]=1; im[off+1]=seed; im[off+0x12]=uint8_t(size); im[off+0x13]=uint8_t(size>>8);
    for(unsigned i=0;i<size;++i)im[off+128+i]=uint8_t(seed+i*37);
    const auto* p=im.data()+off;
    return block(p,128,10000,40)+block(p+128,size,11000,20);
}
// Equivalent polling condition to the original BASIC at 04C0h: reset the
// 422-sample countdown whenever RDATA is high, finish on a long silence.
// The sample intervals are the instruction timing of its high/low loops.
static unsigned findGap(Machine& m) {
    unsigned low=0,t=0,high=0;
    while(t<16000000) {
        if(data(m)) { low=0; ++high; m.advance(50); t+=50; }
        else { if(++low==422) { CHECK(high>0); return t; } m.advance(61); t+=61; }
    }
    CHECK(false);return 0;
}
int main() {
    std::vector<uint8_t> im;
    const unsigned first=append(im,123,0x41);
    const unsigned second=append(im,77,0x42);
    const unsigned third=append(im,11,0x43);
    const unsigned end=first+second+third+2*Tape::GapTicks;
    CHECK(m.tape().insert(im.data(),im.size()));
    m.powerOn();
    // Preparation alone does not start the deck. Ordinary winding still
    // does not expose RDATA, even after a completed APSS operation.
    m.out(0xe0,0x7f);m.advance(200000);CHECK(!m.tape().moving()&&!data(m));
    m.out(0xe0,0xff);button(m,2);CHECK(m.tape().moving()&&!data(m));
    m.advance(500);CHECK(!data(m));button(m,8);CHECK(!m.tape().moving());
    m.powerOn();
    // Forward search from the first short pulse: 8x physical pulse timing.
    search(m,2);CHECK(m.tape().moving()&&!m.tape().playing()&&data(m));
    m.advance(83);CHECK(data(m));m.advance(1);CHECK(!data(m));
    m.advance(81);CHECK(!data(m));m.advance(1);CHECK(data(m));
    // The BASIC search loop finds the first inter-record gap, not a false
    // gap near the start; the mechanism still moves until explicit STOP.
    m.advance(1200000);
    const unsigned elapsed=166+1200000+findGap(m),pos=elapsed*8;
    CHECK(pos>=first && pos<first+Tape::GapTicks);
    CHECK(m.tape().moving()&&!data(m));button(m,8);CHECK(!m.tape().moving());
    m.advance(8000000);CHECK(!m.tape().moving());button(m,4);
    const unsigned remaining=first+Tape::GapTicks-pos;
    m.advance(remaining-1);CHECK(!data(m));m.advance(1);CHECK(data(m));
    // Reverse search back from the second record's leader into the same gap.
    m.advance(10000000);button(m,8);search(m,1);
    CHECK(m.tape().moving()&&!m.tape().playing());
    const unsigned reverse=findGap(m),rpos=first+Tape::GapTicks+10000000-reverse*8;
    CHECK(rpos>=first && rpos<first+Tape::GapTicks);
    button(m,8);button(m,4);
    m.advance(first+Tape::GapTicks-rpos);CHECK(data(m));
    // APSS uses the head during winding but does not automatically stop at
    // an inter-record gap. Check a whole forward pass and end-of-tape.
    m.powerOn();search(m,2);m.advance((first+Tape::GapTicks+7)/8);
    CHECK(m.tape().moving()&&!m.tape().atEnd());
    m.advance((end+7)/8);CHECK(!m.tape().moving()&&m.tape().atEnd()&&!data(m));
    search(m,1);m.advance((end+7)/8+1);CHECK(!m.tape().moving()&&!m.tape().atEnd());
    button(m,2);CHECK(!data(m));button(m,8);
    // PA6 auto-play after rewind, including APSS reverse at the beginning.
    m.powerOn();button(m,4);m.advance(1000);button(m,8);
    m.out(0xe0,0x3f);m.advance(200000);m.out(0xe0,0xbe);m.out(0xe0,0xbf);
    m.advance(125);CHECK(m.tape().playing()&&data(m));
    // STOP wins when multiple edges rise (8255 initialization).
    m.powerOn();m.out(0xe0,0);m.out(0xe0,0xff);CHECK(!m.tape().moving());
    // Single-tick and batched machines expose identical guest RDATA; winding
    // is intentionally silent on the monitor in both paths.
    CHECK(single.tape().insert(im.data(),im.size()));CHECK(batch.tape().insert(im.data(),im.size()));
    single.powerOn();batch.powerOn();search(single,2);search(batch,2);
    single.setAudioSink(sa);batch.setAudioSink(sb);
    for(unsigned n:{1u,83u,107u,25000u,55000u}) {
        for(unsigned i=0;i<n;++i)single.tick();batch.advance(n);
        CHECK(single.in(0xe1)==batch.in(0xe1)&&a==b);
        for(auto v:a)CHECK(v==0);a.clear();b.clear();
    }
    // Eject clears a pending APSS button; empty tape has no RDATA.
    m.powerOn();m.out(0xe0,0x7f);m.out(0xe0,0xfd);m.tape().eject();
    CHECK(!data(m)&&!m.tape().moving());CHECK(m.tape().insert(im.data(),im.size()));
    m.out(0xe0,0xff);CHECK(!data(m));
    std::puts("MZ APSS forward/reverse, guest gap detection and PCM tests passed");
}
