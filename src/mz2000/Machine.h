// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include "Tape.h"
#include "Pit8253.h"
#include "Beeper.h"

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
    Tape& tape() { return tape_; }
    uint8_t read(uint16_t address) const;
    void write(uint16_t address, uint8_t value);
    uint8_t in(uint16_t port);
    using AudioSink = void (*)(int16_t);
    void setAudioSink(AudioSink sink) { audioSink_ = sink; beeper_.reset(); }
    void out(uint16_t port, uint8_t value);
    void key(unsigned row, unsigned bit, bool pressed);
    void releaseKeys();
    void tick();
    bool blanking() const;
    bool videoWait(uint16_t address) const;
    Reset takeReset();
    bool speaker() const { return (pc_ & 4) != 0; }
    uint32_t frameTick() const { return phase_; }
    bool iplMode() const { return iplMode_; }
    // Native indexed scanline: B=1, R=2, G=4; green monitor uses 0/4.
    // Call with CPU stopped or serialize access on the platform side.
    void renderLine(unsigned y, uint8_t* dst, Monitor monitor) const;
private:
    enum class Window : uint8_t { Ram, Text, Graphics };
    Window window(uint16_t address) const;
    void setPC(uint8_t value);
    uint8_t keyboard() const;
    Tape tape_;
    Pit8253 pit_;
    Beeper beeper_;
    AudioSink audioSink_ = nullptr;
    uint8_t ram_[65536]{};
    uint8_t gram_[3][PlaneSize]{};
    uint8_t text_[2048]{};
    uint8_t keys_[12]{};
    const uint8_t* ipl_ = nullptr;
    const uint8_t* font_ = nullptr;
    uint8_t pa_ = 0xff, pc_ = 0, e8_ = 0, f4_ = 0, f5_ = 7, f6_ = 0, f7_ = 0;
    uint32_t phase_ = 0, bstTicks_ = 0;
    bool iplMode_ = true;
    Reset reset_ = Reset::None;
};
}
