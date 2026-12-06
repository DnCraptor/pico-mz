#include "Machine.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static uint8_t rom[2048], font[2048], pixels[640];
static void until(unsigned phase) { while (m.frameTick() != phase) m.tick(); }
int main() {
    rom[0] = 0x76; font[8] = 0x80;
    m.setRoms(rom, font); m.powerOn();
    CHECK(m.read(0) == 0x76 && m.read(0x800) == 0xff);
    m.write(0, 0x12); CHECK(m.read(0) == 0x76);
    m.write(0x8000, 0x5a); CHECK(m.read(0x8000) == 0x5a);
    m.out(0xe3, 3); CHECK(m.takeReset() == Machine::Reset::Normal);
    CHECK(!m.iplMode() && m.read(0) == 0x5a);
    m.write(0xc000, 0x99);
    m.out(0xe8, 0x80);
    CHECK(m.read(0xc000) == 0xff);
    m.write(0xc000, 0xaa);
    for (unsigned p=1; p<=3; ++p) {
        m.out(0xf7, p); CHECK(m.read(0xc000) == 0);
        m.write(0xc000, uint8_t(1u << (p-1)));
        m.write(0xffff, uint8_t(p+8));
    }
    for (unsigned p=1; p<=3; ++p) {
        m.out(0xf7, p); CHECK(m.read(0xc000) == (1u << (p-1)));
        CHECK(m.read(0xffff) == p+8);
    }
    m.out(0xe8, 0xe0); m.write(0xd000, 1);
    CHECK(m.read(0xd800) == 1 && m.read(0xc000) == 0x99);
    m.out(0xe0, 0xff); m.out(0xf4, 3); m.out(0xf5, 7); m.out(0xf6, 7);
    m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 7 && pixels[1] == 2 && pixels[2] == 4 && pixels[3] == 3);
    m.out(0xf5, 15); m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 1);
    m.out(0xe8, 0xc0); m.out(0xf5, 7); m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 7 && pixels[1] == 7 && pixels[2] == 4);
    m.out(0xf6, 0); m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 7 && pixels[1] == 7 && pixels[2] == 3);
    m.out(0xe2, 3); m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 3); m.out(0xe2, 2);
    m.out(0xe0, 0xef); m.renderLine(0, pixels, Machine::Monitor::Colour);
    CHECK(pixels[0] == 0 && pixels[639] == 0);
    m.renderLine(0, pixels, Machine::Monitor::Green);
    CHECK(pixels[0] == 0 && pixels[2] == 4);
    m.out(0xe0, 0xff); m.out(0xf6, 7);
    m.key(4, 3, true); m.key(3, 7, true); m.out(0xe8, 0x14);
    CHECK(m.in(0xea) == 0xf7 && !(m.in(0xe1) & 0x80));
    m.out(0xe8, 0x1f); CHECK(m.in(0xea) == 0x77);
    m.releaseKeys(); CHECK(m.in(0xea) == 0xff && (m.in(0xe1) & 0x80));
    m.out(0xe8, 0x80); until(2); CHECK(m.videoWait(0xc000) && !m.videoWait(0x8000));
    until(165); CHECK(m.blanking() && !m.videoWait(0xc000));
    until(200 * Machine::LineTicks + 2); CHECK(m.blanking() && m.videoWait(0xc000));
    until(218 * Machine::LineTicks); CHECK(!m.videoWait(0xc000));
    until(0); CHECK(!m.blanking());
    m.out(0xe2, 0x0a); m.out(0xe2, 0x02);
    for (unsigned i=0; i<39999; ++i) m.tick();
    CHECK(!m.iplMode()); m.tick(); CHECK(m.iplMode() && m.takeReset() == Machine::Reset::Ipl);
    // DAT boot is an explicit cold start in normal RAM, without synthetic
    // cassette data. Failed validation must not alter a running program.
    static uint8_t dat[Machine::MaxDatSize];
    for (unsigned i=0; i<sizeof dat; ++i) dat[i]=uint8_t(i*17+3);
    uint8_t tape[129]{}; tape[0x12]=1;
    CHECK(m.tape().insert(tape,sizeof tape));
    auto readDisk=[](void*,uint32_t,uint8_t* dst,unsigned n) { std::memset(dst,0,n); return true; };
    CHECK(m.fdc().mount(readDisk,nullptr,mz2000::D88::RawSize,0,mz2000::D88::Format::Raw2D)==mz2000::D88::Mount::Ok);
    CHECK(m.loadDat(dat,sizeof dat));
    CHECK(!m.iplMode() && m.takeReset()==Machine::Reset::None);
    CHECK(m.in(0xe0)==0xff && m.in(0xe2)==0x58 && m.in(0xe8)==0x13);
    CHECK(m.tape().inserted() && !m.tape().playing() && m.fdc().inserted(0));
    for (unsigned i=0;i<sizeof dat;++i) CHECK(m.read(uint16_t(i))==dat[i]);
    CHECK(m.read(0xffff)==0);
    m.write(0x8000,0x93); m.advance(177);
    CHECK(!m.loadDat(nullptr,1) && !m.loadDat(dat,0) && !m.loadDat(dat,sizeof dat+1));
    CHECK(m.read(0x8000)==0x93 && m.frameTick()==177 && !m.iplMode());
    // Inserting and ejecting a second disk does not change guest RAM, raster
    // phase, mapping or pending CPU reset; the first drive remains mounted.
    CHECK(m.fdc().mount(readDisk,nullptr,mz2000::D88::RawSize,3,mz2000::D88::Format::Raw2D)==mz2000::D88::Mount::Ok);
    m.fdc().eject(3);
    CHECK(m.fdc().inserted(0) && m.read(0x8000)==0x93 && m.frameTick()==177);
    CHECK(!m.iplMode() && m.takeReset()==Machine::Reset::None && m.tape().inserted());
    m.powerOn(); CHECK(m.iplMode() && m.read(0)==rom[0] && m.fdc().inserted(0));
    std::puts("MZ-2000 machine tests passed");
}
