// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>

namespace mz2000 {
// CPU section v1: fixed size, explicit little-endian fields, no host ABI.
// Backend IDs also identify the pinned execution engines, not just the ISA.
struct CpuState {
    static constexpr unsigned HeaderSize=16, PayloadSize=80, Size=HeaderSize+PayloadSize;
    static constexpr uint32_t Jls=1, Chips=2;
    enum class Result { Ok, Invalid, WrongBackend };
    static uint16_t get16(const uint8_t* p) { return uint16_t(p[0]|(unsigned(p[1])<<8)); }
    static uint32_t get32(const uint8_t* p) { return uint32_t(get16(p))|(uint32_t(get16(p+2))<<16); }
    static uint64_t get64(const uint8_t* p) { return uint64_t(get32(p))|(uint64_t(get32(p+4))<<32); }
    static void put16(uint8_t* p,uint16_t v) { p[0]=uint8_t(v); p[1]=uint8_t(v>>8); }
    static void put32(uint8_t* p,uint32_t v) { put16(p,uint16_t(v)); put16(p+2,uint16_t(v>>16)); }
    static void put64(uint8_t* p,uint64_t v) { put32(p,uint32_t(v)); put32(p+4,uint32_t(v>>32)); }
    static uint32_t crc(const uint8_t* p,unsigned n) {
        uint32_t c=~uint32_t(0);
        while(n--) { c^=*p++; for(unsigned b=0;b<8;++b) c=(c>>1)^((c&1)?0xedb88320u:0); }
        return ~c;
    }
    static bool zero(const uint8_t* p,unsigned n) { while(n--) if(*p++) return false; return true; }
    static void seal(uint8_t* data,uint32_t backend) {
        std::memcpy(data,"MZCPU01",8); put32(data+8,backend);
        put32(data+12,crc(data+HeaderSize,PayloadSize));
    }
    static Result validate(const uint8_t* data,unsigned size,uint32_t backend) {
        if(!data || size!=Size || std::memcmp(data,"MZCPU01",8) ||
            get32(data+12)!=crc(data+HeaderSize,PayloadSize)) return Result::Invalid;
        const uint32_t id=get32(data+8);
        if(id!=Jls && id!=Chips) return Result::Invalid;
        return id==backend?Result::Ok:Result::WrongBackend;
    }
};
}
