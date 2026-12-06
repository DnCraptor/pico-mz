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
    std::vector<uint8_t> bytes = std::vector<uint8_t>(D88::HeaderSize);
    void put16(unsigned p,unsigned v) { bytes[p]=uint8_t(v); bytes[p+1]=uint8_t(v>>8); }
    void put32(unsigned p,unsigned v) { put16(p,v); put16(p+2,v>>16); }
    static uint8_t payload(unsigned record,unsigned i) { return uint8_t(record*17+i); }
    Image() {
        for (unsigned t=0;t<6;++t) {
            put32(0x20+4*t,bytes.size());
            for (unsigned r=1;r<=16;++r) {
                const unsigned p=bytes.size(); bytes.resize(p+16+256);
                bytes[p]=t/2; bytes[p+1]=t&1; bytes[p+2]=r; bytes[p+3]=1;
                put16(p+4,16); put16(p+14,256);
                // IPL logical records use side 1 first; D88 has physical sides.
                const unsigned record=(t^1)*16+r-1;
                for(unsigned i=0;i<256;++i) bytes[p+16+i]=uint8_t(~payload(record,i));
            }
        }
        put32(0x1c,bytes.size());
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        const auto& b=static_cast<Image*>(ctx)->bytes;
        if (p>b.size() || n>b.size()-p) return false;
        std::memcpy(dst,b.data()+p,n); return true;
    }
};
int main() {
    Image image; Fdc f;
    CHECK(f.mount(Image::read,&image,image.bytes.size())==D88::Mount::Ok);
    // I/O sequence of MZ-2000 IPL (ROM CRC D7CCF37F, 04a2..0540).
    // This is a protocol regression test, not execution of the ROM itself.
    f.out(0xdc,0x84); f.out(0xd8,0xf4); // Restore 0Bh
    unsigned record=0;
    auto readRecords=[&](unsigned count) {
        while(count) {
            const unsigned logicalTrack=record/16;
            const unsigned cylinder=logicalTrack/2;
            f.out(0xdb,uint8_t(~cylinder));
            f.out(0xdd,uint8_t(~(logicalTrack&1)));
            f.out(0xd8,0xe4); // Seek 1Bh
            CHECK((uint8_t(~f.in(0xd8))&0x99)==0);
            f.out(0xd9,uint8_t(~cylinder));
            f.out(0xda,uint8_t(~(record%16+1)));
            f.out(0xd8,0x6b); // Multiple Read 94h
            do {
                f.advance(Fdc::FirstDrqTicks);
                for(unsigned i=0;i<256;++i) {
                    CHECK((f.in(0xd8)&3)==0); // inverted BUSY and DRQ both active
                    CHECK(f.in(0xdb)==Image::payload(record,i));
                }
                ++record; --count;
            } while(count && record%16);
            f.out(0xd8,0x27); // Force Interrupt D8h
            CHECK(f.in(0xd8)==0xff); // IPL requires zero non-inverted status
        }
    };
    readRecords(1); // boot header
    readRecords(70); // ceil(17821/256), WIREGATE-sized payload
    CHECK(record==71);
    // Explicitly exercise natural timeout on a missing next sector as well.
    f.out(0xda,0xef); f.out(0xd8,0x6b); // sector 16
    f.advance(Fdc::FirstDrqTicks);
    for(unsigned i=0;i<256;++i) (void)f.in(0xdb);
    CHECK(uint8_t(~f.in(0xd8))==Fdc::Busy);
    f.advance(5*Fdc::Revolution-1);
    CHECK(uint8_t(~f.in(0xd8))==Fdc::Busy);
    f.advance(1);
    CHECK(uint8_t(~f.in(0xd8))==Fdc::Rnf);
    std::puts("IPL multiple-read protocol passed");
}
