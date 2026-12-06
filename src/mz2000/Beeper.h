// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// PC2 and optional cassette RDATA/WDATA monitor, integrated over 48 kHz PCM windows.
// At 4 MHz one Z80 tick is 3 units; one PCM sample is 250 units.
// This avoids floating point, fractional drift and point-sampling aliasing.
class Beeper {
public:
    static constexpr unsigned SampleRate = 48000;
    void reset() { *this = Beeper{}; }
    bool tick(bool high, int16_t& sample, bool tapeHigh = false) {
        const unsigned level = (high ? 48u : 0u) + (tapeHigh ? 12u : 0u);
        constexpr unsigned step = 3, period = 250;
        const unsigned next = phase_ + step;
        if (next < period) {
            phase_ = next;
            area_ += level * step;
            return false;
        }
        const unsigned tail = next - period;
        area_ += level * (step - tail);
        const int32_t input = int32_t(area_); // 0..15000 (PC2 12000, tape 3000)
        // Remove DC (speaker coupling) with a fixed-point low-pass estimate.
        dc_ += input - dc_ / 256;
        sample = int16_t(input - dc_ / 256);
        phase_ = tail;
        area_ = level * tail;
        return true;
    }
    // Integrate constant PC2/RDATA over a span, retaining the same sample
    // boundaries and filter state as tick(). The sink receives every sample.
    template<class Sink> void advance(unsigned ticks, bool high, Sink sink, bool tapeHigh = false) {
        const unsigned level = (high ? 48u : 0u) + (tapeHigh ? 12u : 0u);
        uint64_t units = uint64_t(ticks) * 3u;
        while (units >= 250u - phase_) {
            const unsigned n = 250u - phase_;
            area_ += level * n;
            units -= n;
            const int32_t input = int32_t(area_);
            dc_ += input - dc_ / 256;
            sink(int16_t(input - dc_ / 256));
            phase_ = area_ = 0;
        }
        phase_ += unsigned(units);
        area_ += level * unsigned(units);
    }
private:
    friend class MachineCoreState;
    unsigned phase_ = 0, area_ = 0;
    int32_t dc_ = 0;
};
}
