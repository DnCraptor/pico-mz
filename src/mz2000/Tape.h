// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace mz2000 {
// Read-only single-file MZT/MZF cassette. All positions are in emulated
// Z80 T-states, not host time. No pre-expanded pulse buffer is required.
// Pulse format: nezipop/mzplayer js/tape.js, see stage1 MIT notice.
class Tape {
public:
    static constexpr unsigned HeaderSize = 128, MaxSize = HeaderSize + 65535;
    // Caller owns the image; keep it unchanged until eject().
    bool insert(const uint8_t* data, size_t size) {
        eject();
        if (!data || size < HeaderSize || size > MaxSize) return false;
        const unsigned body = unsigned(data[0x12]) | (unsigned(data[0x13]) << 8);
        if (!body || size != HeaderSize + body) return false;
        unsigned n = 0;
        addFileBlock(n, data, HeaderSize, 10000, 40);
        addFileBlock(n, data + HeaderSize, body, 11000, 20);
        inserted_ = true;
        rewind();
        return true;
    }
    void eject() { inserted_ = false; mode_ = Mode::Stop; seg_ = Count; offset_ = index_ = 0; }
    void rewind() {
        lines_ = 0xff;
        mode_ = Mode::Stop;
        seg_ = inserted_ ? 0 : Count;
        index_ = offset_ = 0;
        if (inserted_) cachePulse();
    }
    bool inserted() const { return inserted_; }
    bool playing() const { return mode_ == Mode::Play; }
    bool atEnd() const { return seg_ == Count; }
    bool moving() const { return mode_ != Mode::Stop; }
    bool readData() const { return playing() && !atEnd() && offset_ < high_; }
    uint8_t portB() const {
        if (!inserted_) return 0x38;
        // Present, write protected; end sensor active low.
        return uint8_t(0x10 | (atEnd() ? 0 : 8) |
                       (readData() ? 0x40 : 0));
    }
    void controls(uint8_t old, uint8_t value) {
        lines_ = value;
        if (!inserted_) return;
        const uint8_t rose = uint8_t(~old & value);
        if (rose & 8) { mode_ = Mode::Stop; return; }
        if (rose & 1) startRewind();
        else if (rose & 2) mode_ = atEnd() ? Mode::Stop : Mode::Forward;
        if (rose & 4) mode_ = atEnd() ? Mode::Stop : Mode::Play;
    }
    // Advance a constant-control interval. PLAY skips directly to pulse
    // boundaries; retain the existing exact single-step behavior for seeks.
    void advanceTicks(unsigned ticks) {
        while (ticks && mode_ != Mode::Stop) {
            if (mode_ == Mode::Play) {
                const unsigned remaining = duration_ - offset_;
                const unsigned n = ticks < remaining ? ticks : remaining;
                advance(n);
                ticks -= n;
            } else {
                tick();
                --ticks;
            }
        }
    }
    // Emit constant RDATA intervals before advancing the tape clock. PLAY
    // splits at both edges of each pulse; seeking is silent, including the
    // tick on which a seek ends and automatic playback starts.
    template<class Sink> void advanceMonitored(unsigned ticks, Sink sink) {
        while (ticks) {
            if (mode_ == Mode::Stop) { sink(ticks, false); return; }
            if (mode_ == Mode::Play) {
                const bool high = readData();
                const unsigned remaining = (high ? high_ : duration_) - offset_;
                const unsigned n = ticks < remaining ? ticks : remaining;
                sink(n, high);
                advance(n);
                ticks -= n;
            } else {
                // Preserve the existing seek stepping, but batch silent PCM.
                unsigned n = 0;
                do { tick(); ++n; }
                while (n < ticks && mode_ != Mode::Play && mode_ != Mode::Stop);
                sink(n, false);
                ticks -= n;
            }
        }
    }
    void tick() {
        switch (mode_) {
        case Mode::Stop: return;
        case Mode::Play: advance(1); return;
        case Mode::Forward: advance(8); return;
        case Mode::Rewind: retreat(8); return;
        }
    }
private:
    enum class Mode : uint8_t { Stop, Play, Forward, Rewind };
    struct Segment {
        const uint8_t* data;
        uint32_t pulses;
        unsigned bytes;
        uint16_t sum;
        bool bit;
    };
    static constexpr unsigned Count = 14;
    Segment segments_[Count]{};
    Mode mode_ = Mode::Stop;
    bool inserted_ = false;
    uint8_t lines_ = 0xff;
    unsigned seg_ = Count, index_ = 0, offset_ = 0;
    unsigned high_ = 667, duration_ = 1327;
    static uint16_t checksum(const uint8_t* p, unsigned n) {
        unsigned sum = 0;
        for (unsigned i = 0; i < n; ++i)
            for (unsigned b = 0; b < 8; ++b) sum += (p[i] >> b) & 1;
        return uint16_t(sum);
    }
    void addFileBlock(unsigned& n, const uint8_t* p, unsigned bytes,
                      unsigned leader, unsigned mark) {
        const Segment block{p, (bytes + 2) * 9 + 1, bytes, checksum(p, bytes), false};
        segments_[n++] = {nullptr, leader, 0, 0, false};
        segments_[n++] = {nullptr, mark, 0, 0, true};
        segments_[n++] = {nullptr, mark, 0, 0, false};
        segments_[n++] = {nullptr, 1, 0, 0, true};
        segments_[n++] = block;
        segments_[n++] = {nullptr, 256, 0, 0, false};
        segments_[n++] = block;
    }
    void cachePulse() {
        const auto& s = segments_[seg_];
        bool bit = s.bit;
        if (s.data) {
            const unsigned byte = index_ / 9, b = index_ % 9;
            if (!b) bit = true; // start pulse, including final long
            else {
                const unsigned v = byte < s.bytes ? s.data[byte] :
                    byte == s.bytes ? s.sum >> 8 : s.sum & 255;
                bit = ((v >> (8-b)) & 1) != 0;
            }
        }
        high_ = bit ? 1332 : 667;
        duration_ = bit ? 2662 : 1327;
    }
    void startRewind() {
        if (!seg_ && !index_ && !offset_) {
            mode_ = (lines_ & 0x40) ? Mode::Stop : Mode::Play;
        } else mode_ = Mode::Rewind;
    }
    void advance(unsigned ticks) {
        offset_ += ticks;
        if (offset_ < duration_) return;
        offset_ -= duration_;
        if (++index_ == segments_[seg_].pulses) { ++seg_; index_ = 0; }
        if (atEnd()) {
            offset_ = 0;
            if (mode_ == Mode::Play && !(lines_ & 0x20)) startRewind();
            else mode_ = Mode::Stop;
        } else cachePulse();
    }
    void retreat(unsigned ticks) {
        if (offset_ >= ticks) {
            offset_ -= ticks;
            if (!seg_ && !index_ && !offset_) startRewind();
            return;
        }
        const unsigned rest = ticks - offset_;
        if (!index_) {
            if (!seg_) { offset_ = 0; startRewind(); return; }
            --seg_;
            index_ = segments_[seg_].pulses;
        }
        --index_;
        cachePulse();
        offset_ = duration_ - rest;
    }
};
}
