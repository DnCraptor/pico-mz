// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Tape.h"
#include <cstring>

namespace mz2000 {
// TAPE v1: paused transport state, not the external cassette data.
// A mounted image must match; an empty deck may ignore a saved cassette.
// No transport, write, truncate, sync or guest port side effects on rejection.
class TapeState {
public:
    static constexpr unsigned Size=48;
    enum class Result { Ok, Invalid, WrongMedia, Busy, Unsupported, IoError };
    static Result save(const Tape& t,uint8_t* data,unsigned size) {
        if (!data || size!=Size) return Result::Invalid;
        const auto ready=eligible(t);
        if (ready!=Result::Ok) return ready;
        uint32_t media;
        if (!fingerprint(t,media)) return Result::IoError;
        uint8_t p[Size]{};
        std::memcpy(p,"MZTAPE1",8);
        put32(p+12,t.imageSize_); put32(p+16,media); put32(p+20,t.count_);
        put32(p+24,t.record_); put32(p+28,t.index_); put32(p+32,t.offset_);
        p[36]=uint8_t(t.seg_); p[37]=uint8_t(t.mode_); p[38]=t.lines_;
        p[39]=uint8_t(unsigned(t.inserted_)|unsigned(t.writable())<<1|
            unsigned(t.recArmed_)<<2|unsigned(t.wdata_)<<3);
        p[40]=t.apssPending_; p[41]=uint8_t(t.recordResult_);
        put32(p+8,crc(p+12,Size-12));
        std::memcpy(data,p,Size);
        return Result::Ok;
    }
    // For outer snapshot preflight. No changes to transport or caches.
    static Result validate(const Tape& t,const uint8_t* data,unsigned size) {
        Position pos{};
        return prepare(t,data,size,pos);
    }
    static Result restore(Tape& t,const uint8_t* data,unsigned size) {
        Position pos{};
        const auto result=prepare(t,data,size,pos);
        if (result!=Result::Ok) return result;
        if (pos.missing) {
            // The cassette is absent. Keep the deck stopped and empty, but
            // restore the guest PPI output levels without replaying edges.
            t.rewind();
            t.lines_=data[38]; t.recArmed_=(data[39]&4)!=0;
            t.wdata_=(data[39]&8)!=0;
            t.recordResult_=TapeRecorder::Result::Idle; t.cacheLen_=0;
            return Result::Ok;
        }
        // No fallible I/O after validation. Rebuild the derived pulse state
        // from the same index; invalidate the old cached file sector.
        if (t.count_) t.loadRecord(pos.record);
        else t.record_=0;
        t.seg_=pos.segment; t.index_=pos.index; t.offset_=pos.offset;
        t.high_=pos.high; t.duration_=pos.duration; t.cacheLen_=0;
        t.mode_=Tape::Mode(data[37]); t.lines_=data[38];
        t.recArmed_=(data[39]&4)!=0; t.wdata_=(data[39]&8)!=0;
        t.apssPending_=data[40]; t.recordResult_=TapeRecorder::Result(data[41]);
        return Result::Ok;
    }
private:
    struct Position {
        unsigned record,segment,index,offset;
        unsigned high=667,duration=1327;
        bool missing=false;
    };
    static uint32_t get32(const uint8_t* p) {
        return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
    }
    static void put32(uint8_t* p,uint32_t v) {
        for(unsigned i=0;i<4;++i) p[i]=uint8_t(v>>(8*i));
    }
    static uint32_t updateCrc(uint32_t c,const uint8_t* p,unsigned n) {
        // Reflected IEEE CRC32, two nibble lookups per byte. Only used in
        // the paused snapshot path; even a large cassette uses 512 B scratch.
        static constexpr uint32_t lut[16]={
            0x00000000u,0x1db71064u,0x3b6e20c8u,0x26d930acu,
            0x76dc4190u,0x6b6b51f4u,0x4db26158u,0x5005713cu,
            0xedb88320u,0xf00f9344u,0xd6d6a3e8u,0xcb61b38cu,
            0x9b64c2b0u,0x86d3d2d4u,0xa00ae278u,0xbdbdf21cu};
        while(n--) { c^=*p++; c=(c>>4)^lut[c&15]; c=(c>>4)^lut[c&15]; }
        return c;
    }
    static uint32_t crc(const uint8_t* p,unsigned n) { return ~updateCrc(~uint32_t(0),p,n); }
    static bool fingerprint(const Tape& t,uint32_t& value) {
        uint8_t buf[512]; uint32_t c=~uint32_t(0);
        for(uint32_t p=0;p<t.imageSize_;) {
            unsigned n=t.imageSize_-p; if(n>sizeof buf) n=sizeof buf;
            if(!t.readAt(p,buf,n)) return false;
            c=updateCrc(c,buf,n); p+=n;
        }
        value=~c; return true;
    }
    static Result eligible(const Tape& t) {
        if(t.recording_) return Result::Busy;
        if(t.ioFault_) return Result::IoError;
        // Legacy RAM recording is only a host-test API now. Its bytes are
        // not a persistent mounted file, and must not be silently lost.
        if(t.writableImage_ || t.dirty_) return Result::Unsupported;
        return Result::Ok;
    }
    static Result prepare(const Tape& t,const uint8_t* p,unsigned size,Position& pos) {
        if(!p || size!=Size || std::memcmp(p,"MZTAPE1",8) ||
            get32(p+8)!=crc(p+12,Size-12)) return Result::Invalid;
        for(unsigned i=42;i<Size;++i) if(p[i]) return Result::Invalid;
        const unsigned flags=p[39], mode=p[37];
        if(flags>15 || mode>uint8_t(Tape::Mode::SearchRewind) || p[40]>3 ||
            p[41]>uint8_t(TapeRecorder::Result::IoError) ||
            p[41]==uint8_t(TapeRecorder::Result::Active)) return Result::Invalid;
        const auto ready=eligible(t);
        if(ready!=Result::Ok) return ready;
        pos.missing=(flags&1) && !t.inserted_;
        const unsigned count=get32(p+20);
        if(!pos.missing && (bool(flags&1)!=t.inserted_ || bool(flags&2)!=t.writable() ||
            get32(p+12)!=t.imageSize_ || count!=t.count_)) return Result::WrongMedia;
        // Validate the saved metadata even without the original cassette.
        if(count>Tape::MaxRecords || uint64_t(count)*(Tape::HeaderSize+1)>get32(p+12) ||
            uint64_t(count)*(Tape::HeaderSize+65535u)<get32(p+12)) return Result::Invalid;
        pos.record=get32(p+24); pos.segment=p[36]; pos.index=get32(p+28); pos.offset=get32(p+32);
        if(pos.segment>Tape::End || (count ? pos.record>=count : pos.record!=0))
            return Result::Invalid;
        if(pos.segment==Tape::End) {
            if(pos.index || pos.offset || (count && pos.record!=count-1) ||
                (mode!=uint8_t(Tape::Mode::Stop) &&
                 (!count || (mode!=uint8_t(Tape::Mode::Rewind) && mode!=uint8_t(Tape::Mode::SearchRewind)))))
                return Result::Invalid;
        } else {
            if(!count || (pos.segment==Tape::DataSegments && pos.record+1==count))
                return Result::Invalid;
            if(pos.missing) {
                // The exact body length/bit is unavailable. Check the
                // format's maximum pulse bounds; never index an absent image.
                Tape::Segment bounds[Tape::End];
                Tape::buildSegments(Tape::Record{0,0,0,65535},bounds);
                if(pos.index>=bounds[pos.segment].pulses ||
                    pos.offset>=(pos.segment==Tape::DataSegments?Tape::GapTicks:2662u))
                    return Result::Invalid;
                return Result::Ok;
            }
            Tape::Segment segments[Tape::End];
            Tape::buildSegments(t.records_[pos.record],segments);
            const auto& s=segments[pos.segment];
            if(pos.index>=s.pulses) return Result::Invalid;
            if(pos.segment==Tape::DataSegments) { pos.high=0; pos.duration=Tape::GapTicks; }
            else {
                bool bit=s.bit;
                if(s.data!=UINT32_MAX) {
                    const unsigned byte=pos.index/9,b=pos.index%9;
                    if(!b) bit=true;
                    else {
                        uint8_t v;
                        if(byte<s.bytes) {
                            if(!t.readAt(s.data+byte,&v,1)) return Result::IoError;
                        } else v=uint8_t(byte==s.bytes?s.sum>>8:s.sum);
                        bit=((v>>(8-b))&1)!=0;
                    }
                }
                pos.high=bit?1332:667; pos.duration=bit?2662:1327;
            }
            if(pos.offset>=pos.duration) return Result::Invalid;
        }
        if(pos.missing) return Result::Ok;
        uint32_t media;
        if(!fingerprint(t,media)) return Result::IoError;
        return media==get32(p+16)?Result::Ok:Result::WrongMedia;
    }
};
}
