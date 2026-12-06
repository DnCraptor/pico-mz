// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include <cstring>
#include "HotCode.h"

namespace mz2000 {
void Machine::setRoms(const uint8_t* ipl, const uint8_t* font) {
    ipl_ = ipl;
    font_ = font;
    invalidateVideo();
}
void Machine::powerOn() {
    std::memset(ram_, 0, sizeof ram_);
    std::memset(gram_, 0, sizeof gram_);
    std::memset(text_, 0, sizeof text_);
    releaseKeys();
    invalidateVideo();
    tape_.rewind();
    fdc_.reset();
    pit_.reset();
    beeper_.reset();
    pa_ = 0xff; pc_ = e8_ = f4_ = f6_ = f7_ = 0; f5_ = 7;
    phase_ = bstTicks_ = 0;
    iplMode_ = true;
    reset_ = Reset::None;
}
bool Machine::loadDat(const uint8_t* data, size_t size) {
    if (!data || !size || size > MaxDatSize) return false;
    // Caller supplies separate, fully read storage. Leave mounted media
    // connected; reset peripherals just as for a deliberate cold boot.
    powerOn();
    std::memcpy(ram_, data, size);
    directBootDefaults();
    return true;
}
bool Machine::bootTape(uint16_t& entry, uint16_t& stack) {
    const uint8_t* header = tape_.firstHeader();
    Tape::Program program{};
    if (!Tape::directProgram(header, program)) return false;
    powerOn(); // mounted disks and tape survive; RAM and peripherals reset
    // The real IPL leaves the cassette header at CF00h in IPL mapping
    // (4F00h in Normal). For boot-at-zero binaries preserve this handoff;
    // copy the body last so a large binary always wins on overlap.
    if (program.load == 0 && program.entry == 0)
        std::memcpy(ram_ + 0x4f00, header, Tape::HeaderSize);
    if (!tape_.readFirstBody(ram_ + program.load,program.size)) { powerOn(); return false; }
    directBootDefaults();
    tape_.consumeFirstRecord();
    entry = program.entry;
    // High-loaded programs get a stack below their body; low boot images
    // use the reset stack. Software may still set its own SP.
    stack = program.load >= 0x2000 ? program.load : 0xffff;
    return true;
}
void Machine::directBootDefaults() {
    // IPL handoff defaults for MZ-2000 (MZ-2K Player, mz.js runFile).
    // PC3/BST high, normal display, keyboard scan enabled, RAM visible.
    pc_ = 0x58;
    e8_ = 0x13;
    iplMode_ = false;
}
Machine::Window MZ_HOT(window) Machine::window(uint16_t a) const {
    if (!(e8_ & 0x80) || a < 0xc000) return Window::Ram;
    if (!(e8_ & 0x40)) return Window::Graphics;
    return a >= 0xd000 && a < 0xe000 ? Window::Text : Window::Ram;
}
Machine::MemoryPage MZ_HOT(memory_page) Machine::memoryPage(unsigned page) {
    if (page >= 32) return {nullptr, nullptr, false};
    const unsigned a = page << 11;
    switch (window(uint16_t(a))) {
    case Window::Text: return {text_, nullptr, true};
    case Window::Graphics: {
        const unsigned p = f7_ & 3;
        return {p ? gram_[p-1] + (a & 0x3fff) : nullptr, nullptr, true};
    }
    case Window::Ram: break;
    }
    if (!iplMode_ || a >= 0x8000) {
        uint8_t* p = ram_ + (iplMode_ ? a - 0x8000 : a);
        return {p, p, false};
    }
    return {a == 0 ? ipl_ : nullptr, nullptr, false};
}
uint8_t MZ_HOT(read) Machine::read(uint16_t a) const {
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
void MZ_HOT(write) Machine::write(uint16_t a, uint8_t v) {
    switch (window(a)) {
    case Window::Text: {
        const unsigned i = a & 0x7ff;
        if (text_[i] != v) {
            text_[i] = v;
            const unsigned y = (i / ((e8_ & 0x20) ? 80u : 40u)) * 8;
            if (y < Height)
                for (unsigned j = 0; j < 8; ++j) videoDirty_[y+j] = 3;
        }
        return;
    }
    case Window::Graphics: {
        const unsigned p = f7_ & 3;
        const unsigned i = a & 0x3fff;
        if (p && gram_[p-1][i] != v) {
            gram_[p-1][i] = v;
            if (i < Height * 80) videoDirty_[i / 80] = 3;
        }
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
uint8_t MZ_HOT(keyboard) Machine::keyboard() const {
    const unsigned row = e8_ & 15;
    if (!(e8_ & 0x10) || row == 15) {
        uint8_t bits = 0;
        for (auto v : keys_) bits |= v;
        return uint8_t(~bits);
    }
    return row < 12 ? uint8_t(~keys_[row]) : 0xff;
}
uint8_t MZ_HOT(in) Machine::in(uint16_t port) {
    switch (port & 0xff) {
    case 0xd8: case 0xd9: case 0xda: case 0xdb: return fdc_.in(port);
    case 0xe0: return pa_;
    case 0xe1: return uint8_t(tape_.portB() | ((keys_[3] & 0x80) ? 0 : 0x80) | (blanking() ? 1 : 0));
    case 0xe2: return pc_;
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: return pit_.read(port & 3);
    case 0xe8: return e8_;
    case 0xea: return keyboard();
    default: return 0xff;
    }
}
void MZ_HOT(setPC) Machine::setPC(uint8_t v) {
    const uint8_t changed = pc_ ^ v;
    pc_ = v;
    tape_.setPC(v);
    if (changed & 1) invalidateVideo();
    if (changed & 8) bstTicks_ = (v & 8) ? 0 : CpuHz / 100;
    if ((changed & v & 2) != 0) {
        iplMode_ = false;
        reset_ = Reset::Normal;
    }
}
void MZ_HOT(out) Machine::out(uint16_t port, uint8_t v) {
    switch (port & 0xff) {
    case 0xd8: case 0xd9: case 0xda: case 0xdb:
    case 0xdc: case 0xdd: case 0xde: fdc_.out(port, v); break;
    case 0xe0:
        tape_.controls(pa_, v);
        if ((pa_ ^ v) & 0x10) invalidateVideo();
        pa_ = v;
        break;
    case 0xe2: setPC(v); break;
    case 0xe3:
        if (v & 0x80) { if (pa_ & 0x10) invalidateVideo(); pa_ = 0; setPC(0); }
        else {
            const uint8_t mask = uint8_t(1u << ((v >> 1) & 7));
            setPC(v & 1 ? uint8_t(pc_ | mask) : uint8_t(pc_ & ~mask));
        }
        break;
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: pit_.write(port & 3, v); break;
    case 0xe8: if ((e8_ ^ v) & 0x20) invalidateVideo(); e8_ = v; break;
    case 0xf0: case 0xf1: case 0xf2: case 0xf3: pit_.pulseGates(); break;
    case 0xf4: if ((f4_ ^ v) & 7) invalidateVideo(); f4_ = v; break;
    case 0xf5: if ((f5_ ^ v) & 15) invalidateVideo(); f5_ = v; break;
    case 0xf6: if ((f6_ ^ v) & 15) invalidateVideo(); f6_ = v; break;
    case 0xf7: f7_ = v; break;
    default: break;
    }
}
void MZ_HOT(tick) Machine::tick() {
    if (audioSink_) {
        int16_t sample;
        if (beeper_.tick(speaker(), sample, tapeMonitor_ && tape_.monitorData())) audioSink_(sample);
    }
    tape_.tick();
    if (fdc_.inserted()) fdc_.advance(1);
    pit_.tick();
    if (++phase_ == FrameTicks) phase_ = 0;
    if (bstTicks_ && --bstTicks_ == 0) {
        iplMode_ = true;
        reset_ = Reset::Ipl;
    }
}
void MZ_HOT(advance) Machine::advance(unsigned ticks) {
    if (!ticks) return;
    if (audioSink_ && tapeMonitor_ && tape_.moving()) {
        const bool pc2 = speaker();
        tape_.advanceMonitored(ticks, [this, pc2](unsigned n, bool tapeHigh) {
            beeper_.advance(n, pc2, audioSink_, tapeHigh);
        });
    } else {
        tape_.advanceTicks(ticks);
        if (audioSink_) beeper_.advance(ticks, speaker(), audioSink_);
    }
    if (fdc_.inserted()) fdc_.advance(ticks);
    pit_.advance(ticks);
    if (bstTicks_) {
        if (ticks >= bstTicks_) {
            bstTicks_ = 0;
            iplMode_ = true;
            reset_ = Reset::Ipl;
        } else bstTicks_ -= ticks;
    }
    // Fast CPU syncs at most once per 253 T, except for a bounded WAIT.
    // Avoid a division on that path, while supporting larger host-test spans.
    if (ticks >= FrameTicks) ticks %= FrameTicks;
    phase_ += ticks;
    if (phase_ >= FrameTicks) phase_ -= FrameTicks;
}
unsigned MZ_HOT(wait_ticks) Machine::waitTicks(uint16_t a, unsigned pending) const {
    if (window(a) == Window::Ram) return 0;
    unsigned p = phase_ + pending;
    if (p >= FrameTicks) p %= FrameTicks;
    if (p >= 218 * LineTicks) return 0;
    const unsigned h = p % LineTicks;
    return h >= 2 && h < 165 ? 165 - h : 0;
}
bool MZ_HOT(blanking) Machine::blanking() const {
    return phase_ >= Height * LineTicks || phase_ % LineTicks >= 165;
}
bool MZ_HOT(videoWait) Machine::videoWait(uint16_t a) const {
    // MZ-2K Player's measured free window, including 18 non-visible lines.
    // At this layer the caller chooses the bus sampling phase.
    if (window(a) == Window::Ram || phase_ >= 218 * LineTicks) return false;
    const unsigned h = phase_ % LineTicks;
    return (h + LineTicks - 165) % LineTicks >= 90;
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

void Machine::invalidateVideo() {
    std::memset(videoDirty_, 3, sizeof videoDirty_);
}

namespace {
// SRAM tables: eight one-bit plane pixels expanded to eight nibbles.
// The text generator has opposite bit order; 40-column glyphs double X.
struct PackedTables {
    uint32_t plane[256], text[256], wideText[16];
    PackedTables() {
        for (unsigned b = 0; b < 256; ++b) {
            uint32_t p = 0, t = 0;
            for (unsigned k = 0; k < 8; ++k) {
                p |= uint32_t((b >> k) & 1u) << (4*k);
                t |= uint32_t((b >> (7-k)) & 1u) << (4*k);
            }
            plane[b] = p; text[b] = t;
        }
        for (unsigned b = 0; b < 16; ++b) {
            uint32_t t = 0;
            for (unsigned k = 0; k < 4; ++k)
                if (b & (8u >> k)) t |= 0x11u << (8*k);
            wideText[b] = t;
        }
    }
};
static PackedTables packedTables;
}

void MZ_HOT(renderPackedLine) Machine::renderPackedLine(unsigned y, uint8_t* dst, Monitor monitor) const {
    if (!dst) return;
    const bool green = monitor == Monitor::Green;
    const bool reverse = !(pa_ & 0x10);
    const unsigned bg = f4_ & 7, fg = f5_ & 7;
    if (y >= Height || (!green && reverse) || (pc_ & 1)) {
        const unsigned c = y >= Height || (!green && reverse) ? 0 : green ? (reverse ? 4 : 0) : bg;
        std::memset(dst, c * 0x11u, Width / 2);
        return;
    }
    const bool wide = (e8_ & 0x20) != 0;
    const unsigned cols = wide ? 80 : 40;
    const uint8_t* text = text_ + (y >> 3) * cols;
    const unsigned go = y * 80;
    const unsigned mask = f6_ & 7;
    const uint32_t bgWord = bg * 0x11111111u, fgWord = fg * 0x11111111u;
    const uint32_t reverseWord = reverse ? 0x44444444u : 0;
    uint8_t glyph = 0;
    // Constant-size memcpy avoids aliasing a byte array as uint32_t.
    // All platform rows are aligned; compiler can emit a word store.
#if defined(__GNUC__)
    dst = static_cast<uint8_t*>(__builtin_assume_aligned(dst, 4));
#endif
    for (unsigned i = 0; i < 80; ++i) {
        if (wide || !(i & 1)) glyph = font_ ? font_[unsigned(*text++) * 8 + (y & 7)] : 0;
        const uint32_t t = wide ? packedTables.text[glyph] : packedTables.wideText[(i & 1) ? glyph & 15 : glyph >> 4];
        const unsigned b = mask & 1 ? gram_[0][go+i] : 0;
        const unsigned r = mask & 2 ? gram_[1][go+i] : 0;
        const unsigned g = mask & 4 ? gram_[2][go+i] : 0;
        uint32_t word;
        if (green) {
            word = ((t | ((f6_ & 8) ? 0 : packedTables.plane[b | r | g])) << 2) ^ reverseWord;
        } else {
            const uint32_t graph = packedTables.plane[b] | (packedTables.plane[r] << 1) | (packedTables.plane[g] << 2);
            const uint32_t gm = packedTables.plane[b | r | g] * 15u;
            const uint32_t tm = t * 15u;
            if (f5_ & 8) word = graph | ((fgWord & tm) & ~gm) | (bgWord & ~(gm | tm));
            else word = (graph & ~tm) | (fgWord & tm) | (bgWord & ~(gm | tm));
        }
        std::memcpy(dst + i * 4, &word, sizeof word);
    }
}
}
