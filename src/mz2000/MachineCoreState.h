// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Machine.h"
#include <cstring>

namespace mz2000 {
// Versioned CORE section of a future save state. Not a complete machine
// snapshot: CPU, cassette, FDC and external media must be restored separately.
// Only call with CPU/peripherals paused. No host pointers or ABI padding on
// disk, no extra RAM/VRAM-sized buffer, no I/O in the emulation hot path.
class MachineCoreState {
public:
    using Reader = bool (*)(void*, uint32_t, uint8_t*, unsigned);
    using Writer = bool (*)(void*, uint32_t, const uint8_t*, unsigned);
    enum class Result { Ok, Invalid, WrongRom, IoError, Partial };
    static constexpr unsigned HeaderSize=32, ControlSize=96;
    static constexpr unsigned PayloadSize=ControlSize+65536+3*Machine::PlaneSize+2048;
    static constexpr unsigned Size=HeaderSize+PayloadSize;

    // Writer must accept exact random-access writes; the outer container
    // owns file creation/sync/rename. Invalidate the header until complete.
    static Result save(const Machine& m, Writer write, void* ctx) {
        if (!write) return Result::IoError;
        uint8_t h[HeaderSize]{}, control[ControlSize]{};
        encode(m,control);
        if (!write(ctx,0,h,sizeof h)) return Result::IoError;
        uint32_t pos=HeaderSize, crc=~uint32_t(0);
        auto emit=[&](const uint8_t* data,unsigned n) {
            while(n) {
                const unsigned k=n>512?512:n;
                if(!write(ctx,pos,data,k)) return false;
                crc=updateCrc(crc,data,k); pos+=k; data+=k; n-=k;
            }
            return true;
        };
        if (!emit(control,sizeof control) || !emit(m.ram_,sizeof m.ram_) ||
            !emit(m.gram_[0],Machine::PlaneSize) || !emit(m.gram_[1],Machine::PlaneSize) ||
            !emit(m.gram_[2],Machine::PlaneSize) || !emit(m.text_,sizeof m.text_)) return Result::IoError;
        std::memcpy(h,"MZCORE1",8); put32(h+8,1); put32(h+12,PayloadSize);
        put32(h+16,romCrc(m.ipl_)); put32(h+20,romCrc(m.font_));
        put32(h+24,romFlags(m)); put32(h+28,~crc);
        return write(ctx,0,h,sizeof h)?Result::Ok:Result::IoError;
    }

    // Validate the entire section before changing anything. Reader must
    // expose the same immutable bytes on both passes. A second-pass I/O
    // failure is explicitly Partial: caller MUST NOT resume the guest.
    // No implicit resets, port writes, media changes or CPU start here.
    static Result restore(Machine& m, Reader read, void* ctx, uint32_t size) {
        return load(m,read,ctx,size,true);
    }
    static Result validate(Machine& m, Reader read, void* ctx, uint32_t size) {
        return load(m,read,ctx,size,false);
    }
private:
    static Result load(Machine& m, Reader read, void* ctx, uint32_t size, bool apply) {
        uint8_t h[HeaderSize], control[ControlSize], buf[512];
        if (size!=Size) return Result::Invalid;
        if (!read || !read(ctx,0,h,sizeof h)) return Result::IoError;
        if (std::memcmp(h,"MZCORE1",8) || get32(h+8)!=1 || get32(h+12)!=PayloadSize ||
            get32(h+24)>3) return Result::Invalid;
        if (get32(h+24)!=romFlags(m) || get32(h+16)!=romCrc(m.ipl_) ||
            get32(h+20)!=romCrc(m.font_)) return Result::WrongRom;
        if (!read(ctx,HeaderSize,control,sizeof control)) return Result::IoError;
        if (!valid(control)) return Result::Invalid;
        const uint32_t start=HeaderSize+ControlSize;
        const uint32_t initial=updateCrc(~uint32_t(0),control,sizeof control);
        uint32_t crc=initial;
        for(uint32_t p=start;p<Size;) {
            const unsigned n=Size-p>sizeof buf?sizeof buf:Size-p;
            if (!read(ctx,p,buf,n)) return Result::IoError;
            crc=updateCrc(crc,buf,n); p+=n;
        }
        if (~crc!=get32(h+28)) return Result::Invalid;
        if (!apply) return Result::Ok;
        crc=initial; uint32_t pos=start;
        auto receive=[&](uint8_t* data,unsigned n) {
            while(n) {
                const unsigned k=n>sizeof buf?sizeof buf:n;
                if (!read(ctx,pos,buf,k)) return false;
                crc=updateCrc(crc,buf,k);
                std::memcpy(data,buf,k); pos+=k; data+=k; n-=k;
            }
            return true;
        };
        if (!receive(m.ram_,sizeof m.ram_) || !receive(m.gram_[0],Machine::PlaneSize) ||
            !receive(m.gram_[1],Machine::PlaneSize) || !receive(m.gram_[2],Machine::PlaneSize) ||
            !receive(m.text_,sizeof m.text_) || ~crc!=get32(h+28)) return Result::Partial;
        decode(m,control);
        // Host key state and dirty flags are derived, not persistent.
        m.releaseKeys(); m.invalidateVideo();
        return Result::Ok;
    }
private:
    static_assert(Machine::PlaneSize==16384,"CORE v1 geometry");
    static uint16_t get16(const uint8_t* p) { return uint16_t(p[0]|(unsigned(p[1])<<8)); }
    static uint32_t get32(const uint8_t* p) { return uint32_t(get16(p))|(uint32_t(get16(p+2))<<16); }
    static void put16(uint8_t* p,uint16_t v) { p[0]=uint8_t(v); p[1]=uint8_t(v>>8); }
    static void put32(uint8_t* p,uint32_t v) { put16(p,uint16_t(v)); put16(p+2,uint16_t(v>>16)); }
    static uint32_t updateCrc(uint32_t crc,const uint8_t* p,unsigned n) {
        while(n--) { crc^=*p++; for(unsigned b=0;b<8;++b) crc=(crc>>1)^((crc&1)?0xedb88320u:0); }
        return crc;
    }
    static uint32_t romCrc(const uint8_t* p) { return p?~updateCrc(~uint32_t(0),p,Machine::RomSize):0; }
    static uint32_t romFlags(const Machine& m) { return (m.ipl_?1u:0u)|(m.font_?2u:0u); }
    static void encode(const Machine& m,uint8_t* p) {
        p[0]=m.pa_; p[1]=m.pc_; p[2]=m.e8_; p[3]=m.f4_; p[4]=m.f5_; p[5]=m.f6_; p[6]=m.f7_;
        p[7]=uint8_t(unsigned(m.iplMode_)|unsigned(m.tapeMonitor_)<<1);
        p[8]=uint8_t(m.reset_); put32(p+12,m.phase_); put32(p+16,m.bstTicks_);
        for(unsigned i=0;i<3;++i) {
            const auto& c=m.pit_.counters_[i]; uint8_t* q=p+20+20*i;
            put32(q,c.reload); put32(q+4,c.count); put32(q+8,c.half); put16(q+12,c.latch);
            q[14]=c.access; q[15]=c.mode; q[16]=c.pendingLow; q[17]=uint8_t(c.state);
            q[18]=uint8_t(unsigned(c.bcd)|unsigned(c.out)<<1|unsigned(c.gate)<<2|
                unsigned(c.valid)<<3|unsigned(c.latched)<<4|unsigned(c.readLow)<<5|unsigned(c.writeLow)<<6);
        }
        p[80]=m.pit_.divider_;
        put32(p+84,m.beeper_.phase_); put32(p+88,m.beeper_.area_); put32(p+92,uint32_t(m.beeper_.dc_));
    }
    static bool valid(const uint8_t* p) {
        if (p[7]>3 || p[8]>uint8_t(Machine::Reset::Ipl) || p[9] || p[10] || p[11] ||
            get32(p+12)>=Machine::FrameTicks || get32(p+16)>Machine::CpuHz/100 ||
            p[80]>=128 || p[81] || p[82] || p[83]) return false;
        for(unsigned i=0;i<3;++i) {
            const uint8_t* q=p+20+20*i;
            // count/half may retain the old mode's values after a control
            // write; validate against global bounds, not the new modulus.
            if (get32(q)>65536u || get32(q+4)>65536u || get32(q+8)>32768u ||
                q[14]<1 || q[14]>3 || q[15]>5 || q[17]>uint8_t(Pit8253::State::Done) ||
                q[18]>127 || q[19]) return false;
            if (q[15]==3 && q[17]==uint8_t(Pit8253::State::Run) && !get32(q+8)) return false;
            if ((q[18]&8) && !get32(q)) return false;
        }
        const uint32_t phase=get32(p+84);
        return phase<250 && get32(p+88)<=phase*60u && get32(p+92)<=15000u*256u;
    }
    static void decode(Machine& m,const uint8_t* p) {
        m.pa_=p[0]; m.pc_=p[1]; m.e8_=p[2]; m.f4_=p[3]; m.f5_=p[4]; m.f6_=p[5]; m.f7_=p[6];
        m.iplMode_=p[7]&1; m.tapeMonitor_=p[7]&2; m.reset_=Machine::Reset(p[8]);
        m.phase_=get32(p+12); m.bstTicks_=get32(p+16);
        for(unsigned i=0;i<3;++i) {
            auto& c=m.pit_.counters_[i]; const uint8_t* q=p+20+20*i;
            c.reload=get32(q); c.count=get32(q+4); c.half=get32(q+8); c.latch=get16(q+12);
            c.access=q[14]; c.mode=q[15]; c.pendingLow=q[16]; c.state=Pit8253::State(q[17]);
            c.bcd=q[18]&1; c.out=q[18]&2; c.gate=q[18]&4; c.valid=q[18]&8;
            c.latched=q[18]&16; c.readLow=q[18]&32; c.writeLow=q[18]&64;
        }
        m.pit_.divider_=p[80];
        m.beeper_.phase_=get32(p+84); m.beeper_.area_=get32(p+88); m.beeper_.dc_=int32_t(get32(p+92));
    }
};
}
