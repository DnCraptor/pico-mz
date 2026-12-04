#include "Machine.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::Machine;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m;
static void ticks(unsigned n) { while (n--) m.tick(); }
static void button(uint8_t bit) { m.out(0xe0, uint8_t(0xff & ~bit)); m.out(0xe0, 0xff); }
static bool level() { return (m.in(0xe1) & 0x40) != 0; }
static void pulse(bool bit) {
    const unsigned high = bit ? 1332 : 667, low = bit ? 1330 : 660;
    CHECK(level()); ticks(high - 1); CHECK(level()); ticks(1); CHECK(!level());
    ticks(low - 1); CHECK(!level()); ticks(1);
}
static void repeat(bool b, unsigned n) { while (n--) pulse(b); }
static void byte(uint8_t b) { pulse(true); for (int i=7; i>=0; --i) pulse((b >> i) & 1); }
static void block(const uint8_t* data, unsigned n) {
    unsigned sum = 0;
    for (unsigned i=0; i<n; ++i) {
        byte(data[i]);
        for (unsigned bit=0; bit<8; ++bit) sum += (data[i] >> bit) & 1;
    }
    byte(uint8_t(sum >> 8)); byte(uint8_t(sum)); pulse(true);
}
static void fileBlock(const uint8_t* p, unsigned n, unsigned leader, unsigned mark) {
    repeat(false, leader); repeat(true, mark); repeat(false, mark); pulse(true);
    block(p,n); repeat(false,256); block(p,n);
}
int main() {
    std::vector<uint8_t> d(128+4);
    d[0]=1; d[1]='T'; d[2]=13; d[0x12]=4;
    d[128]=0; d[129]=0x55; d[130]=0xaa; d[131]=0xff;
    m.powerOn(); CHECK((m.in(0xe1)&0x78)==0x38);
    CHECK(!m.tape().insert(d.data(), d.size()-1));
    CHECK(!m.tape().insert(d.data(), d.size()+1));
    CHECK(m.tape().insert(d.data(), d.size()));
    CHECK((m.in(0xe1)&0x78)==0x18);
    // Mode word and simultaneous rising edges cannot accidentally start playback.
    m.out(0xe3,0x82); m.out(0xe0,0xff); CHECK(!level());
    button(4); CHECK(level()); ticks(100); button(8); CHECK(!level());
    ticks(5000); button(4); CHECK(level()); ticks(566); CHECK(level()); ticks(1); CHECK(!level());
    button(1); ticks(1000); CHECK(!level()); button(4);
    fileBlock(d.data(),128,10000,40);
    fileBlock(d.data()+128,4,11000,20);
    CHECK(m.tape().atEnd() && !m.tape().playing());
    CHECK((m.in(0xe1)&0x78)==0x10);
    // Rewind the entire tape at 8x, then restart at first pulse.
    button(1); ticks(10000000); CHECK(!m.tape().atEnd());
    button(4); pulse(false); m.powerOn(); CHECK(m.tape().inserted() && !level());
    button(4); pulse(false);
    // Auto-play after rewind (PA6 active low).
    m.out(0xe0,0xbe); m.out(0xe0,0xbf); ticks(167); CHECK(m.tape().playing());
    CHECK(level());
    // Fast forward and stop at end without auto-rewind.
    button(2); ticks(10000000); CHECK(m.tape().atEnd());
    // From the end, rewind and play again; test auto-rewind at end.
    button(1); ticks(10000000);
    m.out(0xe0,0xdb); m.out(0xe0,0xdf); // PLAY; PA5 low, PA6 high
    ticks(50000000); CHECK(!m.tape().atEnd() && !m.tape().playing());
    button(4); pulse(false);
    m.tape().eject(); CHECK((m.in(0xe1)&0x78)==0x38);
    std::puts("MZ-2000 tape tests passed");
}
