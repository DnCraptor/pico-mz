// SPDX-License-Identifier: GPL-3.0-or-later
#include "SnapshotState.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using mz2000::CpuState;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
// Test container orchestration independently of a pinned Z80 dependency.
// Real section codecs retain their dedicated tests; these doubles inject
// deterministic failures before and after the first mutation.
struct Device { uint8_t value=0; bool busy=false, fault=false, lateFail=false; };
struct Machine {
    Device t,f; uint8_t ram=0;
    struct Tape : Device { bool recording() const { return busy; } bool ioFault() const { return fault; } } tapeDevice;
    Tape& tape() { return tapeDevice; } Device& fdc() { return f; }
};
struct Cpu {
    uint8_t value=0; uint32_t backend=CpuState::Jls;
    bool saveState(uint8_t* p,unsigned n) const {
        if(n!=CpuState::Size) return false;
        std::memset(p,0,n); p[16]=value; CpuState::seal(p,backend); return true;
    }
    CpuState::Result validateState(const uint8_t* p,unsigned n) const { return CpuState::validate(p,n,backend); }
    CpuState::Result restoreState(const uint8_t* p,unsigned n) {
        const auto r=validateState(p,n); if(r==CpuState::Result::Ok) value=p[16]; return r;
    }
};
struct Core {
    static constexpr unsigned Size=513;
    enum class Result { Ok,Invalid,WrongRom,IoError,Partial };
    using Reader=bool (*)(void*,uint32_t,uint8_t*,unsigned);
    using Writer=bool (*)(void*,uint32_t,const uint8_t*,unsigned);
    static Result save(const Machine& m,Writer w,void* c) {
        uint8_t p[Size]{}; p[0]=m.ram; p[1]=uint8_t(~m.ram);
        return w(c,0,p,Size)?Result::Ok:Result::IoError;
    }
    static Result validate(Machine&,Reader r,void* c,uint32_t n) {
        uint8_t p[Size]; if(n!=Size) return Result::Invalid;
        if(!r(c,0,p,Size)) return Result::IoError;
        return p[1]==uint8_t(~p[0])?Result::Ok:Result::Invalid;
    }
    static Result restore(Machine& m,Reader r,void* c,uint32_t n) {
        const auto s=validate(m,r,c,n); if(s!=Result::Ok) return s;
        uint8_t p[Size]; m.ram=0; // simulate the second pass having begun
        if(!r(c,0,p,Size)) return Result::Partial;
        m.ram=p[0]; return Result::Ok;
    }
};
struct TapeCodec {
    static constexpr unsigned Size=48;
    enum class Result { Ok,Invalid,WrongMedia,Busy,Unsupported,IoError };
    static Result save(const Device& d,uint8_t* p,unsigned n) {
        if(n!=Size) return Result::Invalid;
        std::memset(p,0,n); p[0]=d.value; p[1]=uint8_t(~d.value); return Result::Ok;
    }
    static Result validate(const Device& d,const uint8_t* p,unsigned n) {
        if(n!=Size || p[1]!=uint8_t(~p[0])) return Result::Invalid;
        return d.fault?Result::WrongMedia:Result::Ok;
    }
    static Result restore(Device& d,const uint8_t* p,unsigned n) {
        if(d.lateFail) return Result::IoError;
        const auto r=validate(d,p,n); if(r==Result::Ok) d.value=p[0]; return r;
    }
};
struct FdcCodec {
    static constexpr unsigned Size=80;
    enum class Result { Ok,Invalid,WrongMedia,Busy,IoError };
    static Result ready(const Device& d) { return d.fault?Result::IoError:d.busy?Result::Busy:Result::Ok; }
    static Result save(const Device& d,uint8_t* p,unsigned n) {
        if(n!=Size) return Result::Invalid;
        std::memset(p,0,n); p[0]=d.value; p[1]=uint8_t(~d.value); return Result::Ok;
    }
    static Result validate(const Device&,const uint8_t* p,unsigned n) {
        return n==Size && p[1]==uint8_t(~p[0])?Result::Ok:Result::WrongMedia;
    }
    static Result restore(Device& d,const uint8_t* p,unsigned n) {
        if(d.lateFail) return Result::IoError;
        const auto r=validate(d,p,n); if(r==Result::Ok) d.value=p[0]; return r;
    }
};
using S=mz2000::SnapshotState<Core,TapeCodec,FdcCodec>;
using R=S::Result;
struct File {
    std::vector<uint8_t> data=std::vector<uint8_t>(S::Size);
    unsigned writes=0, coreReads=0, failCoreRead=0, failWrite=0;
    static bool write(void* ctx,uint32_t p,const uint8_t* src,unsigned n) {
        auto& f=*static_cast<File*>(ctx);
        ++f.writes;
        if(f.writes==f.failWrite || p>f.data.size() || n>f.data.size()-p) return false;
        std::memcpy(f.data.data()+p,src,n); return true;
    }
    static bool read(void* ctx,uint32_t p,uint8_t* dst,unsigned n) {
        auto& f=*static_cast<File*>(ctx);
        if(p==S::CoreOffset && ++f.coreReads==f.failCoreRead) return false;
        if(p>f.data.size() || n>f.data.size()-p) return false;
        std::memcpy(dst,f.data.data()+p,n); return true;
    }
};
int main() {
    Machine m; Cpu c; File f;
    m.ram=1; c.value=2; m.tape().value=3; m.fdc().value=4;
    m.fdc().busy=true;
    CHECK(S::save(m,c,File::write,&f)==R::Busy && !f.writes);
    m.fdc().busy=false; m.tape().busy=true;
    CHECK(S::save(m,c,File::write,&f)==R::Busy && !f.writes);
    m.tape().busy=false; m.fdc().fault=true;
    CHECK(S::save(m,c,File::write,&f)==R::IoError && !f.writes);
    m.fdc().fault=false;
    CHECK(S::save(m,c,File::write,&f)==R::Ok);
    const auto good=f.data;
    auto mutate=[&](){ m.ram=11; c.value=12; m.tape().value=13; m.fdc().value=14; };
    auto unchanged=[&](){ return m.ram==11 && c.value==12 && m.tape().value==13 && m.fdc().value==14; };
    auto load=[&](){ f.coreReads=0; return S::restore(m,c,File::read,&f,S::Size); };
    mutate(); CHECK(load()==R::Ok && m.ram==1 && c.value==2 && m.tape().value==3 && m.fdc().value==4);
    mutate(); CHECK(S::restore(m,c,File::read,&f,S::Size-1)==R::Invalid && unchanged());
    for(unsigned offset:{0u,S::CoreOffset,S::CpuOffset,S::TapeOffset,S::FdcOffset}) {
        f.data=good; f.data[offset]^=1;
        CHECK(load()!=R::Ok && unchanged());
    }
    f.data=good; c.backend=CpuState::Chips; CHECK(load()==R::WrongBackend && unchanged()); c.backend=CpuState::Jls;
    m.fdc().busy=true; CHECK(load()==R::Busy && unchanged()); m.fdc().busy=false;
    f.failCoreRead=1; CHECK(load()==R::IoError && unchanged());
    f.failCoreRead=2; CHECK(load()==R::IoError && unchanged());
    f.failCoreRead=3; CHECK(load()==R::Partial && m.ram==0); f.failCoreRead=0;
    mutate(); m.fdc().lateFail=true; CHECK(load()==R::Partial && m.ram==1); m.fdc().lateFail=false;
    CHECK(load()==R::Ok && m.fdc().value==4);
    for(unsigned i=2;i<=6;++i) {
        f.data=good; f.writes=0; f.failWrite=i;
        CHECK(S::save(m,c,File::write,&f)==R::IoError);
        CHECK(load()==R::Invalid); // first write invalidated the outer header
    }
    std::puts("Snapshot ordering / busy / corruption / partial I/O: PASS");
}
