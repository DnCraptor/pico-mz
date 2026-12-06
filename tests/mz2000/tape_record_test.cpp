// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace mz2000;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m, reference;
static uint8_t image[Tape::MaxSize];
static void button(unsigned bit) { m.out(0xe0,uint8_t(0xff & ~bit)); m.out(0xe0,0xff); }
static bool directPC=false;
static void pulse(bool bit) {
    // BSR as in the original MZ-1Z001 SAVE routines at 051Dh/0535h.
    if (directPC) m.out(0xe2,uint8_t(m.in(0xe2)|0x80)); else m.out(0xe3,0x0f);
    m.advance(bit?1332:667);
    if (directPC) m.out(0xe2,uint8_t(m.in(0xe2)&0x7f)); else m.out(0xe3,0x0e);
    m.advance(bit?1330:660);
}
static void byte(uint8_t value) { pulse(true); for (int bit=7;bit>=0;--bit) pulse((value>>bit)&1); }
static void repeat(bool b,unsigned n) { while(n--) pulse(b); }
static void block(const uint8_t* p,unsigned n,unsigned mark,bool corrupt=false) {
    repeat(false,10000); repeat(true,mark); repeat(false,mark); pulse(true);
    unsigned sum=0;
    for(unsigned i=0;i<n;++i) for(unsigned j=0;j<8;++j) sum+=(p[i]>>j)&1;
    for(unsigned copy=0;copy<2;++copy) {
        for(unsigned i=0;i<n;++i) byte(uint8_t(p[i] ^ ((corrupt && copy && !i)?1:0)));
        byte(uint8_t(sum>>8)); byte(uint8_t(sum)); pulse(true);
        if(!copy) repeat(false,256);
    }
}
static std::vector<uint8_t> record(unsigned size,uint8_t seed) {
    std::vector<uint8_t> b(128+size); b[0]=2; b[1]=seed; b[0x12]=uint8_t(size); b[0x13]=uint8_t(size>>8);
    for(unsigned i=128;i<b.size();++i) b[i]=uint8_t(i*37+seed); return b;
}
static void start() { m.out(0xe3,0x0c); button(4); }
static void writeRecord(const std::vector<uint8_t>& b,bool corrupt=false) {
    start(); CHECK(m.tape().recording());
    block(b.data(),128,40); block(b.data()+128,b.size()-128,20,corrupt);
    button(8); m.out(0xe3,0x0d); CHECK(!m.tape().recording());
}
int main() {
    m.powerOn(); auto& t=m.tape(); auto a=record(17,0x41), b=record(128,0x42);
    CHECK(t.blank(image,sizeof image)); CHECK(t.inserted()&&!t.recordCount()&&!t.firstHeader());
    CHECK((m.in(0xe1)&0x38)==8); button(1); m.advance(10000); CHECK(!t.moving());
    writeRecord(a); CHECK(t.recordResult()==TapeRecorder::Result::Complete);
    CHECK(t.dirty()&&t.size()==a.size()&&t.recordCount()==1&&!std::memcmp(t.data(),a.data(),a.size()));
    writeRecord(b,true); CHECK(t.recordResult()==TapeRecorder::Result::Invalid);
    CHECK(t.size()==a.size()&&t.recordCount()==1&&!std::memcmp(t.data(),a.data(),a.size()));
    directPC=true; writeRecord(b); directPC=false; CHECK(t.recordResult()==TapeRecorder::Result::Complete&&t.recordCount()==2);
    CHECK(t.size()==a.size()+b.size()&&!std::memcmp(t.data()+a.size(),b.data(),b.size()));
    t.markSaved(); CHECK(!t.dirty());
    start(); pulse(true); button(8); CHECK(t.recordResult()==TapeRecorder::Result::Invalid&&!t.dirty());
    start(); pulse(true); m.powerOn(); CHECK(!t.recording()&&t.recordCount()==2&&!t.dirty());
    // The recorded image plays identically to a separately inserted MZT.
    std::vector<uint8_t> all=a; all.insert(all.end(),b.begin(),b.end());
    CHECK(reference.tape().insert(all.data(),all.size())); reference.powerOn();
    button(4); reference.out(0xe0,0xfb); reference.out(0xe0,0xff);
    for(unsigned i=0;i<300000;++i) { CHECK(t.readData()==reference.tape().readData()); m.advance(233); reference.advance(233); }
    CHECK(t.atEnd()==reference.tape().atEnd());
    CHECK(t.blank(image,129)); start(); block(a.data(),128,40); button(8);
    CHECK(t.recordResult()==TapeRecorder::Result::Full&&!t.size()&&!t.dirty());
    // Maximum 16-bit body length and wrapping population-count checksum.
    auto large=record(65535,0xff);
    CHECK(t.blank(image,large.size())); writeRecord(large);
    CHECK(t.recordResult()==TapeRecorder::Result::Complete&&t.size()==large.size());
    CHECK(!std::memcmp(t.data(),large.data(),large.size())&&(m.in(0xe1)&0x10));
    CHECK(t.insert(a.data(),a.size())); start(); CHECK(!t.recording());
    CHECK(t.size()==a.size()&&!t.dirty()&&!t.ramCassette());
    std::puts("MZ cassette recording, checksum, duplicate, append and replay tests passed");
}
