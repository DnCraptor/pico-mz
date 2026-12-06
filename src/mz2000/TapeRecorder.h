// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// Decode the standard Sharp two-copy header and body into memory or a file.
// File writes use a bounded buffer; the same buffer reads back the first copy.
// The caller commits or truncates the append after finish().
class TapeRecorder {
public:
    enum class Result : uint8_t { Idle, Active, Complete, Invalid, Full, IoError };
    using Reader = bool (*)(void*, uint32_t, uint8_t*, unsigned);
    using Writer = bool (*)(void*, uint32_t, const uint8_t*, unsigned);
    static constexpr unsigned BufferSize = 512;
    void begin(uint8_t* dst, unsigned capacity, bool level) {
        *this = TapeRecorder{};
        dst_ = dst; capacity_ = capacity; level_ = level;
        result_ = capacity >= 129 ? Result::Active : Result::Full;
    }
    void beginFile(void* context, Reader reader, Writer writer, uint32_t base,
                   unsigned capacity, bool level) {
        begin(nullptr, capacity, level);
        context_=context; reader_=reader; writer_=writer; base_=base;
        if (!reader || !writer) result_=Result::IoError;
    }
    uint16_t headerSum() const { return headerSum_; }
    uint16_t bodySum() const { return bodySum_; }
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
    void* context_ = nullptr;
    Reader reader_ = nullptr;
    Writer writer_ = nullptr;
    uint32_t base_ = 0, bufferPos_ = 0;
    unsigned buffered_ = 0;
    uint8_t buffer_[BufferSize]{};
    uint16_t headerSum_ = 0, bodySum_ = 0;
    bool flush() {
        if (!writer_ || !buffered_) return true;
        if (!writer_(context_,base_+bufferPos_,buffer_,buffered_)) {
            result_=Result::IoError; return false;
        }
        buffered_=0; return true;
    }
    bool put(unsigned p, uint8_t v) {
        if (!writer_) { dst_[p]=v; return true; }
        if (!buffered_) bufferPos_=p;
        buffer_[buffered_++]=v;
        return buffered_!=BufferSize || flush();
    }
    bool get(unsigned p, unsigned end, uint8_t& v) {
        if (!reader_) { v=dst_[p]; return true; }
        if (!buffered_ || p<bufferPos_ || p-bufferPos_>=buffered_) {
            bufferPos_=p; buffered_=end-p;
            if (buffered_>BufferSize) buffered_=BufferSize;
            if (!reader_(context_,base_+p,buffer_,buffered_)) {
                buffered_=0; result_=Result::IoError; return false;
            }
        }
        v=buffer_[p-bufferPos_]; return true;
    }
    unsigned capacity_ = 0, body_ = 0, pos_ = 0, high_ = 0;
    unsigned longs_ = 0, shorts_ = 0, bits_ = 0;
    uint16_t sum_ = 0, recordedSum_ = 0;
    uint8_t value_ = 0;
    bool level_ = false, rising_ = false, bodyBlock_ = false, duplicate_ = false;
    Result result_ = Result::Idle;
    Phase phase_ = Phase::Hunt;
    unsigned bytes() const { return bodyBlock_ ? body_ : 128; }

    void fail() { result_ = Result::Invalid; }
    void startCopy() { pos_=0; sum_=recordedSum_=0; phase_=Phase::Start; }
    void storeByte() {
        const unsigned n = bytes();
        if (pos_ < n) {
            const unsigned start=bodyBlock_ ? 128 : 0;
            if (duplicate_) {
                uint8_t expected;
                if (!get(start+pos_,start+n,expected)) return;
                if (expected!=value_) { fail(); return; }
            } else {
                if (!put(start+pos_,value_)) return;
                if (!bodyBlock_ && pos_==0x12) body_=value_;
                if (!bodyBlock_ && pos_==0x13) body_|=unsigned(value_)<<8;
            }
            for (unsigned i=0; i<8; ++i) sum_ += (value_ >> i) & 1;
        } else if (pos_ == n) recordedSum_ = uint16_t(value_) << 8;
        else {
            recordedSum_ |= value_;
            if (recordedSum_ != sum_) { fail(); return; }
        }
        phase_ = ++pos_ == n+2 ? Phase::Trailer : Phase::Start;
    }
    void endCopy() {
        if (!duplicate_) {
            if (!flush()) return;
            if (bodyBlock_) bodySum_=sum_; else headerSum_=sum_;
            duplicate_=true; shorts_=0; phase_=Phase::Gap; return;
        }
        buffered_=0; // discard duplicate-read cache before the next write
        if (bodyBlock_) { result_=Result::Complete; return; }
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
