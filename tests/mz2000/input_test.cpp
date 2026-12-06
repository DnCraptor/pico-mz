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
    // Backslash key (MZ-2000 ']'): USB 31h, PS/2 set 2 5Dh -> 32h.
    ps2 = {}; usb = {};
    ps2.keys[0] = 0x32;
    applyInput(m, ps2, usb);
    m.out(0xe8, 0x1a);
    if (m.in(0xea) != 0xfe) return 6;
    usb.keys[0] = 0x31;
    applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xfe) return 7;
    ps2 = {}; applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xfe) return 8;
    usb = {}; applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xff) return 9;
    // Some USB keyboards also report the non-US #/~ position as 32h.
    usb.keys[0] = 0x32;
    applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xfe) return 10;
    // The separate ISO key (64h) retains its original matrix position.
    usb = {}; ps2.keys[0] = 0x64;
    applyInput(m, ps2, usb);
    if (m.in(0xea) != 0xff) return 11;
    m.out(0xe8, 0x17);
    if (m.in(0xea) != 0xef) return 12;
    std::puts("MZ-2000 HID matrix test passed");
}
