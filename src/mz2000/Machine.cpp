// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstring>

namespace mz2000 {
void Machine::setRoms(const uint8_t* ipl, const uint8_t* font) {
    ipl_ = ipl;
    font_ = font;
}
void Machine::powerOn() {
    std::memset(ram_, 0, sizeof ram_);
    std::memset(gram_, 0, sizeof gram_);
    std::memset(text_, 0, sizeof text_);
    releaseKeys();
    tape_.rewind();
    pit_.reset();
    beeper_.reset();
    pa_ = 0xff; pc_ = e8_ = f4_ = f6_ = f7_ = 0; f5_ = 7;
    phase_ = bstTicks_ = 0;
    iplMode_ = true;
    reset_ = Reset::None;
}
Machine::Window Machine::window(uint16_t a) const {
    if (!(e8_ & 0x80) || a < 0xc000) return Window::Ram;
    if (!(e8_ & 0x40)) return Window::Graphics;
    return a >= 0xd000 && a < 0xe000 ? Window::Text : Window::Ram;
}
uint8_t Machine::read(uint16_t a) const {
    switch (window(a)) {
    case Window::Text: return text_[a & 0x7ff];
    case Window::Graphics: {
        const unsigned p = f7_ & 3;
        return p ? gram_[p-1][a & 0x3fff] : 0xff;
    }
    case Window::Ram: break;
    }
    if (!iplMode_) return ram_[a];
    if (a >= 0x8000) return ram_[a - 0x8000];
    return a < RomSize && ipl_ ? ipl_[a] : 0xff;
}
void Machine::write(uint16_t a, uint8_t v) {
    switch (window(a)) {
    case Window::Text: text_[a & 0x7ff] = v; return;
    case Window::Graphics: {
        const unsigned p = f7_ & 3;
        if (p) gram_[p-1][a & 0x3fff] = v;
        return;
    }
    case Window::Ram: break;
    }
    if (!iplMode_) ram_[a] = v;
    else if (a >= 0x8000) ram_[a - 0x8000] = v;
}
void Machine::key(unsigned row, unsigned bit, bool pressed) {
    if (row >= 12 || bit >= 8) return;
    const uint8_t mask = uint8_t(1u << bit);
    if (pressed) keys_[row] |= mask;
    else keys_[row] &= uint8_t(~mask);
}
void Machine::releaseKeys() { std::memset(keys_, 0, sizeof keys_); }
uint8_t Machine::keyboard() const {
    const unsigned row = e8_ & 15;
    if (!(e8_ & 0x10) || row == 15) {
        uint8_t bits = 0;
        for (auto v : keys_) bits |= v;
        return uint8_t(~bits);
    }
    return row < 12 ? uint8_t(~keys_[row]) : 0xff;
}
uint8_t Machine::in(uint16_t port) {
    switch (port & 0xff) {
    case 0xe0: return pa_;
    case 0xe1: return uint8_t(tape_.portB() | ((keys_[3] & 0x80) ? 0 : 0x80) | (blanking() ? 1 : 0));
    case 0xe2: return pc_;
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: return pit_.read(port & 3);
    case 0xe8: return e8_;
    case 0xea: return keyboard();
    default: return 0xff;
    }
}
void Machine::setPC(uint8_t v) {
    const uint8_t changed = pc_ ^ v;
    pc_ = v;
    if (changed & 8) bstTicks_ = (v & 8) ? 0 : CpuHz / 100;
    if ((changed & v & 2) != 0) {
        iplMode_ = false;
        reset_ = Reset::Normal;
    }
}
void Machine::out(uint16_t port, uint8_t v) {
    switch (port & 0xff) {
    case 0xe0: tape_.controls(pa_, v); pa_ = v; break;
    case 0xe2: setPC(v); break;
    case 0xe3:
        if (v & 0x80) { pa_ = 0; setPC(0); }
        else {
            const uint8_t mask = uint8_t(1u << ((v >> 1) & 7));
            setPC(v & 1 ? uint8_t(pc_ | mask) : uint8_t(pc_ & ~mask));
        }
        break;
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: pit_.write(port & 3, v); break;
    case 0xe8: e8_ = v; break;
    case 0xf0: case 0xf1: case 0xf2: case 0xf3: pit_.pulseGates(); break;
    case 0xf4: f4_ = v; break;
    case 0xf5: f5_ = v; break;
    case 0xf6: f6_ = v; break;
    case 0xf7: f7_ = v; break;
    default: break;
    }
}
void Machine::tick() {
    tape_.tick();
    pit_.tick();
    if (audioSink_) {
        int16_t sample;
        if (beeper_.tick(speaker(), sample)) audioSink_(sample);
    }
    if (++phase_ == FrameTicks) phase_ = 0;
    if (bstTicks_ && --bstTicks_ == 0) {
        iplMode_ = true;
        reset_ = Reset::Ipl;
    }
}
bool Machine::blanking() const {
    return phase_ >= Height * LineTicks || phase_ % LineTicks >= 165;
}
bool Machine::videoWait(uint16_t a) const {
    // MZ-2K Player's measured free window, including 18 non-visible lines.
    // At this layer the caller chooses the bus sampling phase.
    if (window(a) == Window::Ram || phase_ >= 218 * LineTicks) return false;
    const unsigned h = phase_ % LineTicks;
    return (h + LineTicks - 165) % LineTicks >= 90;
}
Machine::Reset Machine::takeReset() {
    const auto r = reset_;
    reset_ = Reset::None;
    return r;
}
void Machine::renderLine(unsigned y, uint8_t* dst, Monitor monitor) const {
    if (!dst) return;
    if (y >= Height) { std::memset(dst, 0, Width); return; }
    const bool wide = (e8_ & 0x20) != 0;
    const bool reverse = !(pa_ & 0x10);
    const bool gate = (pc_ & 1) != 0;
    const bool green = monitor == Monitor::Green;
    const unsigned cols = wide ? 80 : 40;
    const unsigned to = (y >> 3) * cols;
    const unsigned go = y * 80;
    const unsigned mask = f6_ & 7;
    const uint8_t bg = f4_ & 7, fg = f5_ & 7;
    // Colour monitor in reverse mode is blank according to MZ-2K Player's
    // hardware notes (its optional colour-invert UI is not emulated here).
    if (!green && reverse) { std::memset(dst, 0, Width); return; }
    if (gate) { std::memset(dst, green ? (reverse ? 4 : 0) : bg, Width); return; }
    uint8_t glyph = 0;
    for (unsigned i = 0; i < 80; ++i) {
        if (wide || !(i & 1)) {
            glyph = font_ ? font_[unsigned(text_[to + (wide ? i : i >> 1)]) * 8 + (y & 7)] : 0;
        }
        const unsigned b = mask & 1 ? gram_[0][go+i] : 0;
        const unsigned r = mask & 2 ? gram_[1][go+i] : 0;
        const unsigned g = mask & 4 ? gram_[2][go+i] : 0;
        for (unsigned k = 0; k < 8; ++k) {
            const uint8_t c = uint8_t(((b >> k) & 1) | (((r >> k) & 1) << 1) | (((g >> k) & 1) << 2));
            const unsigned tb = wide ? k : ((i & 1) * 8 + k) >> 1;
            const bool t = (glyph & (0x80 >> tb)) != 0;
            if (green) {
                const bool on = t || (!(f6_ & 8) && c != 0);
                *dst++ = (on != reverse) ? 4 : 0;
            } else if (f5_ & 8) *dst++ = c ? c : t ? fg : bg;
            else *dst++ = t ? fg : c ? c : bg;
        }
    }
}
}
