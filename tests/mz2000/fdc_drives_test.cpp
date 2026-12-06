// SPDX-License-Identifier: GPL-3.0-or-later
#include "Fdc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using mz2000::D88;
using mz2000::Fdc;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
struct Image {
    std::vector<uint8_t> bytes;
    unsigned reads=0;
    bool fail=false;
    static uint8_t value(unsigned seed,unsigned t,unsigned r,unsigned i) { return uint8_t(seed+13*t+7*r+i); }
    Image(unsigned seed,bool raw=false) : bytes(raw?D88::RawSize:D88::HeaderSize) {
        if(raw) {
            for(unsigned t=0;t<D88::RawTracks;++t)
                for(unsigned r=1;r<=16;++r)
                    for(unsigned i=0;i<256;++i) bytes[(t*16+r-1)*256+i]=value(seed,t,r,i);
            return;
        }
        auto put32=[&](unsigned p,unsigned v){for(unsigned i=0;i<4;++i) bytes[p+i]=uint8_t(v>>(8*i));};
        for(unsigned t=0;t<4;++t) {
            put32(32+4*t,bytes.size());
            for(unsigned r=1;r<=16;++r) {
                const unsigned p=bytes.size(); bytes.resize(p+272);
                bytes[p]=t/2; bytes[p+1]=t&1; bytes[p+2]=r; bytes[p+3]=1;
                bytes[p+4]=16; bytes[p+15]=1;
                for(unsigned i=0;i<256;++i) bytes[p+16+i]=value(seed,t,r,i);
            }
        }
        put32(28,bytes.size());
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& im=*static_cast<Image*>(ctx); ++im.reads;
        if(im.fail || p>im.bytes.size() || n>im.bytes.size()-p) return false;
        std::memcpy(dst,im.bytes.data()+p,n); return true;
    }
};
int main() {
    Fdc f;
    Image a(0x10), b(0x40), c(0x70,true), d(0xa0), replacement(0xe0);
    auto mount=[&](Image& im,unsigned drive,D88::Format format=D88::Format::D88) {
        CHECK(f.mount(Image::read,&im,im.bytes.size(),drive,format)==D88::Mount::Ok);
    };
    auto out=[&](unsigned p,uint8_t v){f.out(p,uint8_t(~v));};
    auto in=[&](unsigned p){return uint8_t(~f.in(p));};
    auto select=[&](unsigned drive){f.out(0xdc,uint8_t(0x84|drive));};
    auto start=[&](unsigned t,unsigned r){
        f.out(0xdd,t&1); out(0xd9,t/2); out(0xda,r); out(0xd8,0x80);
        f.advance(Fdc::FirstDrqTicks); CHECK((in(0xd8)&3)==3);
    };
    auto finish=[&](unsigned seed,unsigned t,unsigned r){
        for(unsigned i=0;i<256;++i) CHECK(in(0xdb)==Image::value(seed,t,r,i));
        CHECK(in(0xd8)==0);
    };
    mount(a,0); mount(b,1); mount(c,2,D88::Format::Raw2D); mount(d,3);
    CHECK(a.reads==1 && b.reads==1 && c.reads==0 && d.reads==1);
    for(unsigned i=0;i<4;++i) CHECK(f.inserted(i));
    CHECK(!f.inserted(4));
    // Head of drive 1 moves to cylinder 1, other drives remain on cylinder 0.
    select(0); out(0xdb,1); out(0xd8,0x10); CHECK(in(0xd9)==1);
    start(2,1); finish(0x10,2,1); CHECK(a.reads==2);
    start(2,16); finish(0x10,2,16); CHECK(a.reads==2);
    select(1); start(0,1); finish(0x40,0,1); CHECK(b.reads==2);
    select(0); start(2,2); finish(0x10,2,2); CHECK(a.reads==3);
    // Another drive can be ejected or mounted without disturbing active DRQ/cache.
    start(2,3); f.eject(1); mount(replacement,1); finish(0x10,2,3); CHECK(a.reads==3);
    select(1); start(0,3); finish(0xe0,0,3);
    select(2); start(1,16); finish(0x70,1,16); CHECK(c.reads==1);
    start(1,1); finish(0x70,1,1); CHECK(c.reads==1);
    select(3); start(0,1); finish(0xa0,0,1);
    // Current media replacement invalidates even a same-track cache.
    mount(b,3); start(0,1); finish(0x40,0,1);
    // Switching drive during a transfer aborts it, never exposes stale bytes.
    start(0,2); select(1); CHECK((in(0xd8)&Fdc::Busy)==0);
    start(0,2); finish(0xe0,0,2);
    // Independent media survives cold reset; all head positions return to 0.
    f.reset(); for(unsigned i=0;i<4;++i) CHECK(f.inserted(i));
    select(0); start(0,1); finish(0x10,0,1);
    // Read all RAW sectors, including the last physical track, via the common cache.
    select(2);
    const unsigned oldReads=c.reads;
    for(unsigned t=0;t<D88::RawTracks;++t) {
        out(0xdb,uint8_t(t/2)); out(0xd8,0x10);
        for(unsigned r=1;r<=16;++r) { start(t,r); finish(0x70,t,r); }
    }
    CHECK(c.reads==oldReads+D88::RawTracks);
    CHECK(f.mount(Image::read,&c,c.bytes.size()-1,2,D88::Format::Raw2D)==D88::Mount::Invalid);
    CHECK(!f.inserted(2) && f.inserted(0) && f.inserted(1) && f.inserted(3));
    CHECK(in(0xd8)&Fdc::NotReady);
    out(0xd8,0x80); CHECK(in(0xd8)&Fdc::NotReady);
    select(1); CHECK(!(in(0xd8)&Fdc::NotReady));
    select(2);
    mount(c,2,D88::Format::Raw2D); c.fail=true;
    f.out(0xdd,1); out(0xda,1); out(0xd8,0x80); CHECK(in(0xd8)==Fdc::Rnf);
    c.fail=false; start(79,1); finish(0x70,79,1);
    CHECK(f.mount(Image::read,&a,a.bytes.size(),4)==D88::Mount::Invalid);
    for(unsigned i=0;i<4;++i) f.eject(i);
    CHECK(!f.inserted() && f.in(0xd8)==0xff);
    std::printf("Four drives / shared cache / RAW 2D: PASS (sizeof Fdc=%zu)\n",sizeof(Fdc));
}
