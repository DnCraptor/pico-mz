// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Machine.h"
#include "CpuState.h"
#ifndef MZ_Z80_JLS
#include "z80.h" // floooh/chips reference backend
#endif

namespace mz2000 {
class Cpu {
public:
    explicit Cpu(Machine& machine) : machine_(machine) { reset(); }
    void reset();
    void start(uint16_t pc, uint16_t sp);
    void run(unsigned ticks);
    // Only between run() calls, with the machine paused. Does not change
    // RAM, devices or the pending machine reset. Failed restore is inert.
    bool saveState(uint8_t* data, unsigned size) const;
    static CpuState::Result validateState(const uint8_t* data, unsigned size);
    CpuState::Result restoreState(const uint8_t* data, unsigned size);
private:
    Machine& machine_;
#ifdef MZ_Z80_JLS
    // An instruction may finish beyond the caller's slice. Carry the excess
    // forward instead of adding it to every scanline/frame.
    unsigned debt_ = 0;
#else
    void tick();
    z80_t cpu_{};
    uint64_t pins_ = 0;
    bool stalled_ = false;
#endif
};
}
