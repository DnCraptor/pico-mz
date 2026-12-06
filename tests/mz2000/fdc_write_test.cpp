// SPDX-License-Identifier: GPL-3.0-or-later
#include "Fdc.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using mz2000::D88;
using mz2000::Fdc;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
struct Image {
    std::vector<uint8_t> bytes;
    unsigned writes=0, reads=0;
    bool partialFailure=false;
    uint32_t lastOffset=0;
    unsigned lastSize=0;
    explicit Image(bool raw=false) : bytes(raw ? D88::RawSize : D88::HeaderSize,0) {
        if (raw) return;
        auto put32=[&](unsigned p,uint32_t v){for(unsigned i=0;i<4;++i) bytes[p+i]=uint8_t(v>>(8*i));};
        // Deliberately non-numeric sector order, two different lengths.
        for(unsigned t=0;t<2;++t) {
            put32(32+4*t,bytes.size());
            for(unsigned r : {2u,1u,3u}) {
                const unsigned n=r==3?128:256, p=bytes.size(); bytes.resize(p+16+n);
                bytes[p+1]=t; bytes[p+2]=r; bytes[p+3]=n==256?1:0;
                bytes[p+4]=3; bytes[p+14]=uint8_t(n); bytes[p+15]=uint8_t(n>>8);
                std::fill_n(bytes.data()+p+16,n,uint8_t(0x20+t+r));
            }
        }
        put32(28,bytes.size());
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& a=*static_cast<Image*>(ctx); ++a.reads;
        if(p>a.bytes.size() || n>a.bytes.size()-p) return false;
        std::memcpy(dst,a.bytes.data()+p,n);return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& a=*static_cast<Image*>(ctx); ++a.writes; a.lastOffset=p; a.lastSize=n;
        if(p>a.bytes.size() || n>a.bytes.size()-p) return false;
        std::memcpy(a.bytes.data()+p,src,a.partialFailure?n/2:n);
        return !a.partialFailure;
    }
};
int main() {
    Fdc f; Image d, raw(true), other, protectedDisk;
    protectedDisk.bytes[0x1a]=0x10;
    auto mount=[&](Image& a,unsigned drive,D88::Format fmt=D88::Format::D88,D88::Writer w=Image::write) {
        CHECK(f.mount(Image::read,&a,a.bytes.size(),drive,fmt,w)==D88::Mount::Ok);
    };
    auto out=[&](unsigned p,uint8_t v){f.out(p,uint8_t(~v));};
    auto in=[&](unsigned p){return uint8_t(~f.in(p));};
    auto cmd=[&](uint8_t v){out(0xd8,v);};
    auto status=[&](){return in(0xd8);};
    auto select=[&](unsigned d){f.out(0xdc,uint8_t(0x84|d));};
    auto start=[&](unsigned r,uint8_t c){out(0xda,r);cmd(c);if ((status()&3)!=Fdc::Busy) std::fprintf(stderr,"start r=%u c=%02x status=%02x\n",r,c,status());CHECK((status()&3)==Fdc::Busy);};
    auto wait=[&](){f.advance(Fdc::FirstDrqTicks);CHECK((status()&3)==3);};
    auto write=[&](unsigned n,uint8_t seed){for(unsigned i=0;i<n;++i)out(0xdb,uint8_t(seed+i));};
    auto read=[&](unsigned r,unsigned n,uint8_t seed){start(r,0x80);wait();for(unsigned i=0;i<n;++i)CHECK(in(0xdb)==uint8_t(seed+i));};
    mount(d,0);mount(raw,1,D88::Format::Raw2D);mount(other,2);mount(protectedDisk,3);
    CHECK(f.writable(0) && f.writable(1) && f.writable(2) && !f.writable(3));
    select(0);cmd(0);CHECK(!(status()&Fdc::Protect));
    const auto original=d.bytes;
    const unsigned h=D88::HeaderSize+272; // ID 1 follows ID 2 on disk
    start(1,0xa0);out(0xdb,0x99); // stale write before DRQ is ignored
    wait();write(255,0x10);CHECK(d.writes==0 && d.bytes==original);
    out(0xdb,0x0f);CHECK(status()==0 && d.writes==1 && d.lastOffset==h && d.lastSize==272);
    auto expected=original;for(unsigned i=0;i<256;++i)expected[h+16+i]=uint8_t(0x10+i);
    CHECK(d.bytes==expected);read(1,256,0x10);CHECK(status()==0 && d.reads==2);
    // Aborted staging must never be observed by reads or sent to the writer.
    start(1,0xa0);wait();write(17,0x33);cmd(0xd0);CHECK(status()==0);CHECK(d.bytes==expected);
    read(1,256,0x10);CHECK(d.reads==3);
    start(1,0xa0);wait();write(10,0x55);f.reset();CHECK(d.bytes==expected);read(1,256,0x10);
    start(1,0xa0);wait();write(5,0x66);select(2);CHECK(d.bytes==expected);select(0);read(1,256,0x10);
    // Multiple write, including a 128-byte sector and a missing successor.
    start(2,0xb0);wait();write(256,0x80);wait();write(128,0xa0);
    CHECK(status()==Fdc::Busy && in(0xda)==4);cmd(0xd8);CHECK(status()==0);
    read(2,256,0x80);CHECK(status()==0);read(3,128,0xa0);CHECK(status()==0);
    // Deleted mark can be written and removed. A preexisting data CRC is repaired.
    d.bytes[h+8]=0xb0;mount(d,0);start(1,0xa1);wait();write(256,0x40);CHECK(status()==0);
    CHECK(d.bytes[h+7]==0x10 && d.bytes[h+8]==0);read(1,256,0x40);CHECK(status()==Fdc::Deleted);
    start(1,0xa0);wait();write(256,0x50);CHECK(d.bytes[h+7]==0 && status()==0);
    // A separate drive may be replaced during staging without invalidating it.
    start(1,0xa0);wait();write(8,0);f.eject(2);mount(other,2);
    for(unsigned i=8;i<256;++i)out(0xdb,uint8_t(i));CHECK(status()==0);read(1,256,0);
    // RAW side 1, sector 16: only the target 256 bytes change.
    select(1);f.out(0xdd,1);start(16,0xa0);wait();write(256,0x70);CHECK(status()==0);
    CHECK(raw.lastOffset==31*256 && raw.lastSize==256 && raw.writes==1);
    for(unsigned i=0;i<raw.bytes.size();++i)CHECK(raw.bytes[i]==(i>=31*256&&i<32*256?uint8_t(0x70+i):0));
    read(16,256,0x70);CHECK(status()==0);out(0xda,16);cmd(0xa1);CHECK(status()==Fdc::WriteFault);
    CHECK(raw.writes==1);cmd(0xf0);CHECK(status()==Fdc::Busy);cmd(0xd0);CHECK(status()==0);
    // Read-only and header-protected images never call writer.
    select(3);cmd(0);CHECK(status()&Fdc::Protect);cmd(0xa0);CHECK(status()==Fdc::Protect);CHECK(!protectedDisk.writes);
    mount(other,2,D88::Format::D88,nullptr);select(2);cmd(0xa0);CHECK(status()==Fdc::Protect);
    // Model a partial storage failure; reject the command, discard stale cache
    // and disallow further writes until remount. No claim of SD atomicity.
    select(0);f.out(0xdd,0);d.partialFailure=true;start(1,0xa0);wait();write(256,0xee);
    CHECK(status()==Fdc::WriteFault && !f.writable(0));
    start(1,0x80);wait();for(unsigned i=0;i<256;++i)CHECK(in(0xdb)==d.bytes[h+16+i]);
    cmd(0xa0);CHECK(status()==Fdc::Protect);d.partialFailure=false;
    f.eject(0);mount(d,0);CHECK(f.writable(0));start(1,0xa0);wait();write(256,0x32);CHECK(status()==0);
    read(1,256,0x32);CHECK(status()==0);
    std::printf("FDC sector writes: PASS (sizeof Fdc=%zu)\n",sizeof(Fdc));
}
