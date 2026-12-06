// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// Decode the standard Sharp two-copy header and body directly into a caller's
// unused MZT storage. Nothing is published until both copies and their
// population-count checksums agree. No pulse or second body buffer.
class TapeRecorder {
public:
    enum class Result : uint8_t { Idle, Active, Complete, Invalid, Full };
    void begin(uint8_t* dst, unsigned capacity, bool level) {
        *this = TapeRecorder{};
        dst_ = dst; capacity_ = capacity; level_ = level;
        result_ = capacity >= 129 ? Result::Active : Result::Full;
    }
    void advance(unsigned ticks) {
        if (result_ == Result::Active && level_ && rising_)
            high_ += ticks < 3000u - high_ ? ticks : 3000u - high_;
    }
    void write(bool level) {
        if (result_ != Result::Active || level == level_) return;
        level_ = level;
        if (level) { high_ = 0; rising_ = true; return; }
        if (!rising_) return; // a high level predating REC is not a pulse
        rising_ = false;
        if (high_ < 300 || high_ > 2200) {
            if (phase_ == Phase::Hunt) { longs_ = shorts_ = 0; return; }
            fail(); return;
        }
        pulse(high_ > 1000);
    }
    Result finish() {
        if (result_ == Result::Active) fail();
        return result_;
    }
    Result result() const { return result_; }
    unsigned size() const { return result_ == Result::Complete ? 128 + body_ : 0; }
private:
    enum class Phase : uint8_t { Hunt, Start, Bits, Trailer, Gap };
    uint8_t* dst_ = nullptr;
    unsigned capacity_ = 0, body_ = 0, pos_ = 0, high_ = 0;
    unsigned longs_ = 0, shorts_ = 0, bits_ = 0;
    uint16_t sum_ = 0, recordedSum_ = 0;
    uint8_t value_ = 0;
    bool level_ = false, rising_ = false, bodyBlock_ = false, duplicate_ = false;
    Result result_ = Result::Idle;
    Phase phase_ = Phase::Hunt;
    unsigned bytes() const { return bodyBlock_ ? body_ : 128; }
    uint8_t* block() const { return dst_ + (bodyBlock_ ? 128 : 0); }
    void fail() { result_ = Result::Invalid; }
    void startCopy() { pos_=0; sum_=recordedSum_=0; phase_=Phase::Start; }
    void storeByte() {
        const unsigned n = bytes();
        if (pos_ < n) {
            if (duplicate_) { if (block()[pos_] != value_) { fail(); return; } }
            else block()[pos_] = value_;
            for (unsigned i=0; i<8; ++i) sum_ += (value_ >> i) & 1;
        } else if (pos_ == n) recordedSum_ = uint16_t(value_) << 8;
        else {
            recordedSum_ |= value_;
            if (recordedSum_ != sum_) { fail(); return; }
        }
        phase_ = ++pos_ == n+2 ? Phase::Trailer : Phase::Start;
    }
    void endCopy() {
        if (!duplicate_) { duplicate_=true; shorts_=0; phase_=Phase::Gap; return; }
        if (bodyBlock_) { result_=Result::Complete; return; }
        body_ = unsigned(dst_[0x12]) | (unsigned(dst_[0x13]) << 8);
        if (!body_) { fail(); return; }
        if (body_ > capacity_-128) { result_=Result::Full; return; }
        bodyBlock_=true; duplicate_=false; longs_=shorts_=0; phase_=Phase::Hunt;
    }
    void pulse(bool bit) {
        switch (phase_) {
        case Phase::Hunt: {
            const unsigned mark=bodyBlock_ ? 20 : 40;
            if (bit) {
                if (longs_ >= mark && shorts_ >= mark) { startCopy(); return; }
                if (shorts_) { longs_=0; shorts_=0; }
                if (longs_ < mark) ++longs_;
            } else if (longs_ >= mark) { if (shorts_ < mark) ++shorts_; }
            else longs_=0;
            return;
        }
        case Phase::Gap:
            // Standard duplicate follows the closing long and short leader.
            if (!bit) { if (shorts_ < 256) ++shorts_; return; }
            if (!shorts_) { fail(); return; }
            startCopy(); // this long is the start bit of byte zero
            [[fallthrough]];
        case Phase::Start:
            if (!bit) { fail(); return; }
            bits_=0; value_=0; phase_=Phase::Bits; return;
        case Phase::Bits:
            value_=uint8_t((value_<<1) | bit);
            if (++bits_==8) storeByte();
            return;
        case Phase::Trailer:
            if (!bit) { fail(); return; }
            endCopy(); return;
        }
    }
};
}
