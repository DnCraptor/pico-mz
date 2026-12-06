// SPDX-License-Identifier: GPL-3.0-or-later
#include "Fdc.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::D88;
using mz2000::Fdc;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
struct Image {
    std::vector<uint8_t> bytes;
    D88::Format format;
    unsigned writes=0, offset=0, size=0;
    bool fail=false;
    explicit Image(D88::Format fmt, bool extended=false):format(fmt) {
        constexpr unsigned span=D88::StandardTrackBytes;
        if (fmt==D88::Format::Raw2D) { bytes.resize(D88::RawSize,0x33); return; }
        const unsigned head=fmt==D88::Format::D88?D88::HeaderSize:256;
        bytes.resize(head+span*2,0);
        if (fmt==D88::Format::D88) {
            auto put32=[&](unsigned p,unsigned v){for(unsigned j=0;j<4;++j)bytes[p+j]=uint8_t(v>>(8*j));};
            put32(28,bytes.size());put32(32,head);put32(36,head+span);
            for (unsigned t=0;t<2;++t) for (unsigned i=0;i<16;++i) {
                auto* h=bytes.data()+head+t*span+i*272;
                h[1]=t;h[2]=i+1;h[3]=1;h[4]=16;h[15]=1;
                std::fill_n(h+16,256,0x33);
            }
        } else {
            std::memcpy(bytes.data(),extended?"EXTENDED CPC DSK File\r\nDisk-Info\r\n":"MV - CPCEMU Disk-File\r\nDisk-Info\r\n",34);
            bytes[0x30]=1;bytes[0x31]=2;
            if(extended) bytes[0x34]=bytes[0x35]=span/256;
            else bytes[0x33]=span/256;
            for(unsigned t=0;t<2;++t) {
                auto* h=bytes.data()+head+t*span;
                std::memcpy(h,"Track-Info\r\n",12);h[0x11]=t;h[0x12]=1;h[0x13]=2;h[0x14]=1;h[0x15]=16;
                for(unsigned i=0;i<16;++i){auto* id=h+0x18+8*i;id[1]=t;id[2]=i+1;id[3]=1;id[7]=1;}
                std::fill_n(h+256,4096,0x33);
            }
        }
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& a=*static_cast<Image*>(ctx);
        if(p>a.bytes.size() || n>a.bytes.size()-p)return false;
        std::memcpy(dst,a.bytes.data()+p,n);return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& a=*static_cast<Image*>(ctx);++a.writes;a.offset=p;a.size=n;
        if(p>a.bytes.size() || n>a.bytes.size()-p)return false;
        std::memcpy(a.bytes.data()+p,src,a.fail?n/2:n);return !a.fail;
    }
};
// MFM formatting tokens: a real formatter can vary gap lengths and order.
static std::vector<uint8_t> stream(bool deleted=false,bool duplicate=false,bool shortField=false,
                                   bool wrongSide=false,bool specialData=false,bool extra=false) {
    std::vector<uint8_t> v;
    auto add=[&](unsigned n,uint8_t b){v.insert(v.end(),n,b);};
    add(80,0x4e);add(12,0);add(3,0xf6);add(1,0xfc);add(50,0x4e);
    unsigned crcs=0;
    for(unsigned i=0;i<16;++i) {
        const unsigned r=duplicate&&i==15?2:16-i;
        add(12,0);add(3,0xf5);add(1,0xfe);add(1,0);add(1,wrongSide?0:1);add(1,r);add(1,1);add(1,0xf7);++crcs;
        add(22,0x4e);add(12,0);add(3,0xf5);add(1,deleted&&r==16?0xf8:0xfb);
        add(shortField&&i==15?255:256,uint8_t(specialData&&i==15?0xf5:0x40+r));
        add(1,0xf7);++crcs;add(54,0x4e);
    }
    if(extra){add(3,0xf5);add(1,0xfe);}
    CHECK(v.size()+crcs<D88::MfmTrackBytes);
    add(D88::MfmTrackBytes-v.size()-crcs,0x4e);return v;
}
int main() {
    Fdc f;
    auto out=[&](unsigned p,uint8_t v){f.out(p,uint8_t(~v));};
    auto in=[&](unsigned p){return uint8_t(~f.in(p));};
    auto cmd=[&](uint8_t v){out(0xd8,v);};
    auto status=[&](){return in(0xd8);};
    auto mount=[&](Image& a,unsigned drive=3,D88::Writer w=Image::write){CHECK(f.mount(Image::read,&a,a.bytes.size(),drive,a.format,w)==D88::Mount::Ok);};
    auto select=[&](){f.out(0xdc,0x87);f.out(0xdd,1);f.out(0xde,0);cmd(0);};
    auto begin=[&](){cmd(0xf4);CHECK(status()==Fdc::Busy);out(0xdb,0x99);f.advance(Fdc::FirstDrqTicks);CHECK(status()==(Fdc::Busy|Fdc::Drq));};
    auto send=[&](const std::vector<uint8_t>& v){begin();for(auto b:v){CHECK(status()==(Fdc::Busy|Fdc::Drq));out(0xdb,b);}};
    auto read=[&](unsigned r,uint8_t value,uint8_t st=0){out(0xda,r);cmd(0x80);f.advance(Fdc::FirstDrqTicks);for(unsigned j=0;j<256;++j)CHECK(in(0xdb)==value);CHECK(status()==st);};
    Image other(D88::Format::Raw2D);mount(other,0);const auto otherBefore=other.bytes;
    for(unsigned fmt=0;fmt<4;++fmt) {
        Image a(fmt==0?D88::Format::D88:fmt==1?D88::Format::Raw2D:D88::Format::Dsk,fmt==3);
        mount(a);select();const auto before=a.bytes;
        const auto good=stream(fmt!=1);
        // No writes until the entire revolution, including trailing gap.
        begin();for(unsigned i=0;i<good.size()-1;++i)out(0xdb,good[i]);
        CHECK(a.writes==0 && a.bytes==before && status()==(Fdc::Busy|Fdc::Drq));
        // Another drive can be changed while a track is being staged.
        f.eject(0);mount(other,0);out(0xdb,good.back());CHECK(status()==0 && a.writes==1);
        const unsigned offset=fmt==0?D88::HeaderSize+4352:fmt==1?4096:256+4352;
        const unsigned size=fmt==1?4096:4352;
        CHECK(a.offset==offset && a.size==size && a.bytes.size()==before.size());
        CHECK(std::equal(before.begin(),before.begin()+offset,a.bytes.begin()));
        CHECK(std::equal(before.begin()+offset+size,before.end(),a.bytes.begin()+offset+size));
        CHECK(other.bytes==otherBefore && other.writes==0);
        for(unsigned r=1;r<=16;++r)read(r,0x40+r,fmt!=1&&r==16?Fdc::Deleted:0);
        // Check physical order on disk and after remount, not just cached data.
        if(fmt==0)CHECK(a.bytes[offset+2]==16 && a.bytes[offset+7]==0x10);
        if(fmt>=2)CHECK(a.bytes[offset+0x18+2]==16 && a.bytes[offset+0x18+5]==0x40);
        f.eject(3);mount(a);select();read(16,0x50,fmt!=1?Fdc::Deleted:0);
        const auto formatted=a.bytes;
        // Abort paths leave storage exactly unchanged.
        begin();for(unsigned i=0;i<400;++i)out(0xdb,good[i]);cmd(0xd0);CHECK(status()==0);
        begin();out(0xdb,0xf5);f.out(0xdd,0);CHECK(status()==Fdc::Rnf);f.out(0xdd,1);
        begin();out(0xdb,0xf5);f.reset();select();
        begin();out(0xdb,0xf5);f.out(0xdc,7);CHECK(status()==Fdc::Rnf);select();
        CHECK(a.bytes==formatted && a.writes==1);
        for(auto bad:{stream(false,true),stream(false,false,true),stream(false,false,false,true),stream(false,false,false,false,true),stream(false,false,false,false,false,true)}) {
            send(bad);CHECK(status()==Fdc::WriteFault && f.writable(3));
        }
        CHECK(a.bytes==formatted && a.writes==1 && f.writable(3));
        if(fmt==1){send(stream(true));CHECK(status()==Fdc::WriteFault && a.writes==1);}
        f.out(0xde,1);cmd(0xf0);CHECK(status()==Fdc::WriteFault);f.out(0xde,0);
        // No change to storage on RO or missing track; a storage error locks RW.
        mount(a,3,nullptr);select();cmd(0xf0);CHECK(status()==Fdc::Protect);
        mount(a);select();a.fail=true;send(stream());CHECK(status()==Fdc::WriteFault && !f.writable(3));
        CHECK(a.writes==2);cmd(0xf0);CHECK(status()==Fdc::Protect);
        f.eject(3);
    }
    Image sparse(D88::Format::D88);mount(sparse);select();out(0xdb,1);cmd(0x10);cmd(0xf0);CHECK(status()==Fdc::WriteFault && sparse.writes==0);
    std::puts("Write Track: D88 / RAW / Standard DSK / Extended DSK passed");
}
