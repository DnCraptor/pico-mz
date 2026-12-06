// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using mz2000::Machine;
using mz2000::D88;
using mz2000::Fdc;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
struct Image {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(D88::HeaderSize);
    unsigned reads=0;
    bool fail=false;
    static bool read(void* ctx, uint32_t offset, uint8_t* dst, unsigned n) {
        auto& im=*static_cast<Image*>(ctx); ++im.reads;
        if (im.fail || offset>im.bytes.size() || n>im.bytes.size()-offset) return false;
        std::memcpy(dst,im.bytes.data()+offset,n); return true;
    }
    void put16(unsigned p,unsigned v) { bytes[p]=uint8_t(v); bytes[p+1]=uint8_t(v>>8); }
    void put32(unsigned p,unsigned v) { put16(p,v); put16(p+2,v>>16); }
    void track(unsigned t,unsigned n,bool error=false,bool fm=false) {
        put32(0x20+4*t,bytes.size());
        for(unsigned r=1;r<=n;++r) {
            const unsigned p=bytes.size(); bytes.resize(p+16+256);
            bytes[p]=t/2; bytes[p+1]=t&1; bytes[p+2]=r; bytes[p+3]=1;
            put16(p+4,n); bytes[p+6]=fm?0x40:0;
            if(error && r==2) {bytes[p+7]=0x10;bytes[p+8]=0xb0;}
            put16(p+14,256);
            for(unsigned i=0;i<256;++i) bytes[p+16+i]=uint8_t(i+32*t+r);
        }
        put32(0x1c,bytes.size());
    }
};
static Machine m, slow;
static void out(unsigned port,uint8_t v) {m.out(port,uint8_t(~v));}
static uint8_t in(unsigned port) {return uint8_t(~m.in(port));}
static void cmd(uint8_t v) {out(0xd8,v);}
static uint8_t status() {return in(0xd8);}
static void data(unsigned t,unsigned r) {
    for(unsigned i=0;i<256;++i) CHECK(in(0xdb)==uint8_t(i+32*t+r));
}
static void wait() {
    CHECK((status()&3)==1); m.advance(399); CHECK((status()&3)==1);
    m.advance(1); CHECK((status()&3)==3);
}
int main() {
    Image im; im.track(0,3); im.track(1,2,true); im.track(2,1,false,true);
    CHECK(m.in(0xd8)==0xff); m.out(0xd9,0x12); CHECK(m.in(0xd9)==0xff);
    CHECK(m.fdc().mount(Image::read,&im,im.bytes.size())==D88::Mount::Ok);
    CHECK(im.reads==1); m.powerOn(); CHECK(m.fdc().inserted());
    m.out(0xdc,0x84); m.out(0xdd,0); // control ports are NOT inverted
    cmd(0x08); CHECK((status()&0x65)==0x64); CHECK(status()&Fdc::Index);
    m.advance(Fdc::IndexTicks); CHECK(!(status()&Fdc::Index));
    m.advance(Fdc::Revolution-Fdc::IndexTicks); CHECK(status()&Fdc::Index);
    CHECK(in(0xd9)==0); out(0xda,1); out(0xdb,0x76);
    cmd(0x80); CHECK(im.reads==2); CHECK(in(0xdb)==0x76); // stale byte before DRQ
    wait(); data(0,1); CHECK(status()==0);
    out(0xda,2); cmd(0x80); wait(); data(0,2); CHECK(im.reads==2); CHECK(status()==0);
    out(0xda,1); cmd(0x90); wait(); data(0,1); CHECK(in(0xda)==2); wait(); data(0,2);
    wait(); data(0,3); CHECK(in(0xda)==4); CHECK(status()==Fdc::Busy); CHECK(im.reads==2);
    m.advance(Fdc::SectorSearchTicks-1); CHECK(status()==Fdc::Busy);
    m.advance(1); CHECK(status()==Fdc::Rnf);
    out(0xda,1); cmd(0x80); cmd(0xd0); CHECK(!(status()&Fdc::Busy));
    cmd(0xa0); CHECK(status()==Fdc::Protect); cmd(0xf0); CHECK(status()==Fdc::Protect);
    // Both sides selected directly from DD bit zero. Deleted data and data CRC.
    m.out(0xdd,1); out(0xda,2); cmd(0x80); wait(); CHECK(status()&Fdc::Deleted);
    data(1,2); CHECK(status()==(Fdc::Deleted|Fdc::Crc)); CHECK(im.reads==3);
    out(0xda,1); cmd(0x82); CHECK(status()==Fdc::Rnf); // compare side 0 against head 1
    cmd(0x8a); wait(); data(1,1); CHECK(status()==0);
    cmd(0xc0); wait(); CHECK(in(0xdb)==0); CHECK(in(0xdb)==1); CHECK(in(0xdb)==1); CHECK(in(0xdb)==1);
    (void)in(0xdb); (void)in(0xdb); CHECK(status()==0); CHECK(in(0xda)==0);
    // Seek and step track register and head separately; density control DE.
    m.out(0xdd,0); out(0xdb,1); cmd(0x10); CHECK(in(0xd9)==1);
    out(0xda,1); cmd(0x80); CHECK(status()==Fdc::Rnf); // FM track, MFM selected
    m.out(0xde,1); cmd(0x80); wait(); data(2,1); CHECK(status()==0);
    cmd(0x60); CHECK(in(0xd9)==1); CHECK(status()&Fdc::Track0);
    cmd(0x00); CHECK(in(0xd9)==0); m.out(0xde,0);
    cmd(0x04); CHECK(!(status()&Fdc::Rnf));
    m.out(0xdc,0x85); CHECK(status()&Fdc::NotReady); cmd(0x80); CHECK(status()&Fdc::NotReady);
    m.out(0xdc,0x84); cmd(0x00); CHECK(!(status()&Fdc::NotReady));
    // JLS-style batch and CHIPS-style single ticks see the same delayed DRQ.
    CHECK(slow.fdc().mount(Image::read,&im,im.bytes.size())==D88::Mount::Ok);
    m.powerOn(); slow.powerOn(); m.out(0xd8,0x7f); slow.out(0xd8,0x7f);
    for(unsigned i=0;i<400;++i) slow.tick(); m.advance(400);
    CHECK(m.in(0xd8)==slow.in(0xd8)); CHECK(m.in(0xdb)==slow.in(0xdb));
    m.fdc().eject(); CHECK(m.in(0xd8)==0xff); slow.fdc().eject();
    // Bad offsets, wrong declared size, duplicate offsets, truncated sectors,
    // failed SD read, oversized tracks. No stale data from a previous cache.
    Image bad=im; bad.put32(0x1c,bad.bytes.size()-1);
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    // 2DD and padded D88 (DISK MONITOR-style): only the declared disk
    // is visible, regardless of the size of the physical file tail.
    bad=im; bad.bytes[0x1b]=0x10;
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Ok);
    const auto declared=bad.bytes.size();
    bad.bytes.resize(declared+43520,0xff);
    const auto noWrite=[](void*,uint32_t,const uint8_t*,unsigned)->bool {
        CHECK(false); return false;
    };
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size(),0,D88::Format::D88,noWrite)==D88::Mount::Ok);
    CHECK(!m.fdc().writable(0));
    m.out(0xdd,0); m.out(0xde,1); out(0xdb,1); cmd(0x10);
    out(0xda,1); cmd(0x80); wait(); data(2,1); CHECK(status()==0);
    out(0xdb,2); cmd(0x10); out(0xda,1); cmd(0x80); CHECK(status()==Fdc::Rnf);
    m.out(0xde,0); cmd(0x00);
    bad.put32(0x20+3*4,declared); // trailing data cannot become a track
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    bad=im; bad.put32(0x1c,bad.bytes.size()+1);
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    bad=im; bad.put32(0x20,0x10);
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    bad=im; bad.put32(0x24,D88::HeaderSize);
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    bad=im; bad.bytes[0x1b]=0x20;
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Invalid);
    bad=im; bad.put16(D88::HeaderSize+14,65535);
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Ok);
    cmd(0x80); CHECK(status()==Fdc::Rnf);
    bad=im; bad.fail=true;
    CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::IoError);
    bad=im; CHECK(m.fdc().mount(Image::read,&bad,bad.bytes.size())==D88::Mount::Ok);
    bad.fail=true; cmd(0x80); CHECK(status()==Fdc::Rnf);
    bad.fail=false; cmd(0x80); wait(); data(0,1); CHECK(status()==0);
    Image big; big.track(0,31);
    CHECK(m.fdc().mount(Image::read,&big,big.bytes.size())==D88::Mount::Invalid);
    std::printf("FDC/D88 tests passed; Fdc host sizeof=%zu bytes\n",sizeof(Fdc));
}
