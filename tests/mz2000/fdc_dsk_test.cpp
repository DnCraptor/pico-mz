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
    std::vector<uint8_t> bytes=std::vector<uint8_t>(256);
    bool extended;
    unsigned reads=0, failAt=0, writes=0, failWriteAt=0;
    uint32_t lastOffset=0;
    unsigned lastSize=0;
    Image(bool ext, unsigned cylinders, unsigned sides, unsigned span=0) : extended(ext) {
        const char* signature=ext?"EXTENDED CPC DSK File\r\nDisk-Info\r\n":"MV - CPCEMU Disk-File\r\nDisk-Info\r\n";
        std::memcpy(bytes.data(),signature,34);
        bytes[0x30]=cylinders; bytes[0x31]=sides;
        put16(0x32,span);
    }
    void put16(unsigned p,unsigned n) {bytes[p]=uint8_t(n); bytes[p+1]=uint8_t(n>>8);}
    static uint8_t value(unsigned t,unsigned r,unsigned i) {return uint8_t(19*t+11*r+i);}
    // Build a physical track with explicit data lengths and CHRN order.
    unsigned track(unsigned t, unsigned count=16, unsigned len=256, bool fm=false) {
        const unsigned p=bytes.size(), payload=count*len;
        const unsigned span=extended?((256+payload+255)&~255u):unsigned(bytes[0x32]|(bytes[0x33]<<8));
        CHECK(span>=256+payload && count<=29);
        bytes.resize(p+span);
        std::memcpy(bytes.data()+p,"Track-Info\r\n",12);
        bytes[p+0x10]=t/2; bytes[p+0x11]=t&1; bytes[p+0x13]=fm?1:2;
        bytes[p+0x14]=1; bytes[p+0x15]=count;
        if (extended) bytes[0x34+(t/2)*bytes[0x31]+(t&1)]=span/256;
        for(unsigned i=0;i<count;++i) {
            const unsigned h=p+0x18+i*8, r=i+1;
            bytes[h]=t/2; bytes[h+1]=t&1; bytes[h+2]=r; bytes[h+3]=1;
            if(extended) put16(h+6,len);
            for(unsigned j=0;j<len;++j) bytes[p+256+i*len+j]=value(t,r,j);
        }
        return p;
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& im=*static_cast<Image*>(ctx); ++im.reads;
        if (im.reads==im.failAt || p>im.bytes.size() || n>im.bytes.size()-p) return false;
        std::memcpy(dst,im.bytes.data()+p,n); return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& im=*static_cast<Image*>(ctx); ++im.writes;
        im.lastOffset=p; im.lastSize=n;
        if (p>im.bytes.size() || n>im.bytes.size()-p) return false;
        if (im.writes==im.failWriteAt) {
            std::memcpy(im.bytes.data()+p,src,n/2); return false;
        }
        std::memcpy(im.bytes.data()+p,src,n); return true;
    }
};
// Verify exact file bytes, not just cached readback. Repeated IDs, variable
// sizes, padding, sparse tracks, flag changes, remounts and failed commits.
static void writeTests(bool extended) {
    Fdc f;
    Image im(extended,2,2,1280);
    const unsigned t0=im.track(0,3,256);
    if (!extended) im.track(1,3,256);
    const unsigned t2=im.track(2,3,256);
    if (!extended) im.track(3,3,256);
    const unsigned id=t2+0x18+8;
    // Duplicate ID after the first matching sector, deliberately not sorted.
    im.bytes[t2+0x18+2]=7; im.bytes[id+2]=4; im.bytes[id+8+2]=4;
    // Preserve unrelated status flags and unused descriptor bytes.
    im.bytes[id+4]=0xa0; im.bytes[id+5]=0x60;
    if (!extended) { im.bytes[id+6]=0x34; im.bytes[id+7]=0x12; }
    // Short sector precedes the target; offsets must not assume fixed size.
    unsigned payload=t2+256+256, targetSize=256;
    if (extended) {
        im.bytes[t2+0x18+3]=0; im.put16(t2+0x18+6,128);
        im.bytes[id+3]=2; im.put16(id+6,512);
        im.bytes[id+8+3]=0; im.put16(id+8+6,128);
        payload=t2+256+128; targetSize=512;
    }
    // Keep trailing padding and the duplicate-ID payload as sentinels.
    im.bytes[t0+256]=0x5b;
    auto expected=im.bytes;
    auto mount=[&](D88::Writer w=Image::write){
        CHECK(f.mount(Image::read,&im,im.bytes.size(),0,D88::Format::Dsk,w)==D88::Mount::Ok);
        f.out(0xdc,0x84);f.out(0xdd,0);f.out(0xd8,0xff); // restore
        f.out(0xdb,0xfe); f.out(0xd8,0xef); // seek 1
    };
    auto out=[&](unsigned p,uint8_t v){f.out(p,uint8_t(~v));};
    auto in=[&](unsigned p){return uint8_t(~f.in(p));};
    auto start=[&](unsigned r,uint8_t cmd){out(0xda,r);out(0xd8,cmd);};
    auto wait=[&](){CHECK((in(0xd8)&3)==1);f.advance(400);CHECK((in(0xd8)&3)==3);};
    auto write=[&](unsigned n,uint8_t seed){for(unsigned i=0;i<n;++i)out(0xdb,uint8_t(seed+i));};
    auto read=[&](uint8_t seed,uint8_t status){start(4,0x80);wait();for(unsigned i=0;i<targetSize;++i)CHECK(in(0xdb)==uint8_t(seed+i));CHECK(in(0xd8)==status);};
    auto expectData=[&](uint8_t seed){for(unsigned i=0;i<targetSize;++i)expected[payload+i]=uint8_t(seed+i);};
    mount(); CHECK(f.writable(0));
    start(4,0xa0);wait();write(targetSize-1,0x41);CHECK(!im.writes && im.bytes==expected);
    out(0xd8,0xd0);CHECK(!im.writes && im.bytes==expected);
    start(4,0xa0);wait();write(targetSize,0x31);expectData(0x31);
    expected[id+4]=0x80;expected[id+5]=0;
    CHECK(in(0xd8)==0 && im.writes==2 && im.lastOffset==id+4 && im.lastSize==2 && im.bytes==expected);
    read(0x31,0);mount();read(0x31,0);
    // Set and remove the deleted mark. Multiple Write keeps BUSY on missing ID 5.
    start(4,0xb1);wait();write(targetSize,0x52);expectData(0x52);expected[id+5]=0x40;
    CHECK(in(0xd8)==Fdc::Busy && in(0xda)==5 && im.bytes==expected);
    out(0xd8,0xd8);CHECK(in(0xd8)==0);read(0x52,Fdc::Deleted);mount();read(0x52,Fdc::Deleted);
    start(4,0xa0);wait();write(targetSize,0x73);expectData(0x73);expected[id+5]=0;
    CHECK(in(0xd8)==0 && im.bytes==expected);
    // Ordinary write with unchanged flags needs only one write callback.
    const auto count=im.writes;
    start(4,0xa0);wait();write(targetSize,0x91);expectData(0x91);
    CHECK(in(0xd8)==0 && im.writes==count+1 && im.lastOffset==payload && im.lastSize==targetSize && im.bytes==expected);
    // RO, invalid ID, truncated physical length and missing marks stay intact.
    mount(nullptr);start(4,0xa0);CHECK(in(0xd8)==Fdc::Protect && im.bytes==expected);
    im.bytes[id+4]|=0x20;mount();start(4,0xa0);
    // The duplicate ID is a valid alternative, so explicitly disable it.
    out(0xd8,0xd0);im.bytes[id+8+2]=8;mount();start(4,0xa0);CHECK(in(0xd8)==(Fdc::Rnf|Fdc::Crc));
    im.bytes[id+4]=0x80;im.bytes[id+5]=1;mount();start(4,0xa0);CHECK(in(0xd8)==Fdc::Rnf);
    im.bytes[id+5]=0;im.bytes[id+3]=extended?1:2;mount();start(4,0xa0);CHECK(in(0xd8)==Fdc::Rnf);
    im.bytes=expected;
    // Partial failure on the data write. The cache must reload actual bytes.
    mount();im.failWriteAt=im.writes+1;start(4,0xa0);wait();write(targetSize,0xaa);
    CHECK(in(0xd8)==Fdc::WriteFault && !f.writable(0));
    start(4,0x80);wait();for(unsigned i=0;i<targetSize;++i)CHECK(in(0xdb)==im.bytes[payload+i]);
    // Failure updating the separate descriptor after committing payload.
    im.bytes=expected;mount();im.failWriteAt=im.writes+2;start(4,0xa1);wait();write(targetSize,0xbb);
    CHECK(in(0xd8)==Fdc::WriteFault && !f.writable(0));expectData(0xbb);
    CHECK(im.bytes==expected);read(0xbb,0);start(4,0xa0);CHECK(in(0xd8)==Fdc::Protect);
    im.failWriteAt=0;mount();CHECK(f.writable(0));start(4,0xa1);wait();write(targetSize,0xcc);
    expectData(0xcc);expected[id+5]=0x40;CHECK(in(0xd8)==0 && im.bytes==expected);mount();read(0xcc,Fdc::Deleted);
}
int main() {
    Fdc f;
    auto mount=[&](Image& im,unsigned d=0){return f.mount(Image::read,&im,im.bytes.size(),d,D88::Format::Dsk);};
    auto out=[&](unsigned p,uint8_t v){f.out(p,uint8_t(~v));};
    auto in=[&](unsigned p){return uint8_t(~f.in(p));};
    auto seek=[&](unsigned t){f.out(0xdd,t&1); out(0xdb,t/2); out(0xd8,0x10);};
    auto start=[&](unsigned r,uint8_t cmd=0x80){out(0xda,r);out(0xd8,cmd);};
    auto read=[&](unsigned t,unsigned r,unsigned len=256){
        CHECK((in(0xd8)&3)==Fdc::Busy); f.advance(400); CHECK((in(0xd8)&3)==3);
        for(unsigned i=0;i<len;++i) CHECK(in(0xdb)==Image::value(t,r,i));
    };
    Image standard(false,40,2,4352); // entire two-sided 2D, all tracks
    for(unsigned t=0;t<80;++t) standard.track(t);
    CHECK(mount(standard)==D88::Mount::Ok);
    CHECK(!f.writable(0)); CHECK(standard.reads==1);
    f.out(0xdc,0x84);
    for(unsigned t=0;t<80;++t) {
        seek(t);
        for(unsigned r=1;r<=16;++r) {start(r);read(t,r);CHECK(in(0xd8)==0);}
    }
    CHECK(standard.reads==161); // two reads per track, no per-sector I/O
    seek(1); start(15,0x94); read(1,15); read(1,16);
    CHECK(in(0xd8)==Fdc::Busy);out(0xd8,0xd8);CHECK(in(0xd8)==0);
    // Extended: sparse physical tracks, mixed lengths, deleted/CRC/missing IDs.
    Image ext(true,3,2); ext.track(1); const unsigned p=ext.track(3,5,128);ext.track(4,2,256,true);
    ext.bytes[p+0x18+8+5]=0x60; // deleted data + data CRC
    ext.bytes[p+0x18+16+4]=0x20; // bad ID CRC
    ext.bytes[p+0x18+24+4]=1; // missing ID
    ext.bytes[p+0x18+32+4]=1;ext.bytes[p+0x18+32+5]=1; // missing data
    for(unsigned i=0;i<5;++i) ext.bytes[p+0x18+8*i+3]=0;
    CHECK(mount(ext,1)==D88::Mount::Ok); f.out(0xdc,0x85);seek(0);start(1);CHECK(in(0xd8)==Fdc::Rnf);
    seek(1);start(16);read(1,16);CHECK(in(0xd8)==0);
    seek(3);start(1);read(3,1,128);CHECK(in(0xd8)==0);
    start(2);read(3,2,128);CHECK(in(0xd8)==(Fdc::Deleted|Fdc::Crc));
    start(3);CHECK(in(0xd8)==(Fdc::Rnf|Fdc::Crc));
    start(4);CHECK(in(0xd8)==Fdc::Rnf); start(5);CHECK(in(0xd8)==Fdc::Rnf);
    out(0xd8,0xc0);f.advance(400);CHECK(in(0xdb)==1);CHECK(in(0xdb)==1);CHECK(in(0xdb)==1);CHECK(in(0xdb)==0);(void)in(0xdb);(void)in(0xdb);CHECK(in(0xd8)==0);
    seek(4);start(1);CHECK(in(0xd8)==Fdc::Rnf);f.out(0xde,1);start(1);read(4,1);CHECK(in(0xd8)==0);
    f.out(0xde,0);f.out(0xdc,0x84);seek(0);start(1);read(0,1);CHECK(in(0xd8)==0);
    // Single-sided DSK maps cylinder 1 to physical track 2, not track 1.
    Image single(true,2,1); single.track(0,2);single.track(2,2);
    CHECK(mount(single,2)==D88::Mount::Ok);f.out(0xdc,0x86);seek(2);start(2);read(2,2);CHECK(in(0xd8)==0);
    f.out(0xdd,1);start(1);CHECK(in(0xd8)==Fdc::Rnf);
    // Mixed sizes, padding, zero-length sector. Backwards in-place expansion.
    Image mixed(true,1,2);const unsigned m=mixed.track(0,3,256);
    mixed.put16(m+0x18+6,128);mixed.bytes[m+0x18+3]=0;
    mixed.put16(m+0x20+6,512);mixed.bytes[m+0x20+3]=2;
    mixed.put16(m+0x28+6,0);
    for(unsigned i=0;i<128;++i)mixed.bytes[m+256+i]=Image::value(0,1,i);
    for(unsigned i=0;i<512;++i)mixed.bytes[m+384+i]=Image::value(0,2,i);
    CHECK(mount(mixed,3)==D88::Mount::Ok);f.out(0xdc,0x87);seek(0);start(1);read(0,1,128);CHECK(in(0xd8)==0);
    start(2);read(0,2,512);CHECK(in(0xd8)==0);start(3);CHECK(in(0xd8)==Fdc::Rnf);
    out(0xd8,0xa0);CHECK(in(0xd8)==Fdc::Protect);
    // Malformed disk header, size table, and track header; failed payload read.
    Image bad=ext;bad.bytes[0]=0;CHECK(mount(bad,3)==D88::Mount::Invalid);
    bad=ext;bad.bytes[0x31]=3;CHECK(mount(bad,3)==D88::Mount::Invalid);
    bad=ext;bad.bytes.pop_back();CHECK(mount(bad,3)==D88::Mount::Invalid);
    bad=ext;bad.bytes[0x34+1]=255;CHECK(mount(bad,3)==D88::Mount::Invalid);
    auto badTrack=[&](Image& im){CHECK(mount(im,3)==D88::Mount::Ok);f.out(0xdc,0x87);seek(1);start(1);CHECK(in(0xd8)==Fdc::Rnf);};
    bad=ext;bad.bytes[256]=0;badTrack(bad);
    bad=ext;bad.bytes[256+0x15]=30;badTrack(bad);
    bad=ext;bad.put16(256+0x18+6,65535);badTrack(bad);
    bad=ext;bad.put16(256+0x18+6,512);badTrack(bad); // weak/multiple copies
    bad=ext;bad.failAt=bad.reads+3;badTrack(bad); // payload read fails, no stale cache hit
    start(1);read(1,1);CHECK(in(0xd8)==0);
    Image big(true,1,1);const unsigned bp=big.track(0,29,256);
    big.bytes[bp+0x15]=29; // fits 7888 bytes, test near cache boundary
    CHECK(mount(big,3)==D88::Mount::Ok);seek(0);start(29);read(0,29);CHECK(in(0xd8)==0);
    Image oversized(true,1,1);const unsigned op=oversized.track(0,17,512);
    for(unsigned i=0;i<17;++i)oversized.bytes[op+0x18+i*8+3]=2;
    CHECK(mount(oversized,3)==D88::Mount::Ok);seek(0);start(1);CHECK(in(0xd8)==Fdc::Rnf);
    writeTests(false); writeTests(true);
    std::printf("DSK/EDSK full-track and FDC tests passed; Fdc=%zu bytes\n",sizeof(Fdc));
}
