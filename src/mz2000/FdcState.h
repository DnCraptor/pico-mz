// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Fdc.h"

namespace mz2000 {
// FDC v1: command-boundary state only. Successful writer callbacks have
// already flushed the complete sector/track; a partial guest transfer cannot
// be flushed. The caller must stop the CPU at an idle FDC boundary.
class FdcState {
public:
    static constexpr unsigned Size=80;
    enum class Result { Ok, Invalid, WrongMedia, Busy, IoError };
    // Cheap preflight for the scheduler. No I/O, no guest-visible changes.
    static Result ready(const Fdc& f) {
        for(unsigned i=0;i<Fdc::DriveCount;++i)
            if(f.inserted(i) && f.disks_[i].writeFault_) return Result::IoError;
        if((f.status_ & Fdc::Busy) || f.transfer_ || f.writeHeader_ ||
            f.formatting_ || f.delay_ || f.searchTicks_) return Result::Busy;
        return Result::Ok;
    }
    static Result save(const Fdc& f,uint8_t* data,unsigned size) {
        if(!data || size!=Size) return Result::Invalid;
        const auto r=ready(f);
        if(r!=Result::Ok) return r;
        uint8_t p[Size]{};
        std::memcpy(p,"MZFDC001",8);
        for(unsigned i=0;i<Fdc::DriveCount;++i) {
            if(!f.inserted(i)) continue;
            const auto& d=f.disks_[i];
            uint8_t* m=p+12+i*12;
            uint32_t crc;
            if(!fingerprint(d,crc)) return Result::IoError;
            put32(m,d.fileSize_); put32(m+4,crc);
            m[8]=uint8_t(d.format_); m[9]=d.writable()?3:1;
        }
        std::memcpy(p+60,f.cylinder_,Fdc::DriveCount);
        p[64]=f.drive_; p[65]=f.side_; p[66]=f.track_; p[67]=f.sector_;
        p[68]=f.data_; p[69]=f.command_; p[70]=f.status_;
        p[71]=uint8_t(unsigned(f.type1_) | unsigned(f.motor_)<<1 |
            unsigned(f.singleDensity_)<<2 | unsigned(f.direction_>0)<<3);
        put32(p+72,f.rotation_); put32(p+76,f.addressIndex_);
        put32(p+8,crc32(p+12,Size-12));
        std::memcpy(data,p,Size);
        return Result::Ok;
    }
    // All I/O is read-only and positional. No changes to the controller or
    // shared cache, even on media mismatch or I/O error.
    static Result validate(const Fdc& f,const uint8_t* p,unsigned size) {
        if(!p || size!=Size || std::memcmp(p,"MZFDC001",8) ||
            get32(p+8)!=crc32(p+12,Size-12)) return Result::Invalid;
        if(p[64]>=Fdc::DriveCount || p[65]>1 || p[71]>15 ||
            (p[70] & (Fdc::Busy|Fdc::Drq)) || get32(p+72)>=Fdc::Revolution ||
            get32(p+76)>D88::CacheSize/16) return Result::Invalid;
        for(unsigned i=0;i<Fdc::DriveCount;++i) {
            if(p[60+i]>81) return Result::Invalid;
            const auto* m=p+12+i*12;
            if(m[9]!=0 && m[9]!=1 && m[9]!=3) return Result::Invalid;
            if(m[9]) {
                if(!get32(m) || m[8]>uint8_t(D88::Format::Dsk) || m[10] || m[11])
                    return Result::Invalid;
            } else for(unsigned j=0;j<12;++j) if(m[j]) return Result::Invalid;
        }
        const auto r=ready(f);
        if(r!=Result::Ok) return r;
        for(unsigned i=0;i<Fdc::DriveCount;++i) {
            const auto* m=p+12+i*12;
            // Missing saved media are optional. Never apply an image's
            // state to a different mounted disk or access mode.
            if(!f.inserted(i)) continue;
            if(!(m[9]&1)) return Result::WrongMedia;
            const auto& d=f.disks_[i];
            if(get32(m)!=d.fileSize_ || m[8]!=uint8_t(d.format_) ||
                bool(m[9]&2)!=d.writable()) return Result::WrongMedia;
            uint32_t crc;
            if(!fingerprint(d,crc)) return Result::IoError;
            if(crc!=get32(m+4)) return Result::WrongMedia;
        }
        return Result::Ok;
    }
    static Result restore(Fdc& f,const uint8_t* p,unsigned size) {
        const auto r=validate(f,p,size);
        if(r!=Result::Ok) return r;
        // No active transfer exists on either side of this boundary.
        // Nothing to write; discard only the derived track cache.
        f.clearTransfer(); f.cache_.invalidate();
        std::memcpy(f.cylinder_,p+60,Fdc::DriveCount);
        f.drive_=p[64]; f.side_=p[65]; f.track_=p[66]; f.sector_=p[67];
        f.data_=p[68]; f.command_=p[69]; f.status_=p[70];
        f.type1_=(p[71]&1)!=0; f.motor_=(p[71]&2)!=0;
        f.singleDensity_=(p[71]&4)!=0; f.direction_=(p[71]&8)?1:-1;
        f.rotation_=get32(p+72); f.addressIndex_=get32(p+76);
        for(unsigned i=0;i<Fdc::DriveCount;++i) {
            if(!(p[12+i*12+9]&1) || f.inserted(i)) continue;
            f.cylinder_[i]=0;
            if(i==f.drive_) {
                // The selected drive is empty. NOT READY is computed live;
                // do not retain a successful command or old media phase.
                f.status_=0; f.rotation_=0; f.addressIndex_=0;
            }
        }
        return Result::Ok;
    }
private:
    static uint32_t get32(const uint8_t* p) {
        return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
    }
    static void put32(uint8_t* p,uint32_t v) {
        for(unsigned i=0;i<4;++i) p[i]=uint8_t(v>>(8*i));
    }
    static uint32_t updateCrc(uint32_t c,const uint8_t* p,unsigned n) {
        static constexpr uint32_t lut[16]={
            0x00000000u,0x1db71064u,0x3b6e20c8u,0x26d930acu,
            0x76dc4190u,0x6b6b51f4u,0x4db26158u,0x5005713cu,
            0xedb88320u,0xf00f9344u,0xd6d6a3e8u,0xcb61b38cu,
            0x9b64c2b0u,0x86d3d2d4u,0xa00ae278u,0xbdbdf21cu};
        while(n--) { c^=*p++; c=(c>>4)^lut[c&15]; c=(c>>4)^lut[c&15]; }
        return c;
    }
    static uint32_t crc32(const uint8_t* p,unsigned n) { return ~updateCrc(~uint32_t(0),p,n); }
    static bool fingerprint(const D88& d,uint32_t& value) {
        uint8_t buf[512]; uint32_t c=~uint32_t(0);
        for(uint32_t p=0;p<d.fileSize_;) {
            unsigned n=d.fileSize_-p; if(n>sizeof buf) n=sizeof buf;
            if(!d.reader_(d.context_,p,buf,n)) return false;
            c=updateCrc(c,buf,n); p+=n;
        }
        value=~c; return true;
    }
};
}
