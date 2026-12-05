// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstdio>
#include <cstdlib>
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static uint8_t font[2048], scalar[640];
alignas(4) static uint8_t packed[320];
static uint32_t rng = 0x12345678u;
static uint8_t randomByte() {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return uint8_t(rng);
}
static void compare(unsigned y, Machine::Monitor monitor) {
    m.renderLine(y, scalar, monitor);
    m.renderPackedLine(y, packed, monitor);
    for (unsigned x = 0; x < 320; ++x)
        CHECK(packed[x] == (scalar[2*x] | (scalar[2*x+1] << 4)));
}
static void dirty(unsigned start, unsigned end) {
    for (unsigned slot = 0; slot < 2; ++slot) {
        for (unsigned y = 0; y < 200; ++y)
            CHECK(m.takeVideoDirty(y, slot) == (y >= start && y < end));
        for (unsigned y = 0; y < 200; ++y) CHECK(!m.takeVideoDirty(y, slot));
    }
}
int main() {
    for (auto& b : font) b = randomByte();
    m.setRoms(nullptr, font); m.powerOn(); dirty(0, 200);
    m.out(0xe8, 0x80); m.out(0xf7, 1);
    m.write(0xc000 + 80*32 + 7, 0x55); dirty(32, 33);
    m.write(0xc000 + 80*32 + 7, 0x55); dirty(0, 0);
    m.write(0xffff, 1); dirty(0, 0);
    m.out(0xe8, 0xc0);
    m.write(0xd800 + 40*3 + 2, 1); dirty(24, 32);
    m.out(0xe8, 0xe0); dirty(0, 200);
    m.write(0xd000 + 80*8 + 1, 2); dirty(64, 72);
    m.out(0xe8, 0xe1); dirty(0, 0);
    m.out(0xf4, 3); dirty(0, 200);
    m.out(0xf4, 0x83); dirty(0, 0);
    m.out(0xe2, 4); dirty(0, 0);
    m.out(0xe2, 5); dirty(0, 200);
    m.out(0xe0, 0xef); dirty(0, 200);
    m.out(0xe8, 0x80);
    for (unsigned p=1; p<=3; ++p) {
        m.out(0xf7, p);
        for (unsigned i=0; i<16000; ++i) m.write(0xc000+i, randomByte());
    }
    m.out(0xe8, 0xe0);
    for (unsigned i=0; i<2048; ++i) m.write(0xd000+i, randomByte());
    for (unsigned mode=0; mode<2; ++mode) {
        m.out(0xe8, mode ? 0xe0 : 0xc0);
        for (unsigned f6=0; f6<16; ++f6) {
            m.out(0xf6, f6);
            for (unsigned f5=0; f5<16; ++f5) {
                m.out(0xf5, f5); m.out(0xf4, randomByte());
                for (unsigned reverse=0; reverse<2; ++reverse) {
                    m.out(0xe0, reverse ? 0xef : 0xff);
                    for (unsigned gate=0; gate<2; ++gate) {
                        m.out(0xe2, gate);
                        for (unsigned y=0; y<200; y+=7) {
                            compare(y, Machine::Monitor::Colour);
                            compare(y, Machine::Monitor::Green);
                        }
                    }
                }
            }
        }
    }
    compare(200, Machine::Monitor::Colour);
    compare(200, Machine::Monitor::Green);
    m.setRoms(nullptr, nullptr); dirty(0, 200);
    m.out(0xe0, 0xff); m.out(0xe2, 0); compare(0, Machine::Monitor::Colour);
    std::puts("packed renderer matches scalar; two-slot dirty tracking passed");
}
