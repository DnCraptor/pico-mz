// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::Tape;
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

static void button(Tape& t, uint8_t bit) {
    t.controls(0xff, uint8_t(0xff & ~bit));
    t.controls(uint8_t(0xff & ~bit), 0xff);
}
static void append(std::vector<uint8_t>& image, unsigned size, uint8_t seed) {
    const size_t pos = image.size();
    image.resize(pos + Tape::HeaderSize + size);
    image[pos] = 1;
    image[pos+1] = seed;
    image[pos+0x12] = uint8_t(size);
    image[pos+0x13] = uint8_t(size >> 8);
    for (unsigned i=0; i<size; ++i) image[pos+Tape::HeaderSize+i] = uint8_t(seed + i*37);
}
// Independent pulse oracle, with explicit high/low durations. Coalesce the
// silence at the end of a record with the inter-record gap when comparing.
struct Span { unsigned ticks; bool high; };
using Wave = std::vector<Span>;
static void span(Wave& wave, unsigned ticks, bool high) {
    if (!ticks) return;
    if (!wave.empty() && wave.back().high == high) wave.back().ticks += ticks;
    else wave.push_back({ticks, high});
}
static void pulse(Wave& wave, bool bit, unsigned n=1) {
    while (n--) { span(wave, bit?1332:667, true); span(wave, bit?1330:660, false); }
}
static void byte(Wave& wave, uint8_t value) {
    pulse(wave, true);
    for (int bit=7;bit>=0;--bit) pulse(wave, (value>>bit)&1);
}
static void block(Wave& wave, const uint8_t* data, unsigned n, unsigned leader, unsigned mark) {
    pulse(wave,false,leader); pulse(wave,true,mark); pulse(wave,false,mark); pulse(wave,true);
    for (unsigned copy=0;copy<2;++copy) {
        unsigned sum=0;
        for (unsigned i=0;i<n;++i) {
            byte(wave,data[i]);
            for (unsigned b=0;b<8;++b) sum+=(data[i]>>b)&1;
        }
        byte(wave,uint8_t(sum>>8)); byte(wave,uint8_t(sum)); pulse(wave,true);
        if (!copy) pulse(wave,false,256);
    }
}
static unsigned total(const Wave& wave) {
    unsigned ticks=0; for (const auto& s:wave) ticks+=s.ticks; return ticks;
}
static bool levelAt(const Wave& wave, unsigned ticks) {
    for (const auto& s:wave) { if (ticks<s.ticks) return s.high; ticks-=s.ticks; }
    return false;
}
static Machine slow, fast;
static std::vector<int16_t> a,b;
static void sa(int16_t v) { a.push_back(v); }
static void sb(int16_t v) { b.push_back(v); }
int main() {
    std::vector<uint8_t> image;
    append(image,4,0x55); append(image,17,0xaa); append(image,1,0x91);
    Tape t;
    CHECK(t.insert(image.data(),image.size())); CHECK(t.recordCount()==3);
    Wave expected;
    unsigned firstEnd=0;
    for (size_t pos=0;pos<image.size();) {
        unsigned n=Tape::bodySize(image.data()+pos);
        block(expected,image.data()+pos,128,10000,40);
        block(expected,image.data()+pos+128,n,11000,20);
        pos+=128+n;
        if (!firstEnd) firstEnd=total(expected);
        if (pos<image.size()) span(expected,4000000,false);
    }
    const unsigned end=total(expected);
    // Exact pulse output across all records, varying the synchronization span.
    button(t,4); Wave got;
    for(unsigned done=0; done<end;) {
        const unsigned n=std::min(123456u+(done%173),end-done);
        t.advanceMonitored(n,[&](unsigned ticks,bool high){span(got,ticks,high);});
        done+=n;
    }
    CHECK(t.atEnd() && !t.playing()); CHECK(got.size()==expected.size());
    for(size_t i=0;i<got.size();++i) {
        CHECK(got[i].ticks==expected[i].ticks); CHECK(got[i].high==expected[i].high);
    }
    // Boundary at the first record is not physical end of tape.
    t.rewind(); button(t,4); t.advanceTicks(firstEnd);
    CHECK(!t.atEnd() && t.playing() && !t.readData()); CHECK(t.portB()&8);
    t.advanceTicks(Tape::GapTicks-1); CHECK(!t.readData());
    t.advanceTicks(1); CHECK(t.readData());
    // Stop/resume on a gap and cross it backwards with 8x seek.
    button(t,8); button(t,1); t.advanceTicks(10); button(t,8); button(t,4);
    CHECK(!t.readData()); t.advanceTicks(79); CHECK(!t.readData());
    t.advanceTicks(1); CHECK(t.readData());
    button(t,8); button(t,1); t.advanceTicks(Tape::GapTicks/8+1); button(t,8); button(t,4);
    CHECK(t.readData()==levelAt(expected,firstEnd-8));
    t.advanceTicks(8); CHECK(!t.readData());
    // FF to the second record, then FF to end, REW across all three.
    t.rewind(); button(t,2); unsigned ff=(firstEnd+Tape::GapTicks)/8+50;
    t.advanceTicks(ff); button(t,8); button(t,4);
    CHECK(t.readData()==levelAt(expected,ff*8));
    t.advanceTicks(667); CHECK(t.readData()==levelAt(expected,ff*8+667));
    button(t,2); t.advanceTicks(end/8+1); CHECK(t.atEnd());
    button(t,1); t.advanceTicks(end/8+1); CHECK(!t.atEnd() && !t.moving());
    button(t,4); CHECK(t.readData()); t.advanceTicks(667); CHECK(!t.readData());
    // Auto-rewind/play: use a complete tape, not the end of a record.
    t.rewind(); t.controls(0,0x84); // PA5/PA6 low
    t.advanceTicks(firstEnd); CHECK(t.playing() && !t.atEnd());
    t.advanceTicks(end-firstEnd); CHECK(t.atEnd() && !t.playing() && t.moving());
    t.advanceTicks((end+7)/8); CHECK(t.playing() && !t.atEnd() && t.readData());
    // PCM and port equivalence on both sides of the first inter-record gap.
    CHECK(slow.tape().insert(image.data(),image.size())); CHECK(fast.tape().insert(image.data(),image.size()));
    slow.powerOn(); fast.powerOn(); button(slow.tape(),4); button(fast.tape(),4);
    slow.advance(firstEnd-1000); fast.advance(firstEnd-1000);
    slow.setAudioSink(sa); fast.setAudioSink(sb);
    for (unsigned n: {1000u,4000000u,1800u}) {
        for(unsigned i=0;i<n;++i) slow.tick();
        fast.advance(n); CHECK(slow.in(0xe1)==fast.in(0xe1)); CHECK(a==b); a.clear(); b.clear();
    }
    // Larger-than-64-KiB images, exact capacity, and malformed later records.
    std::vector<uint8_t> large;
    append(large,65535,1); append(large,Tape::MaxSize-large.size()-128,2);
    CHECK(large.size()==Tape::MaxSize); CHECK(t.insert(large.data(),large.size())); CHECK(t.recordCount()==2);
    CHECK(!t.insert(large.data(),large.size()-1)); CHECK(!t.inserted());
    large.push_back(0); CHECK(!t.insert(large.data(),large.size()));
    CHECK(!t.insert(image.data(),image.size()-1));
    image.push_back(0); CHECK(!t.insert(image.data(),image.size())); image.pop_back();
    image[132+0x12]=image[132+0x13]=0; CHECK(!t.insert(image.data(),image.size()));
    // Maximum record count (all one-byte bodies) cannot overrun the index.
    std::vector<uint8_t> many;
    while(many.size()+129<=Tape::MaxSize) append(many,1,3);
    CHECK(t.insert(many.data(),many.size())); CHECK(t.recordCount()==many.size()/129);
    std::puts("MZ-2000 multi-record tape tests passed");
}
