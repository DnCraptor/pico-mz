// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// Intel 8253, clocked by the MZ-2000's 4 MHz / 128 source.
// OUT0 -> CLK1 -> OUT1 -> CLK2. A clock is counted on its falling edge.
// No 8254 read-back command. Port reads have state (LSB/MSB and latch).
class Pit8253 {
public:
    void reset() { *this = Pit8253{}; }
    void tick() {
        if (++divider_ == 128) { divider_ = 0; clock(0); }
    }
    void advance(unsigned ticks) {
        // Preserve the exact 128-T divider phase, including zero-length calls.
        const unsigned tail = unsigned(divider_) + (ticks & 127u);
        unsigned clocks = (ticks >> 7) + (tail >> 7);
        divider_ = uint8_t(tail & 127u);
        while (clocks--) clock(0);
    }
    void pulseGates() {
        gate(0, false); gate(1, false);
        gate(0, true); gate(1, true);
    }
    bool output(unsigned n) const { return n < 3 && counters_[n].out; }
    uint8_t read(unsigned port) {
        if (port >= 3) return 0xff;
        auto& c = counters_[port];
        const uint16_t v = c.latched ? c.latch : countWord(c);
        if (c.access == 1) { c.latched = false; return uint8_t(v); }
        if (c.access == 2) { c.latched = false; return uint8_t(v >> 8); }
        const bool low = c.readLow;
        c.readLow = !low;
        if (!low) c.latched = false;
        return uint8_t(low ? v : v >> 8);
    }
    void write(unsigned port, uint8_t value) {
        if (port == 3) {
            const unsigned n = value >> 6;
            if (n == 3) return;
            auto& c = counters_[n];
            const unsigned access = (value >> 4) & 3;
            if (!access) {
                if (!c.latched) {
                    c.latch = countWord(c); c.latched = true;
                }
                return;
            }
            c.access = uint8_t(access);
            c.mode = uint8_t((value >> 1) & 7);
            if (c.mode >= 6) c.mode -= 4;
            c.bcd = (value & 1) != 0;
            c.latched = false; c.readLow = c.writeLow = true;
            c.valid = false; c.state = State::Idle;
            setOut(n, c.mode != 0);
            return;
        }
        if (port >= 3) return;
        auto& c = counters_[port];
        if (c.access == 3 && c.writeLow) {
            c.pendingLow = value; c.writeLow = false;
            if (c.mode == 0) { c.state = State::Idle; setOut(port, false); }
            return;
        }
        const uint16_t word = c.access == 1 ? value : c.access == 2
            ? uint16_t(value << 8) : uint16_t(c.pendingLow | (value << 8));
        c.writeLow = true;
        c.reload = decode(word, c.bcd);
        c.valid = true;
        switch (c.mode) {
        case 0: c.state = State::Load; setOut(port, false); break;
        case 1: case 5:
            if (c.state == State::Idle) c.state = State::Armed;
            break;
        case 2: case 3:
            // A new count in an active period is used only at reload.
            if (c.state == State::Idle) c.state = State::Load;
            break;
        case 4: c.state = State::Load; break;
        }
    }
    // Also exposed for independent timer tests and the gate pulse hardware.
    void gate(unsigned n, bool high) {
        if (n >= 3) return;
        auto& c = counters_[n];
        if (c.gate == high) return;
        c.gate = high;
        if (high) {
            if (c.valid && (c.mode == 1 || c.mode == 2 || c.mode == 3 || c.mode == 5))
                c.state = State::Load;
        } else if (c.mode == 2 || c.mode == 3) setOut(n, true);
    }
    void clock(unsigned n) {
        if (n >= 3) return;
        auto& c = counters_[n];
        if (c.state == State::Idle || c.state == State::Armed) return;
        if (c.state == State::Load) {
            if (!c.gate && (c.mode == 2 || c.mode == 3)) return;
            c.count = periodicCount(c); c.state = State::Run;
            if (c.mode == 3) c.half = (c.count + 1) / 2;
            setOut(n, c.mode != 0 && c.mode != 1);
            return;
        }
        if (c.state == State::Strobe) {
            setOut(n, true); c.state = State::Done;
        }
        if (!c.gate && (c.mode == 0 || c.mode == 2 || c.mode == 3 || c.mode == 4)) return;
        if (c.state == State::Done) { decrement(c, 1); return; }
        switch (c.mode) {
        case 0: case 1:
            decrement(c, 1);
            if (!c.count) { setOut(n, true); c.state = State::Done; }
            break;
        case 2:
            decrement(c, 1);
            if (c.count == 1) setOut(n, false);
            else if (!c.count) { c.count = periodicCount(c); setOut(n, true); }
            break;
        case 3:
            if (--c.half == 0) {
                const bool high = !c.out;
                c.count = periodicCount(c);
                c.half = (c.count + unsigned(high)) / 2;
                setOut(n, high);
            } else decrement(c, 2);
            break;
        case 4: case 5:
            decrement(c, 1);
            if (!c.count) { setOut(n, false); c.state = State::Strobe; }
            break;
        }
    }
private:
    friend class MachineCoreState;
    enum class State : uint8_t { Idle, Armed, Load, Run, Strobe, Done };
    struct Counter {
        uint32_t reload = 0, count = 0, half = 0;
        uint16_t latch = 0;
        uint8_t access = 3, mode = 0, pendingLow = 0;
        State state = State::Idle;
        bool bcd = false, out = true, gate = true, valid = false;
        bool latched = false, readLow = true, writeLow = true;
    };
    Counter counters_[3]{};
    uint8_t divider_ = 0;
    static uint32_t modulus(const Counter& c) { return c.bcd ? 10000u : 65536u; }
    static uint32_t decode(uint16_t word, bool bcd) {
        if (!word) return bcd ? 10000u : 65536u;
        if (!bcd) return word;
        // Only valid packed BCD counts are specified by the 8253.
        const unsigned n = (word & 15) + 10u * ((word >> 4) & 15)
            + 100u * ((word >> 8) & 15) + 1000u * (word >> 12);
        return n > 10000u ? 10000u : n;
    }
    static uint16_t countWord(const Counter& c) {
        uint32_t n = c.count;
        if (c.mode == 3) n &= ~1u; // mode 3 readback is even
        if (!c.bcd) return uint16_t(n);
        if (n == 10000) return 0;
        uint16_t word = 0;
        for (unsigned i = 0; i < 16; i += 4) {
            word |= uint16_t((n % 10) << i); n /= 10;
        }
        return word;
    }
    static uint32_t periodicCount(const Counter& c) {
        // Counts of 1 in modes 2/3 are outside normal specified operation.
        return (c.mode == 2 || c.mode == 3) && c.reload < 2 ? 2 : c.reload;
    }
    static void decrement(Counter& c, unsigned by) {
        c.count = c.count >= by ? c.count - by : modulus(c) + c.count - by;
    }
    void setOut(unsigned n, bool high) {
        auto& c = counters_[n];
        if (c.out == high) return;
        c.out = high;
        if (!high && n < 2) clock(n + 1);
    }
};
}
