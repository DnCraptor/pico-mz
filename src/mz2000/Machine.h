// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include "Tape.h"
#include "Pit8253.h"
#include "Beeper.h"
#include "Fdc.h"

namespace mz2000 {
class Machine {
public:
    static constexpr unsigned Width = 640, Height = 200;
    static constexpr unsigned CpuHz = 4000000, LineTicks = 253, FrameLines = 280;
    static constexpr unsigned FrameTicks = LineTicks * FrameLines;
    static constexpr unsigned RomSize = 2048, PlaneSize = 16384;
    enum class Monitor : uint8_t { Green, Colour };
    enum class Reset : uint8_t { None, Normal, Ipl };

    // ROM storage is owned by the caller and must remain valid.
    void setRoms(const uint8_t* ipl, const uint8_t* font);
    void powerOn();
    // Raw boot binary at 0000h; caller resets the CPU after success.
    static constexpr unsigned MaxDatSize = Width * Height / 2; // one packed frame
    bool loadDat(const uint8_t* data, size_t size);
    // Boot the first record of the inserted tape; return CPU entry and stack.
    // On failure neither machine state nor tape position is changed.
    bool bootTape(uint16_t& entry, uint16_t& stack);
    Tape& tape() { return tape_; }
    Fdc& fdc() { return fdc_; }
    // 2 KiB pages, including IPL aliasing and the text VRAM mirror.
    // VRAM writes must go through write() for dirty tracking.
    struct MemoryPage { const uint8_t* read; uint8_t* write; bool contended; };
    MemoryPage memoryPage(unsigned page);
    uint8_t read(uint16_t address) const;
    void write(uint16_t address, uint8_t value);
    uint8_t in(uint16_t port);
    using AudioSink = void (*)(int16_t);
    // Emulator-side convenience, not a connection on the original MZ-2000.
    bool tapeMonitor() const { return tapeMonitor_; }
    void setTapeMonitor(bool enabled) { tapeMonitor_ = enabled; }
    void setAudioSink(AudioSink sink) { audioSink_ = sink; beeper_.reset(); }
    void out(uint16_t port, uint8_t value);
    void key(unsigned row, unsigned bit, bool pressed);
    void releaseKeys();
    void tick();
    // Advance peripherals over a period with no external I/O changes.
    void advance(unsigned ticks);
    // Earliest pending BST reset is a synchronization barrier for the fast CPU.
    bool resetDue(unsigned pending) const { return bstTicks_ && pending >= bstTicks_; }
    unsigned waitTicks(uint16_t address, unsigned pending) const;
    bool blanking() const;
    bool videoWait(uint16_t address) const;
    Reset takeReset() {
        const auto r = reset_;
        reset_ = Reset::None;
        return r;
    }
    bool speaker() const { return (pc_ & 4) != 0; }
    uint32_t frameTick() const { return phase_; }
    bool iplMode() const { return iplMode_; }
    // Native indexed scanline: B=1, R=2, G=4; green monitor uses 0/4.
    // Call with CPU stopped or serialize access on the platform side.
    void renderLine(unsigned y, uint8_t* dst, Monitor monitor) const;
    // Native BRG nibbles, low nibble first. dst is 4-byte aligned.
    void renderPackedLine(unsigned y, uint8_t* dst, Monitor monitor) const;
    // Each framebuffer slot independently acknowledges changed rows.
    void invalidateVideo();
    bool takeVideoDirty(unsigned y, unsigned slot) {
        const uint8_t bit = uint8_t(1u << slot);
        const bool dirty = (videoDirty_[y] & bit) != 0;
        videoDirty_[y] &= uint8_t(~bit);
        return dirty;
    }
private:
    friend class MachineCoreState;
    enum class Window : uint8_t { Ram, Text, Graphics };
    Window window(uint16_t address) const;
    void setPC(uint8_t value);
    void directBootDefaults();
    uint8_t keyboard() const;
    Tape tape_;
    Fdc fdc_;
    Pit8253 pit_;
    Beeper beeper_;
    AudioSink audioSink_ = nullptr;
    bool tapeMonitor_ = true;
    uint8_t ram_[65536]{};
    uint8_t gram_[3][PlaneSize]{};
    uint8_t text_[2048]{};
    uint8_t keys_[12]{};
    uint8_t videoDirty_[Height]{};
    const uint8_t* ipl_ = nullptr;
    const uint8_t* font_ = nullptr;
    uint8_t pa_ = 0xff, pc_ = 0, e8_ = 0, f4_ = 0, f5_ = 7, f6_ = 0, f7_ = 0;
    uint32_t phase_ = 0, bstTicks_ = 0;
    bool iplMode_ = true;
    Reset reset_ = Reset::None;
};
}
