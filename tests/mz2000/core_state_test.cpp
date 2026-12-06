// SPDX-License-Identifier: GPL-3.0-or-later
#include "MachineCoreState.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace mz2000;
using Core=MachineCoreState;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine a,b;
static uint8_t ipl[Machine::RomSize], font[Machine::RomSize], wrong[Machine::RomSize];
static std::vector<int16_t> sa,sb;
static void audioA(int16_t v) { sa.push_back(v); }
static void audioB(int16_t v) { sb.push_back(v); }
struct Image {
    std::vector<uint8_t> bytes=std::vector<uint8_t>(Core::Size);
    unsigned calls=0, fail=UINT32_MAX, mutate=UINT32_MAX;
    static bool read(void* ctx,uint32_t p,uint8_t* d,unsigned n) {
        auto& f=*static_cast<Image*>(ctx); const unsigned call=f.calls++;
        if (call==f.fail || p>f.bytes.size() || n>f.bytes.size()-p) return false;
        std::memcpy(d,f.bytes.data()+p,n); if (call==f.mutate) d[0]^=1; return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* d,unsigned n) {
        auto& f=*static_cast<Image*>(ctx);
        if (f.calls++==f.fail || p>f.bytes.size() || n>f.bytes.size()-p) return false;
        std::memcpy(f.bytes.data()+p,d,n); return true;
    }
};
static Image snapshot(const Machine& m) { Image f; CHECK(Core::save(m,Image::write,&f)==Core::Result::Ok); f.calls=0; return f; }
static Core::Result restore(Machine& m,Image& f) { f.calls=0;return Core::restore(m,Image::read,&f,f.bytes.size()); }
static void compare() { CHECK(snapshot(a).bytes==snapshot(b).bytes); }
static void setup() {
    for(unsigned i=0;i<sizeof ipl;++i) { ipl[i]=uint8_t(i*17+3);font[i]=uint8_t(i*29+5); }
    a.setRoms(ipl,font); b.setRoms(ipl,font);
    a.powerOn(); b.powerOn(); a.setAudioSink(audioA); b.setAudioSink(audioB);
    a.out(0xe2,0x5a); CHECK(a.takeReset()==Machine::Reset::Normal);
    for(unsigned i=0;i<65536;++i) a.write(uint16_t(i),uint8_t((i>>8)^i^0x5a));
    a.out(0xe8,0x93);
    for(unsigned p=1;p<=3;++p) { a.out(0xf7,p); for(unsigned i=0;i<16384;++i) a.write(uint16_t(0xc000+i),uint8_t(i*3+p)); }
    a.out(0xe8,0xf3); for(unsigned i=0;i<2048;++i) a.write(uint16_t(0xd000+i),uint8_t(i));
    a.out(0xf4,3); a.out(0xf5,6); a.out(0xf6,7); a.out(0xe0,0xfe);
    a.out(0xe7,0x36);a.out(0xe4,0x15);a.out(0xe4,0);
    a.out(0xe7,0x74);a.out(0xe5,3);a.out(0xe5,0);
    a.out(0xe7,0xb1);a.out(0xe6,0x41); // half-written LSB/MSB
    a.out(0xe2,0x5c); a.advance(15987); a.out(0xe7,0); (void)a.in(0xe4); // latch, MSB pending
    a.out(0xe2,0x54); a.advance(73); // pending BST and fractional PCM
    a.setTapeMonitor(false);
}
int main() {
    setup(); Image image=snapshot(a); CHECK(image.bytes.size()==116864);
    b.key(3,7,true); for(unsigned y=0;y<Machine::Height;++y) { b.takeVideoDirty(y,0); b.takeVideoDirty(y,1); }
    CHECK(restore(b,image)==Core::Result::Ok); compare();
    CHECK((b.in(0xe1)&0x80)!=0); CHECK(b.takeVideoDirty(0,0)&&b.takeVideoDirty(199,1));
    uint8_t lineA[Machine::Width],lineB[Machine::Width];
    for(unsigned y=0;y<Machine::Height;++y) { a.renderLine(y,lineA,Machine::Monitor::Colour); b.renderLine(y,lineB,Machine::Monitor::Colour); CHECK(!std::memcmp(lineA,lineB,sizeof lineA)); }
    CHECK(a.in(0xe4)==b.in(0xe4)); a.out(0xe6,0); b.out(0xe6,0);
    sa.clear(); sb.clear();
    for(unsigned n:{1u,31u,128u,253u,999u,39000u,100000u}) {
        a.advance(n); b.advance(n); CHECK(sa==sb); CHECK(a.in(0xe1)==b.in(0xe1));
        CHECK(a.takeReset()==b.takeReset()); compare();
    }
    // Corrupt/truncate, bad ROM and first-pass I/O: no change at all.
    const auto before=snapshot(b).bytes;
    Image bad=image; bad.bytes.back()^=1; CHECK(restore(b,bad)==Core::Result::Invalid); CHECK(snapshot(b).bytes==before);
    bad=image; bad.bytes[8]=2; CHECK(restore(b,bad)==Core::Result::Invalid);
    bad=image; bad.bytes[Core::HeaderSize+80]=128; CHECK(restore(b,bad)==Core::Result::Invalid);
    bad=image; bad.bytes.pop_back(); CHECK(restore(b,bad)==Core::Result::Invalid);
    bad=image; bad.fail=3; CHECK(restore(b,bad)==Core::Result::IoError); CHECK(snapshot(b).bytes==before);
    b.setRoms(wrong,font); CHECK(restore(b,image)==Core::Result::WrongRom); b.setRoms(ipl,font); CHECK(snapshot(b).bytes==before);
    // I/O failure or changed source on commit pass must never report success.
    const unsigned firstCommit=2+(Core::PayloadSize-Core::ControlSize+511)/512;
    bad=image; bad.fail=firstCommit+1; CHECK(restore(b,bad)==Core::Result::Partial);
    bad=image; bad.mutate=firstCommit; CHECK(restore(b,bad)==Core::Result::Partial);
    CHECK(restore(b,image)==Core::Result::Ok);
    // Failed save never publishes the final valid header.
    bad=Image{}; bad.fail=5; CHECK(Core::save(a,Image::write,&bad)==Core::Result::IoError);
    CHECK(restore(b,bad)==Core::Result::Invalid);
    // The CORE layer leaves mounted tape untouched (outer state owns media).
    uint8_t tape[129]{}; tape[0]=1; tape[0x12]=1;
    CHECK(b.tape().insert(tape,sizeof tape)); CHECK(restore(b,image)==Core::Result::Ok); CHECK(b.tape().inserted());
    std::puts("MZ CORE snapshot validation, memory, PIT, PCM and reset round-trip passed");
}
