// SPDX-License-Identifier: GPL-3.0-or-later
#include "FdcState.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::D88;
using mz2000::Fdc;
using mz2000::FdcState;
using Result=FdcState::Result;
using State=std::array<uint8_t,FdcState::Size>;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static void put32(uint8_t* p,uint32_t v) { for(unsigned i=0;i<4;++i) p[i]=uint8_t(v>>(8*i)); }
static uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
}
// Independent bitwise CRC, not the codec implementation.
static uint32_t crc32(const uint8_t* p,size_t n) {
    uint32_t c=~uint32_t(0);
    while(n--) { c^=*p++; for(unsigned i=0;i<8;++i) c=(c>>1)^((c&1)?0xedb88320u:0); }
    return ~c;
}
struct Image {
    std::vector<uint8_t> bytes;
    unsigned reads=0,writes=0;
    bool failRead=false,failWrite=false;
    explicit Image(D88::Format format,unsigned seed=0,bool trailing=false) {
        if(format==D88::Format::Raw2D) {
            bytes.resize(D88::RawSize);
            for(unsigned i=0;i<bytes.size();++i) bytes[i]=uint8_t(seed+(i>>8)+i);
        } else if(format==D88::Format::D88) {
            bytes.resize(D88::HeaderSize+4*D88::StandardTrackBytes);
            put32(bytes.data()+28,bytes.size());
            for(unsigned t=0;t<4;++t) {
                unsigned p=D88::HeaderSize+t*D88::StandardTrackBytes;
                put32(bytes.data()+32+4*t,p);
                for(unsigned r=1;r<=16;++r,p+=272) {
                    auto* h=bytes.data()+p;
                    h[0]=t/2; h[1]=t&1; h[2]=r; h[3]=1; h[4]=16; h[15]=1;
                    for(unsigned j=0;j<256;++j) h[16+j]=uint8_t(seed+t*16+r+j);
                }
            }
            if(trailing) bytes.push_back(0x5a);
        } else {
            bytes.resize(256+2*D88::StandardTrackBytes);
            std::memcpy(bytes.data(),"EXTENDED CPC DSK File\r\nDisk-Info\r\n",34);
            bytes[0x30]=1; bytes[0x31]=2; bytes[0x34]=bytes[0x35]=17;
            for(unsigned t=0;t<2;++t) {
                auto* h=bytes.data()+256+t*D88::StandardTrackBytes;
                std::memcpy(h,"Track-Info\r\n",12);
                h[0x11]=t; h[0x13]=2; h[0x14]=1; h[0x15]=16;
                for(unsigned r=0;r<16;++r) {
                    auto* id=h+0x18+8*r;
                    id[1]=t; id[2]=r+1; id[3]=1; id[7]=1;
                    for(unsigned j=0;j<256;++j) h[256+r*256+j]=uint8_t(seed+t*16+r+j);
                }
            }
        }
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& d=*static_cast<Image*>(ctx); ++d.reads;
        if(d.failRead || p>d.bytes.size() || n>d.bytes.size()-p) return false;
        std::memcpy(dst,d.bytes.data()+p,n); return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& d=*static_cast<Image*>(ctx); ++d.writes;
        if(p>d.bytes.size() || n>d.bytes.size()-p) return false;
        std::memcpy(d.bytes.data()+p,src,n);
        // Mimic a failed flush after the underlying bytes have changed.
        return !d.failWrite;
    }
    void mount(Fdc& f,unsigned drive,D88::Format format,bool rw=true) {
        CHECK(f.mount(read,this,bytes.size(),drive,format,rw?write:nullptr)==D88::Mount::Ok);
        CHECK(f.imageSize(drive)==bytes.size());
    }
};
static void out(Fdc& f,unsigned p,uint8_t v) { f.out(p,uint8_t(~v)); }
static uint8_t in(Fdc& f,unsigned p) { return uint8_t(~f.in(p)); }
static void select(Fdc& f,unsigned drive,unsigned side=0) { f.out(0xdc,0x80|drive); f.out(0xdd,side); }
static void seek(Fdc& f,unsigned track) { out(f,0xdb,track); out(f,0xd8,0x10); }
static void command(Fdc& f,unsigned sector,uint8_t cmd) {
    out(f,0xda,sector); out(f,0xd8,cmd);
}
static void drq(Fdc& f) { f.advance(Fdc::FirstDrqTicks); CHECK((in(f,0xd8)&3)==3); }
static State save(Fdc& f) {
    State s{}; CHECK(FdcState::save(f,s.data(),s.size())==Result::Ok);
    CHECK(get32(s.data()+8)==crc32(s.data()+12,s.size()-12));
    return s;
}
static Result restore(Fdc& f,const State& s) { return FdcState::restore(f,s.data(),s.size()); }
static void busy(Fdc& f,const State& old) {
    State data; data.fill(0xa5); const auto before=data;
    CHECK(FdcState::ready(f)==Result::Busy);
    CHECK(FdcState::save(f,data.data(),data.size())==Result::Busy && data==before);
    CHECK(FdcState::validate(f,old.data(),old.size())==Result::Busy);
    CHECK(restore(f,old)==Result::Busy);
}
static uint8_t addressSector(Fdc& f) {
    out(f,0xd8,0xc0); drq(f);
    in(f,0xdb); in(f,0xdb); const auto r=in(f,0xdb);
    for(unsigned i=0;i<3;++i) in(f,0xdb);
    CHECK(!(in(f,0xd8)&Fdc::Busy)); return r;
}
int main() {
    static_assert(FdcState::Size==80);
    Fdc f;
    const auto empty=save(f); CHECK(restore(f,empty)==Result::Ok);
    Image a(D88::Format::D88,0x10),b(D88::Format::Dsk,0x20),
        c(D88::Format::Raw2D,0x30),d(D88::Format::D88,0x40,true);
    a.mount(f,0,D88::Format::D88); b.mount(f,1,D88::Format::Dsk,false);
    c.mount(f,2,D88::Format::Raw2D); d.mount(f,3,D88::Format::D88);
    CHECK(!f.writable(3)); // trailing container is read-only
    CHECK(restore(f,empty)==Result::WrongMedia);
    select(f,0); seek(f,1);
    select(f,2); out(f,0xd9,0); seek(f,7);
    select(f,1,1); out(f,0xd9,0); seek(f,0);
    CHECK(addressSector(f)==1);
    const auto address=save(f);
    CHECK(addressSector(f)==2); CHECK(addressSector(f)==3);
    f.reset(); CHECK(restore(f,address)==Result::Ok);
    CHECK(save(f)==address);
    const unsigned bReads=b.reads;
    CHECK(addressSector(f)==2 && b.reads>bReads); // cache was invalidated
    // Independent head positions, direction, rotation, motor and registers.
    select(f,2); out(f,0xd9,7); out(f,0xdb,6); out(f,0xd8,0x10);
    out(f,0xda,4); f.advance(Fdc::Revolution-10);
    const auto heads=save(f); const auto status=in(f,0xd8);
    f.reset(); CHECK(restore(f,heads)==Result::Ok && save(f)==heads);
    CHECK(in(f,0xd9)==6 && in(f,0xda)==4 && in(f,0xdb)==6 && in(f,0xd8)==status);
    out(f,0xd8,0x30); CHECK(in(f,0xd9)==5); // remembered step-out direction
    CHECK(restore(f,heads)==Result::Ok);
    select(f,0); out(f,0xd9,1); command(f,1,0x80); drq(f);
    CHECK(in(f,0xdb)==uint8_t(0x10+2*16+1));
    for(unsigned i=1;i<256;++i) in(f,0xdb);
    CHECK(restore(f,heads)==Result::Ok);
    // Fingerprints cover all drives, formats, modes and physical bytes.
    Image* images[]={&a,&b,&c,&d};
    for(unsigned i=0;i<4;++i) {
        const auto* m=heads.data()+12+i*12;
        CHECK(get32(m)==images[i]->bytes.size());
        CHECK(get32(m+4)==crc32(images[i]->bytes.data(),images[i]->bytes.size()));
    }
    d.bytes.back()^=1; CHECK(restore(f,heads)==Result::WrongMedia); d.bytes.back()^=1;
    b.failRead=true; CHECK(restore(f,heads)==Result::IoError);
    State unchanged; unchanged.fill(0xa5); const auto sentinel=unchanged;
    CHECK(FdcState::save(f,unchanged.data(),unchanged.size())==Result::IoError && unchanged==sentinel);
    b.failRead=false;
    CHECK(save(f)==heads); // rejected operations left controller unchanged
    b.mount(f,1,D88::Format::Dsk,true); CHECK(restore(f,heads)==Result::WrongMedia);
    b.mount(f,1,D88::Format::Dsk,false); CHECK(restore(f,heads)==Result::Ok);
    // Missing drives do not block restore; the remaining disks still match.
    f.eject(3); d.failRead=true;
    CHECK(FdcState::validate(f,heads.data(),heads.size())==Result::Ok);
    CHECK(restore(f,heads)==Result::Ok && !f.inserted(3));
    const auto missing3=save(f);
    CHECK(!missing3[12+3*12+9] && missing3[63]==0);
    CHECK(std::memcmp(missing3.data()+12,heads.data()+12,3*12)==0);
    // The selected drive is also allowed to be absent, without stale phase.
    f.eject(2); c.failRead=true;
    CHECK(restore(f,heads)==Result::Ok && !f.inserted(2));
    CHECK((in(f,0xd8)&Fdc::NotReady)!=0);
    const auto missingSelected=save(f);
    CHECK(missingSelected[62]==0 && !get32(missingSelected.data()+72) &&
          !get32(missingSelected.data()+76));
    b.bytes.back()^=1; CHECK(restore(f,heads)==Result::WrongMedia); b.bytes.back()^=1;
    b.failRead=true; CHECK(restore(f,heads)==Result::IoError); b.failRead=false;
    f.eject(0); f.eject(1); CHECK(restore(f,heads)==Result::Ok && !f.inserted());
    auto missingBad=heads; missingBad[64]=4;
    CHECK(restore(f,missingBad)==Result::Invalid);
    put32(missingBad.data()+8,crc32(missingBad.data()+12,missingBad.size()-12));
    CHECK(restore(f,missingBad)==Result::Invalid);
    c.failRead=d.failRead=false;
    a.mount(f,0,D88::Format::D88); b.mount(f,1,D88::Format::Dsk,false);
    c.mount(f,2,D88::Format::Raw2D); d.mount(f,3,D88::Format::D88);
    CHECK(restore(f,heads)==Result::Ok && save(f)==heads);
    auto bad=heads; bad[64]=4;
    CHECK(restore(f,bad)==Result::Invalid); // CRC mismatch
    put32(bad.data()+8,crc32(bad.data()+12,bad.size()-12));
    CHECK(restore(f,bad)==Result::Invalid); // invalid drive despite valid CRC
    CHECK(FdcState::validate(f,heads.data(),heads.size()-1)==Result::Invalid);
    CHECK(save(f)==heads);
    // Read and missing-ID search both finish naturally; never force an interrupt.
    select(f,2); out(f,0xd9,6); command(f,16,0x90);
    const unsigned readBefore=c.reads;
    busy(f,heads); CHECK(c.reads==readBefore);
    drq(f); in(f,0xdb); busy(f,heads);
    for(unsigned i=1;i<256;++i) in(f,0xdb);
    busy(f,heads); f.advance(Fdc::SectorSearchTicks-1); busy(f,heads);
    f.advance(1); CHECK(FdcState::ready(f)==Result::Ok && (in(f,0xd8)&Fdc::Rnf));
    // Partial write is not flushed by a snapshot request. A successful full
    // write commits once, and the next snapshot sees the committed media.
    select(f,2); out(f,0xd9,6); const auto old=save(f);
    const auto diskBefore=c.bytes;
    command(f,1,0xa0); drq(f);
    for(unsigned i=0;i<80;++i) out(f,0xdb,0x77);
    busy(f,old); CHECK(c.writes==0 && c.bytes==diskBefore);
    for(unsigned i=80;i<256;++i) out(f,0xdb,0x77);
    CHECK(c.writes==1 && FdcState::ready(f)==Result::Ok);
    const auto committed=save(f);
    CHECK(restore(f,old)==Result::WrongMedia && c.writes==1);
    CHECK(restore(f,committed)==Result::Ok && c.writes==1);
    command(f,1,0x80); drq(f);
    for(unsigned i=0;i<256;++i) CHECK(in(f,0xdb)==0x77);
    // Write Track token staging also cannot be snapshotted or flushed early.
    select(f,2); out(f,0xd9,6); const auto beforeFormat=save(f);
    std::vector<uint8_t> tokens;
    unsigned physical=0;
    auto token=[&](uint8_t v){tokens.push_back(v); physical+=v==0xf7?2:1;};
    for(unsigned r=1;r<=16;++r) {
        for(auto v:{0xf5,0xf5,0xf5,0xfe,6,0,int(r),1,0xf7,0xf5,0xf5,0xf5,0xfb}) token(uint8_t(v));
        for(unsigned j=0;j<256;++j) token(0x33);
        token(0xf7);
    }
    while(physical<D88::MfmTrackBytes) token(0x4e);
    out(f,0xd8,0xf0); drq(f);
    for(unsigned i=0;i<100;++i) out(f,0xdb,tokens[i]);
    busy(f,beforeFormat); CHECK(c.writes==1);
    for(unsigned i=100;i<tokens.size();++i) out(f,0xdb,tokens[i]);
    CHECK(c.writes==2 && in(f,0xd8)==0 && FdcState::ready(f)==Result::Ok);
    CHECK(restore(f,beforeFormat)==Result::WrongMedia);
    const auto formatted=save(f); CHECK(restore(f,formatted)==Result::Ok && c.writes==2);
    // Failed flush stays latched even after FDC reset. Remount is explicit.
    c.failWrite=true; command(f,1,0xa0); drq(f);
    for(unsigned i=0;i<256;++i) out(f,0xdb,0x44);
    CHECK(c.writes==3 && !f.writable(2));
    CHECK(FdcState::ready(f)==Result::IoError);
    f.reset(); CHECK(FdcState::ready(f)==Result::IoError);
    CHECK(FdcState::save(f,unchanged.data(),unchanged.size())==Result::IoError && unchanged==sentinel);
    CHECK(restore(f,formatted)==Result::IoError);
    c.failWrite=false; c.mount(f,2,D88::Format::Raw2D);
    CHECK(FdcState::ready(f)==Result::Ok);
    CHECK(restore(f,formatted)==Result::WrongMedia);
    save(f);
    std::puts("FDC command-boundary state / four media / write safety: PASS");
}
