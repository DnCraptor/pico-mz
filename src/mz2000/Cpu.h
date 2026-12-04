// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Machine.h"
#include "z80.h" // floooh/chips, see tests/mz2000/CMakeLists.txt

namespace mz2000 {
class Cpu {
public:
    explicit Cpu(Machine& machine) : machine_(machine) { reset(); }
    void reset();
    void run(unsigned ticks);
private:
    void tick();
    Machine& machine_;
    z80_t cpu_{};
    uint64_t pins_ = 0;
    bool stalled_ = false;
};
}
