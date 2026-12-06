// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mz2000 {
// Slots are ordinary MZS files. A per-slot temporary and backup file
// preserve the publication/recovery contract of the original single slot.
struct QuickStatePaths {
    static constexpr unsigned Count=8;
    char current[sizeof "0:/mz/state_1.mzs"]="0:/mz/state_1.mzs";
    char previous[sizeof "0:/mz/state_1.bak"]="0:/mz/state_1.bak";
    char temp[sizeof "0:/mz/state_1.tmp"]="0:/mz/state_1.tmp";
    bool select(unsigned slot) {
        if(!slot || slot>Count) return false;
        current[12]=previous[12]=temp[12]=char('0'+slot);
        return true;
    }
};

// Track physical F-key edges even outside emulation and during modal UI.
// Changing modifiers while holding F1..F8 cannot repeat a disk operation.
class QuickStateKeys {
public:
    struct Event { unsigned slot=0; bool load=false, consume=false; };
    Event update(uint8_t keys,bool ctrl,bool alt,bool shift,bool gui) {
        const unsigned edges=keys & ~old_;
        old_=keys;
        if(ctrl==alt || shift || gui || !keys) return {};
        Event e{0,alt,true};
        for(unsigned i=0;i<QuickStatePaths::Count;++i)
            if(edges & (1u<<i)) { e.slot=i+1; break; }
        return e;
    }
private:
    uint8_t old_=0;
};
}
