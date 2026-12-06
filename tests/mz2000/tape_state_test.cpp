// SPDX-License-Identifier: GPL-3.0-or-later
#include "TapeState.h"
#include "CpuState.h" // independent reference CRC implementation
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <array>
using namespace mz2000;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
using State=std::array<uint8_t,TapeState::Size>;
using Result=TapeState::Result;
static Tape a,b;
struct File {
    std::vector<uint8_t> data;
    bool fail=false;
    unsigned writes=0;
    static bool read(void* c,uint32_t p,uint8_t* d,unsigned n) {
        auto& f=*static_cast<File*>(c);
        if(f.fail || n>512 || p>f.data.size() || n>f.data.size()-p) return false;
        if(n) std::memcpy(d,f.data.data()+p,n);
        return true;
    }
    static bool append(void* c,uint32_t p,const uint8_t* d,unsigned n) {
        auto& f=*static_cast<File*>(c); ++f.writes;
        if(p!=f.data.size() || n>512) return false;
        f.data.insert(f.data.end(),d,d+n); return true;
    }
    static bool resize(void* c,uint32_t size) {
        auto& f=*static_cast<File*>(c); ++f.writes; f.data.resize(size); return true;
    }
    static bool sync(void* c) { ++static_cast<File*>(c)->writes; return true; }
};
static void record(File& f,unsigned n,uint8_t seed) {
    const auto p=f.data.size(); f.data.resize(p+128+n);
    f.data[p]=1; f.data[p+1]=seed; f.data[p+0x12]=uint8_t(n); f.data[p+0x13]=uint8_t(n>>8);
    for(unsigned i=0;i<n;++i) f.data[p+128+i]=uint8_t(i*37+seed);
}
static void mount(Tape& t,File& f,bool rw=false) {
    CHECK(t.insertFile(&f,File::read,f.data.size(),rw?File::append:nullptr,
        rw?File::resize:nullptr,rw?File::sync:nullptr)==Tape::Mount::Ok);
}
static void button(Tape& t,uint8_t bit) { t.controls(0xff,uint8_t(0xff&~bit)); t.controls(uint8_t(0xff&~bit),0xff); }
static State save(const Tape& t) {
    State s{}; CHECK(TapeState::save(t,s.data(),s.size())==Result::Ok); return s;
}
static Result restore(Tape& t,const State& s) { return TapeState::restore(t,s.data(),s.size()); }
static void reseal(State& s) { CpuState::put32(s.data()+8,CpuState::crc(s.data()+12,s.size()-12)); }
struct Span { unsigned n; bool high; bool operator==(const Span& s) const { return n==s.n && high==s.high; } };
static void equivalent(unsigned steps=2000) {
    const auto state=save(a); CHECK(restore(b,state)==Result::Ok); CHECK(save(b)==state);
    for(unsigned i=0;i<steps;++i) {
        CHECK(a.portB()==b.portB() && a.moving()==b.moving() && a.positionRecord()==b.positionRecord());
        std::vector<Span> x,y;
        const unsigned n=1+(i*271)%3001;
        a.advanceMonitored(n,[&](unsigned k,bool hi){x.push_back({k,hi});});
        b.advanceMonitored(n,[&](unsigned k,bool hi){y.push_back({k,hi});});
        CHECK(x==y);
    }
    CHECK(save(a)==save(b));
}
int main() {
    CHECK(restore(b,save(a))==Result::Ok);
    a.setPC(0x80); a.controls(0xff,0x7f); CHECK(restore(b,save(a))==Result::Ok); CHECK(save(a)==save(b));
    File f; record(f,2300,'A'); record(f,999,'B'); record(f,8,'C');
    mount(a,f,true); mount(b,f,true);
    const auto start=save(a); CHECK(CpuState::get32(start.data()+16)==CpuState::crc(f.data.data(),f.data.size()));
    button(a,4); a.advanceTicks(1327*10000+2662*40+1327*40+2662+2662+733); // header data bit
    equivalent();
    a.consumeFirstRecord(); button(a,4); a.advanceTicks(1234567); equivalent(); // inter-record gap
    CHECK(a.seek(Tape::Seek::End)==Tape::SeekResult::Ok); button(a,1); equivalent(); // REW from EOT
    CHECK(a.seek(Tape::Seek::End)==Tape::SeekResult::Ok);
    a.controls(0xff,0x7f); a.controls(0x7f,0xfe); // APSS preparation latched while REW is pressed
    CHECK(restore(b,save(a))==Result::Ok); a.controls(0xfe,0xff); b.controls(0xfe,0xff);
    CHECK(a.readData()==b.readData()); equivalent(); // search rewind
    CHECK(a.seek(Tape::Seek::Home)==Tape::SeekResult::Ok);
    a.controls(0xff,0x7f); a.controls(0x7f,0xfd); a.controls(0xfd,0xff); equivalent(); // search forward
    CHECK(a.seek(Tape::Seek::Home)==Tape::SeekResult::Ok);
    button(a,2); equivalent(); // ordinary FF, no RDATA or monitor audio
    CHECK(a.seek(Tape::Seek::Home)==Tape::SeekResult::Ok);
    button(a,4); a.advanceTicks(1000);
    a.controls(0xbf,0xbe); a.controls(0xbe,0xbf); // auto PLAY after REW
    equivalent(20); CHECK(a.playing() && b.playing());
    CHECK(a.seek(Tape::Seek::Home)==Tape::SeekResult::Ok);
    const auto good=save(a); const auto before=save(b);
    State bad=good; bad[28]^=1; CHECK(restore(b,bad)==Result::Invalid);
    bad=good; CpuState::put32(bad.data()+28,UINT32_MAX); reseal(bad); CHECK(restore(b,bad)==Result::Invalid);
    bad=good; CpuState::put32(bad.data()+32,1327); reseal(bad); CHECK(restore(b,bad)==Result::Invalid);
    bad=good; bad[37]=255; reseal(bad); CHECK(restore(b,bad)==Result::Invalid);
    CHECK(save(b)==before);
    // A missing cassette must not prevent restoring RAM/CPU. Preserve PPI
    // levels, but never recreate the saved motion or touch the original file.
    button(a,4); a.advanceTicks(1000); a.setPC(0x80);
    const auto playing=save(a);
    const unsigned writes=f.writes;
    b.eject();
    const auto emptyBefore=save(b);
    f.fail=true; // the ignored cassette is not readable
    CHECK(TapeState::validate(b,playing.data(),playing.size())==Result::Ok);
    CHECK(save(b)==emptyBefore);
    CHECK(restore(b,playing)==Result::Ok && !b.inserted() && !b.moving());
    CHECK(b.portB()==0x38 && !b.readData() && !b.monitorData() && f.writes==writes);
    const auto absent=save(b);
    CHECK(absent[36]==15 && absent[37]==0 && absent[38]==playing[38]);
    CHECK(!(absent[39]&3) && (absent[39]&12)==(playing[39]&12));
    bad=playing; bad[28]^=1; CHECK(restore(b,bad)==Result::Invalid);
    bad=playing; CpuState::put32(bad.data()+28,UINT32_MAX); reseal(bad);
    CHECK(restore(b,bad)==Result::Invalid && save(b)==absent);
    f.fail=false; mount(b,f,true); CHECK(restore(b,before)==Result::Ok);
    // Byte changes with identical population count and size are still rejected.
    const auto old=f.data[128]; f.data[128]=uint8_t((old<<1)|(old>>7));
    CHECK(f.data[128]!=old); CHECK(restore(b,good)==Result::WrongMedia); f.data[128]=old;
    f.fail=true; CHECK(restore(b,good)==Result::IoError); State untouched=before;
    CHECK(TapeState::save(b,untouched.data(),untouched.size())==Result::IoError && untouched==before);
    f.fail=false; CHECK(save(b)==before);
    mount(b,f,false); CHECK(restore(b,good)==Result::WrongMedia);
    mount(b,f,true); record(f,17,'D'); mount(b,f,true); CHECK(restore(b,good)==Result::WrongMedia);
    a.eject(); b.eject(); File empty; mount(a,empty,true); mount(b,empty,true);
    a.setPC(0x80);
    b.eject(); CHECK(restore(b,save(a))==Result::Ok && !b.inserted() && !b.moving());
    mount(b,empty,true); CHECK(restore(b,save(a))==Result::Ok); button(b,4); CHECK(b.recording());
    CHECK(TapeState::save(b,untouched.data(),untouched.size())==Result::Busy);
    CHECK(restore(b,save(a))==Result::Busy && b.recording() && empty.writes==0);
    b.eject(); a.eject();
    // RO memory-backed media produce the same fingerprint/transport section.
    CHECK(a.insert(f.data.data(),f.data.size())); mount(b,f,false); button(a,4); equivalent();
    a.eject(); b.eject(); uint8_t legacy[256]{}; CHECK(a.blank(legacy,sizeof legacy));
    CHECK(TapeState::save(a,untouched.data(),untouched.size())==Result::Unsupported);
    std::puts("MZ tape state tests passed");
}
