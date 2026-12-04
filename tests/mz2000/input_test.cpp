#include "pico/MzInput.h"
#include <cstdio>
using namespace mz2000;
static Machine m;
int main() {
    m.powerOn();
    InputReport ps2{}, usb{};
    ps2.keys[0] = 0x06; // C, row 4 bit 3
    usb.keys[0] = 0x06; // same key from another keyboard
    usb.modifiers = 1u << 5; // right Shift
    applyInput(m, ps2, usb);
    m.out(0xe8, 0x14);
    if (m.in(0xea) != 0xf7) return 1;
    ps2 = {}; applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xf7) return 2;
    m.out(0xe8, 0x1b);
    if (m.in(0xea) != 0xfb) return 3;
    usb = {}; applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xff) return 4;
    ps2.keys[0] = 0x29; // Esc -> BREAK
    applyInput(m, ps2, usb);
    m.out(0xe8, 0x13);
    if (m.in(0xea) != 0x7f || (m.in(0xe1) & 0x80)) return 5;
    std::puts("MZ-2000 HID matrix test passed");
}
