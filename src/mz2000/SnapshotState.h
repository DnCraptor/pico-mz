// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CpuState.h"

namespace mz2000 {
// The codecs own the section layouts. This container owns their offsets,
// preflight ordering and the no-resume contract on partial restoration.
// All callbacks must be exact, positional and stable for the entire load.
template<class Core, class TapeCodec, class FdcCodec> class SnapshotState {
public:
    using Reader=bool (*)(void*,uint32_t,uint8_t*,unsigned);
    using Writer=bool (*)(void*,uint32_t,const uint8_t*,unsigned);
    enum class Result { Ok, Invalid, WrongRom, WrongBackend, WrongMedia,
        Busy, Unsupported, IoError, Partial };
    static constexpr unsigned HeaderSize=32, CoreOffset=HeaderSize,
        CpuOffset=CoreOffset+Core::Size, TapeOffset=CpuOffset+CpuState::Size,
        FdcOffset=TapeOffset+TapeCodec::Size, Size=FdcOffset+FdcCodec::Size;

    template<class Machine> static Result ready(Machine& m) {
        if(m.tape().ioFault()) return Result::IoError;
        const auto f=fdcResult(FdcCodec::ready(m.fdc()));
        if(f!=Result::Ok && f!=Result::Busy) return f;
        return m.tape().recording()?Result::Busy:f;
    }
    template<class Machine,class Cpu> static Result save(Machine& m,Cpu& cpu,Writer write,void* ctx) {
        if(!write) return Result::IoError;
        auto r=ready(m);
        if(r!=Result::Ok) return r;
        uint8_t h[HeaderSize]{}, c[CpuState::Size], t[TapeCodec::Size], f[FdcCodec::Size];
        if(!cpu.saveState(c,sizeof c)) return Result::Invalid;
        r=cpuResult(cpu.validateState(c,sizeof c)); if(r!=Result::Ok) return r;
        r=tapeResult(TapeCodec::save(m.tape(),t,sizeof t)); if(r!=Result::Ok) return r;
        r=fdcResult(FdcCodec::save(m.fdc(),f,sizeof f)); if(r!=Result::Ok) return r;
        if(!write(ctx,0,h,sizeof h)) return Result::IoError;
        Window w{nullptr,write,ctx};
        r=coreResult(Core::save(m,writeCore,&w)); if(r!=Result::Ok) return r;
        if(!write(ctx,CpuOffset,c,sizeof c) || !write(ctx,TapeOffset,t,sizeof t) ||
           !write(ctx,FdcOffset,f,sizeof f)) return Result::IoError;
        header(h);
        return write(ctx,0,h,sizeof h)?Result::Ok:Result::IoError;
    }
    template<class Machine,class Cpu> static Result restore(Machine& m,Cpu& cpu,Reader read,void* ctx,uint32_t size) {
        if(size!=Size) return Result::Invalid;
        if(!read) return Result::IoError;
        auto r=ready(m); if(r!=Result::Ok) return r;
        uint8_t h[HeaderSize], expected[HeaderSize], c[CpuState::Size], t[TapeCodec::Size], f[FdcCodec::Size];
        if(!read(ctx,0,h,sizeof h)) return Result::IoError;
        header(expected);
        if(std::memcmp(h,expected,sizeof h)) return Result::Invalid;
        if(!read(ctx,CpuOffset,c,sizeof c) || !read(ctx,TapeOffset,t,sizeof t) ||
           !read(ctx,FdcOffset,f,sizeof f)) return Result::IoError;
        r=cpuResult(cpu.validateState(c,sizeof c)); if(r!=Result::Ok) return r;
        r=tapeResult(TapeCodec::validate(m.tape(),t,sizeof t)); if(r!=Result::Ok) return r;
        r=fdcResult(FdcCodec::validate(m.fdc(),f,sizeof f)); if(r!=Result::Ok) return r;
        Window w{read,nullptr,ctx};
        r=coreResult(Core::validate(m,readCore,&w,Core::Size)); if(r!=Result::Ok) return r;
        // No component has been changed before this point. CORE has its own
        // immutable-reader and second-pass CRC checks. Once CORE is applied,
        // any later error is Partial, even if that component was unchanged.
        r=coreResult(Core::restore(m,readCore,&w,Core::Size)); if(r!=Result::Ok) return r;
        if(TapeCodec::restore(m.tape(),t,sizeof t)!=TapeCodec::Result::Ok ||
           FdcCodec::restore(m.fdc(),f,sizeof f)!=FdcCodec::Result::Ok ||
           cpu.restoreState(c,sizeof c)!=CpuState::Result::Ok) return Result::Partial;
        return Result::Ok;
    }
private:
    struct Window { Reader read; Writer write; void* ctx; };
    static bool readCore(void* ctx,uint32_t offset,uint8_t* dst,unsigned n) {
        auto& w=*static_cast<Window*>(ctx);
        return offset<=Core::Size && n<=Core::Size-offset && w.read(w.ctx,CoreOffset+offset,dst,n);
    }
    static bool writeCore(void* ctx,uint32_t offset,const uint8_t* src,unsigned n) {
        auto& w=*static_cast<Window*>(ctx);
        return offset<=Core::Size && n<=Core::Size-offset && w.write(w.ctx,CoreOffset+offset,src,n);
    }
    static void header(uint8_t* h) {
        std::memcpy(h,"MZSTATE1",8);
        CpuState::put32(h+8,Core::Size); CpuState::put32(h+12,CpuState::Size);
        CpuState::put32(h+16,TapeCodec::Size); CpuState::put32(h+20,FdcCodec::Size);
        CpuState::put32(h+24,Size); CpuState::put32(h+28,CpuState::crc(h,28));
    }
    static Result cpuResult(CpuState::Result r) {
        using R=CpuState::Result;
        switch(r) { case R::Ok:return Result::Ok; case R::WrongBackend:return Result::WrongBackend;
        case R::Invalid:return Result::Invalid; } return Result::Invalid;
    }
    static Result coreResult(typename Core::Result r) {
        using R=typename Core::Result;
        switch(r) { case R::Ok:return Result::Ok; case R::Invalid:return Result::Invalid;
        case R::WrongRom:return Result::WrongRom; case R::IoError:return Result::IoError;
        case R::Partial:return Result::Partial; } return Result::Invalid;
    }
    static Result tapeResult(typename TapeCodec::Result r) {
        using R=typename TapeCodec::Result;
        switch(r) { case R::Ok:return Result::Ok; case R::Invalid:return Result::Invalid;
        case R::WrongMedia:return Result::WrongMedia; case R::Busy:return Result::Busy;
        case R::Unsupported:return Result::Unsupported; case R::IoError:return Result::IoError; }
        return Result::Invalid;
    }
    static Result fdcResult(typename FdcCodec::Result r) {
        using R=typename FdcCodec::Result;
        switch(r) { case R::Ok:return Result::Ok; case R::Invalid:return Result::Invalid;
        case R::WrongMedia:return Result::WrongMedia; case R::Busy:return Result::Busy;
        case R::IoError:return Result::IoError; } return Result::Invalid;
    }
};
}
