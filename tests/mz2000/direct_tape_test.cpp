// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using mz2000::Machine;
using mz2000::Tape;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static void append(std::vector<uint8_t>& tape, unsigned type, unsigned load,
                   unsigned entry, unsigned size, uint8_t seed) {
    const size_t pos=tape.size();
    tape.resize(pos+Tape::HeaderSize+size);
    auto* h=tape.data()+pos;
    h[0]=uint8_t(type); h[1]='T'; h[2]=13;
    auto word=[&](unsigned i,unsigned v){h[i]=uint8_t(v); h[i+1]=uint8_t(v>>8);};
    word(0x12,size); word(0x14,load); word(0x16,entry);
    for(unsigned i=0;i<size;++i) h[Tape::HeaderSize+i]=uint8_t(seed+i*17);
}
static void play(Tape& t) {t.controls(0xff,0xfb);t.controls(0xfb,0xff);}
int main() {
    auto readDisk=[](void*,uint32_t,uint8_t* p,unsigned n){std::memset(p,0,n);return true;};
    auto writeDisk=[](void*,uint32_t,const uint8_t*,unsigned){return true;};
    for(unsigned i=0;i<4;++i)
        CHECK(m.fdc().mount(readDisk,nullptr,mz2000::D88::RawSize,i,mz2000::D88::Format::Raw2D,
                            i==3?+writeDisk:nullptr)==mz2000::D88::Mount::Ok);
    m.powerOn();
    std::vector<uint8_t> image;
    append(image,1,0x7000,0x7004,256,0x35);
    const size_t firstSize=image.size();
    append(image,1,0x9000,0x9000,19,0x71);
    CHECK(m.tape().insert(image.data(),image.size()));
    uint16_t entry=0,stack=0;
    CHECK(m.bootTape(entry,stack));
    CHECK(entry==0x7004&&stack==0x7000&&!m.iplMode());
    CHECK(m.in(0xe0)==0xff&&m.in(0xe2)==0x58&&m.in(0xe8)==0x13);
    CHECK(m.takeReset()==Machine::Reset::None);
    for(unsigned i=0;i<256;++i) CHECK(m.read(uint16_t(0x7000+i))==image[128+i]);
    CHECK(!m.read(0x6fff)&&!m.read(0x7100)&&!m.read(0x9000));
    for(unsigned i=0;i<4;++i) CHECK(m.fdc().inserted(i)&&m.fdc().writable(i)==(i==3));
    CHECK(m.tape().recordCount()==2&&!m.tape().moving()&&!m.tape().atEnd());
    // Exact comparison with a standalone second record after the gap.
    Tape second; CHECK(second.insert(image.data()+firstSize,image.size()-firstSize));
    play(m.tape()); CHECK(!m.tape().readData());
    m.tape().advanceTicks(Tape::GapTicks-1); CHECK(!m.tape().readData());
    m.tape().advanceTicks(1); CHECK(m.tape().readData()); play(second);
    for(unsigned i=0;!second.atEnd();++i) {
        CHECK(i<1000000);
        CHECK(m.tape().readData()==second.readData());
        m.tape().advanceTicks(101); second.advanceTicks(101);
    }
    CHECK(m.tape().atEnd()&&!m.tape().moving());
    // A rejected direct boot leaves the running guest and tape intact.
    for(auto type:{2u,0xc8u,1u}) {
        std::vector<uint8_t> bad;
        unsigned load=type==1?0xfff0:0, exec=load;
        append(bad,type,load,exec,32,0x88);
        CHECK(m.tape().insert(bad.data(),bad.size()));
        play(m.tape()); m.advance(177); m.write(0x4321,0x98);
        const unsigned phase=m.frameTick();
        const bool level=m.tape().readData();
        CHECK(!m.bootTape(entry,stack));
        CHECK(entry==0x7004&&stack==0x7000&&m.read(0x4321)==0x98&&m.frameTick()==phase);
        CHECK(m.tape().playing()&&m.tape().readData()==level&&!m.iplMode());
        m.tape().eject();
    }
    std::vector<uint8_t> badEntry; append(badEntry,1,0x8000,0x9000,16,0);
    CHECK(m.tape().insert(badEntry.data(),badEntry.size())); CHECK(!m.bootTape(entry,stack));
    // IPL-style alias and boot header at 4F00h, with the data copied last.
    std::vector<uint8_t> legacy; append(legacy,1,0x8000,0,512,0x53);
    CHECK(m.tape().insert(legacy.data(),legacy.size())); CHECK(m.bootTape(entry,stack));
    CHECK(entry==0&&stack==0xffff&&m.tape().atEnd()&&!m.tape().moving());
    for(unsigned i=0;i<512;++i) CHECK(m.read(uint16_t(i))==legacy[128+i]);
    for(unsigned i=0;i<128;++i) CHECK(m.read(uint16_t(0x4f00+i))==legacy[i]);
    std::vector<uint8_t> large; append(large,1,0,0,65535,0x87);
    CHECK(m.tape().insert(large.data(),large.size())); CHECK(m.bootTape(entry,stack));
    for(unsigned i=0;i<65535;++i) CHECK(m.read(uint16_t(i))==large[128+i]);
    CHECK(!m.read(0xffff));
    m.tape().eject(); CHECK(!m.bootTape(entry,stack));
    std::puts("MZ direct tape boot: addressing, legacy alias, multi-record, rejection and media preservation passed");
}
