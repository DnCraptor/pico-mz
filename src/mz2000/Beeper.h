// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// A PC2-driven 1-bit speaker, integrated over exact 48 kHz PCM windows.
// At 4 MHz one Z80 tick is 3 units; one PCM sample is 250 units.
// This avoids floating point, fractional drift and point-sampling aliasing.
class Beeper {
public:
    static constexpr unsigned SampleRate = 48000;
    void reset() { *this = Beeper{}; }
    bool tick(bool high, int16_t& sample) {
        constexpr unsigned step = 3, period = 250;
        const unsigned next = phase_ + step;
        if (next < period) {
            phase_ = next;
            if (high) high_ += step;
            return false;
        }
        const unsigned tail = next - period;
        if (high) high_ += step - tail;
        const int32_t input = int32_t(high_ * 48u); // 0..12000
        // Remove DC (speaker coupling) with a fixed-point low-pass estimate.
        dc_ += input - dc_ / 256;
        sample = int16_t(input - dc_ / 256);
        phase_ = tail;
        high_ = high ? tail : 0;
        return true;
    }
private:
    unsigned phase_ = 0, high_ = 0;
    int32_t dc_ = 0;
};
}
