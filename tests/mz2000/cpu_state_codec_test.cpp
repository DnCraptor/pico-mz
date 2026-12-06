// SPDX-License-Identifier: GPL-3.0-or-later
#include "CpuState.h"
#include <cstdio>
#include <cstdlib>
using mz2000::CpuState;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
int main() {
    uint8_t data[CpuState::Size]{};
    auto* p=data+CpuState::HeaderSize;
    CpuState::put16(p,0x1234);
    CpuState::put32(p+2,0x89abcdef);
    CpuState::put64(p+6,0xfedcba9876543210ULL);
    CHECK(p[0]==0x34 && p[1]==0x12 && p[2]==0xef && p[5]==0x89 && p[6]==0x10 && p[13]==0xfe);
    CHECK(CpuState::get16(p)==0x1234 && CpuState::get32(p+2)==0x89abcdef && CpuState::get64(p+6)==0xfedcba9876543210ULL);
    CHECK(CpuState::crc(reinterpret_cast<const uint8_t*>("123456789"),9)==0xcbf43926u);
    CpuState::seal(data,CpuState::Jls);
    CHECK(CpuState::validate(data,sizeof data,CpuState::Jls)==CpuState::Result::Ok);
    CHECK(CpuState::validate(data,sizeof data,CpuState::Chips)==CpuState::Result::WrongBackend);
    CHECK(CpuState::validate(data,sizeof data-1,CpuState::Jls)==CpuState::Result::Invalid);
    CHECK(CpuState::validate(nullptr,sizeof data,CpuState::Jls)==CpuState::Result::Invalid);
    data[0]^=1; CHECK(CpuState::validate(data,sizeof data,CpuState::Jls)==CpuState::Result::Invalid); data[0]^=1;
    p[79]^=1; CHECK(CpuState::validate(data,sizeof data,CpuState::Jls)==CpuState::Result::Invalid); p[79]^=1;
    CpuState::seal(data,99); CHECK(CpuState::validate(data,sizeof data,CpuState::Jls)==CpuState::Result::Invalid);
    CHECK(CpuState::zero(p+14,66) && !CpuState::zero(p,80));
    std::puts("CPU state codec passed");
}
