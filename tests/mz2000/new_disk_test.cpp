// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/MzNewDisk.h"
#include "pico/MzTapeBrowser.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace mz2000;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
struct Image {
    std::vector<uint8_t> bytes;
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        const auto& b=static_cast<Image*>(ctx)->bytes;
        if(p>b.size()||n>b.size()-p) return false;
        std::memcpy(dst,b.data()+p,n);return true;
    }
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& b=static_cast<Image*>(ctx)->bytes;
        if(p>b.size()||n>b.size()-p) return false;
        std::memcpy(b.data()+p,src,n);return true;
    }
};
struct TestFile {
    OpenNewDisk opened=OpenNewDisk::Ok;
    bool syncOK=true,closeOK=true,removeOK=true;
    unsigned failWrite=UINT32_MAX,opens=0,writes=0,syncs=0,closes=0,removes=0;
    std::vector<uint8_t> bytes;
    bool live=false;
    OpenNewDisk openNew(const char*) { ++opens; live=opened==OpenNewDisk::Ok; return opened; }
    bool write(const uint8_t* p,unsigned n) {
        CHECK(live); if(writes++==failWrite) { bytes.insert(bytes.end(),p,p+n/2); return false; }
        bytes.insert(bytes.end(),p,p+n); return true;
    }
    bool sync() { CHECK(live); ++syncs; return syncOK; }
    bool close() { CHECK(live); ++closes; if(closeOK) live=false; return closeOK; }
    bool remove(const char*) { CHECK(!live); ++removes; if(removeOK) bytes.clear(); return removeOK; }
};
static void testCreate() {
    const auto create=[](TestFile& file){return BlankD88::create(file,"0:/mz/work.d88","work.d88");};
    TestFile ok; CHECK(create(ok)==CreateDisk::Ok);
    CHECK(ok.opens==1&&ok.writes==1281&&ok.syncs==1&&ok.closes==1&&!ok.removes&&!ok.live);
    CHECK(ok.bytes.size()==BlankD88::Size);
    TestFile exists; exists.opened=OpenNewDisk::Exists; exists.bytes={1,2,3};
    CHECK(create(exists)==CreateDisk::Exists&&exists.bytes.size()==3);
    CHECK(exists.opens==1&&!exists.writes&&!exists.syncs&&!exists.closes&&!exists.removes);
    TestFile openFailure; openFailure.opened=OpenNewDisk::IoError;
    CHECK(create(openFailure)==CreateDisk::IoError&&!openFailure.writes&&!openFailure.closes&&!openFailure.removes);
    TestFile writeFailure; writeFailure.failWrite=200;
    CHECK(create(writeFailure)==CreateDisk::IoError&&writeFailure.bytes.empty());
    CHECK(writeFailure.writes==201&&!writeFailure.syncs&&writeFailure.closes==1&&writeFailure.removes==1);
    TestFile syncFailure; syncFailure.syncOK=false;
    CHECK(create(syncFailure)==CreateDisk::IoError&&syncFailure.bytes.empty());
    CHECK(syncFailure.syncs==1&&syncFailure.closes==1&&syncFailure.removes==1);
    TestFile closeFailure; closeFailure.closeOK=false;
    CHECK(create(closeFailure)==CreateDisk::Partial&&closeFailure.closes==1&&!closeFailure.removes);
    // RAM cassette export uses the same exclusive create/cleanup transaction.
    uint8_t data[]={1,2,3,4};
    auto exportTape=[&](TestFile& f){return createMedia(f,"0:/mz/test.mzt",[&](TestFile& opened){return opened.write(data,sizeof data);});};
    TestFile tape; CHECK(exportTape(tape)==CreateDisk::Ok && tape.bytes==std::vector<uint8_t>({1,2,3,4}));
    TestFile tapeExists; tapeExists.opened=OpenNewDisk::Exists; tapeExists.bytes={42};
    CHECK(exportTape(tapeExists)==CreateDisk::Exists && tapeExists.bytes==std::vector<uint8_t>({42}));
    TestFile tapeShort; tapeShort.failWrite=0;
    CHECK(exportTape(tapeShort)==CreateDisk::IoError && tapeShort.bytes.empty() && tapeShort.removes==1);
    TestFile removeFailure; removeFailure.failWrite=1; removeFailure.removeOK=false;
    CHECK(create(removeFailure)==CreateDisk::Partial&&removeFailure.removes==1&&!removeFailure.bytes.empty());
}
// Read the formatted image using actual guest FDC ports. Verify every byte,
// including the reversed sides, allocation counters, all 64 entries and fill.
static void testDiskBasic() {
    TestFile file;
    CHECK(BlankD88::create(file,"0:/mz/basic.d88","basic.d88",NewDiskLayout::DiskBasic)==CreateDisk::Ok);
    CHECK(file.bytes.size()==348848 && file.writes==1281);
    Image disk{file.bytes};
    Fdc f;
    CHECK(f.mount(Image::read,&disk,disk.bytes.size(),3,D88::Format::D88,Image::write)==D88::Mount::Ok);
    CHECK(f.writable(3));
    f.out(0xdc,0x87);
    auto out=[&](unsigned port,uint8_t value){f.out(port,uint8_t(~value));};
    auto in=[&](unsigned port){return uint8_t(~f.in(port));};
    unsigned freeCount=0,usedCount=0,emptyEntries=0;
    for(unsigned c=0;c<40;++c) {
        out(0xdb,c);out(0xd8,0x10);
        for(unsigned h=0;h<2;++h) {
            f.out(0xdd,h);
            for(unsigned r=1;r<=16;++r) {
                out(0xda,r);out(0xd8,0x80);f.advance(Fdc::FirstDrqTicks);
                CHECK((in(0xd8)&3)==3);
                uint8_t sector[256];
                for(auto& v:sector) v=f.in(0xdb);
                CHECK(in(0xd8)==0);
                if(c==0&&h==1&&r==16) {
                    CHECK(sector[0]==1&&sector[1]==48);
                    CHECK(sector[2]==48&&sector[3]==0);
                    CHECK(sector[4]==0&&sector[5]==5&&sector[255]==0);
                    for(unsigned i=0;i<1992;++i) {
                        bool used=(sector[6+i/8]&(1u<<(i%8)))!=0;
                        CHECK(used==(i<48));
                        if(i<1280) { if(used) ++usedCount; else ++freeCount; }
                    }
                } else if(c==0&&h==0&&r<=8) {
                    for(unsigned i=0;i<8;++i) {
                        const auto* e=sector+32*i;
                        const bool volume=r==1&&i==0;
                        CHECK(e[0]==(volume?0x80:0));
                        CHECK(e[1]==(volume?1:0x0d));
                        for(unsigned j=2;j<18;++j) CHECK(e[j]==0x0d);
                        for(unsigned j=18;j<32;++j) CHECK(e[j]==0);
                        if(!volume) ++emptyEntries;
                    }
                } else {
                    for(auto v:sector) CHECK(v==0xbf);
                }
            }
        }
    }
    CHECK(freeCount==1232&&usedCount==48&&emptyEntries==63);
    // A short write in the bitmap still uses the existing cleanup path.
    TestFile fail; fail.failWrite=32;
    CHECK(BlankD88::create(fail,"0:/mz/basic.d88","basic.d88",NewDiskLayout::DiskBasic)==CreateDisk::IoError);
    CHECK(fail.bytes.empty()&&fail.removes==1&&!fail.live);
}
int main() {
    testCreate();
    testDiskBasic();
    NewDiskName name;
    char filename[NewDiskName::Capacity];
    CHECK(!name.filename(filename));
    CHECK(name.edit(0x1a,true)); // W
    CHECK(name.edit(0x12,false)); // o
    CHECK(name.edit(0x15,false)); // r
    CHECK(name.edit(0x0e,false)); // k
    CHECK(name.edit(0x2d,true));
    CHECK(name.edit(0x59,false)); // keypad 1
    CHECK(!name.edit(0x38,false)); // slash
    CHECK(!name.edit(0x31,false)); // backslash
    CHECK(!name.edit(0x33,true)); // colon
    CHECK(name.filename(filename)&&!std::strcmp(filename,"Work_1.d88"));
    CHECK(name.edit(0x37,false)); CHECK(!name.filename(filename));
    CHECK(name.edit(0x07,true)); CHECK(name.edit(0x25,false)); CHECK(name.edit(0x25,false));
    CHECK(name.filename(filename)&&!std::strcmp(filename,"Work_1.d88"));
    CHECK(name.edit(0x2a,false)); CHECK(!name.filename(filename));
    CHECK(name.edit(0x25,false)); CHECK(name.filename(filename));
    NewDiskName tapeName; CHECK(tapeName.edit(0x04,false));
    CHECK(tapeName.filename(filename,true)&&!std::strcmp(filename,"a.mzt"));
    CHECK(tapeName.edit(0x37,false)); CHECK(tapeName.edit(0x10,false)); CHECK(tapeName.edit(0x1d,false)); CHECK(tapeName.edit(0x17,false));
    CHECK(tapeName.filename(filename,true)&&!std::strcmp(filename,"a.mzt")); CHECK(!tapeName.filename(filename));
    CHECK(name.filename(filename));
    TapeBrowser browser; char path[TapeBrowser::PathCapacity];
    CHECK(browser.enter("games")); CHECK(browser.join(path,filename));
    CHECK(!std::strcmp(path,"0:/mz/games/Work_1.d88"));
    name.reset(); CHECK(name.edit(0x37,false)); CHECK(!name.filename(filename));
    name.reset(); for(unsigned i=0;i<48;++i) CHECK(name.edit(0x04,false));
    CHECK(name.filename(filename)&&std::strlen(filename)==52);
    CHECK(name.edit(0x04,false)); CHECK(!name.filename(filename));
    CHECK(name.edit(0x4c,false)); CHECK(name.filename(filename));
    CHECK(name.edit(0x37,false)); CHECK(name.edit(0x07,false));
    CHECK(name.edit(0x25,false)); CHECK(name.edit(0x25,false));
    CHECK(!name.edit(0x04,false)); CHECK(name.filename(filename));
    Image disk;
    CHECK(BlankD88::generate("Work_1.d88",[&](const uint8_t* p,unsigned n){
        disk.bytes.insert(disk.bytes.end(),p,p+n);return true;
    }));
    auto& b=disk.bytes;
    CHECK(b.size()==348848 && b.size()==BlankD88::Size);
    auto le16=[&](unsigned p){return unsigned(b[p])|(unsigned(b[p+1])<<8);};
    auto le32=[&](unsigned p){return uint32_t(le16(p))|(uint32_t(le16(p+2))<<16);};
    CHECK(!std::memcmp(b.data(),"Work_1",6)); CHECK(b[0x1a]==0 && b[0x1b]==0);
    CHECK(le32(0x1c)==b.size());
    for(unsigned t=0;t<164;++t) {
        unsigned p=le32(32+4*t);
        if(t>=80) { CHECK(!p); continue; }
        CHECK(p==688+t*4352);
        for(unsigned r=1;r<=16;++r,p+=272) {
            CHECK(b[p]==t/2 && b[p+1]==t%2 && b[p+2]==r && b[p+3]==1);
            CHECK(le16(p+4)==16 && le16(p+14)==256);
            for(unsigned j=6;j<14;++j) CHECK(!b[p+j]);
            for(unsigned j=16;j<272;++j) CHECK(b[p+j]==0x1a);
        }
    }
    // Test a short/failed write at the header, first sector and final sector.
    for(unsigned fail:{0u,1u,1280u}) {
        unsigned calls=0;
        CHECK(!BlankD88::generate("bad",[&](const uint8_t*,unsigned){return calls++!=fail;}));
        CHECK(calls==fail+1);
    }
    // The generated image is accepted by the real FDC reader and all sectors
    // yield E5 to the MZ guest; writes in drive 4 do not change drive 1.
    Fdc f; Image other=disk;
    CHECK(f.mount(Image::read,&other,other.bytes.size(),0,D88::Format::D88,Image::write)==D88::Mount::Ok);
    CHECK(f.mount(Image::read,&disk,disk.bytes.size(),3,D88::Format::D88,Image::write)==D88::Mount::Ok);
    CHECK(f.writable(0)&&f.writable(3));
    f.out(0xdc,0x87);
    auto out=[&](unsigned port,uint8_t value){f.out(port,uint8_t(~value));};
    auto in=[&](unsigned port){return uint8_t(~f.in(port));};
    for(unsigned c=0;c<40;++c) {
        out(0xdb,c);out(0xd8,0x10);
        for(unsigned h=0;h<2;++h) {
            f.out(0xdd,h);
            for(unsigned r=1;r<=16;++r) {
                out(0xda,r);out(0xd8,0x80);f.advance(Fdc::FirstDrqTicks);
                CHECK((in(0xd8)&3)==3);
                for(unsigned i=0;i<256;++i) CHECK(f.in(0xdb)==0xe5);
                CHECK(in(0xd8)==0);
            }
        }
    }
    out(0xda,16);out(0xd8,0xa0);f.advance(Fdc::FirstDrqTicks);
    CHECK((in(0xd8)&3)==3);
    for(unsigned i=0;i<256;++i) f.out(0xdb,uint8_t(i));
    CHECK(in(0xd8)==0);
    for(unsigned i=0;i<disk.bytes.size();++i) {
        unsigned pos=disk.bytes.size()-256;
        CHECK(disk.bytes[i]==(i<pos?other.bytes[i]:uint8_t(~(i-pos))));
    }
    std::puts("MZ new disk filename, geometry, failure and FDC tests passed");
}
