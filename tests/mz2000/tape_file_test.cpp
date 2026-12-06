// SPDX-License-Identifier: GPL-3.0-or-later
#include "Machine.h"
#include "TapeState.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace mz2000;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Machine m, reference;
static void button(unsigned bit) { m.out(0xe0,uint8_t(0xff & ~bit)); m.out(0xe0,0xff); }
static bool directPC=false;
static void pulse(bool bit) {
    // BSR as in the original MZ-1Z001 SAVE routines at 051Dh/0535h.
    if (directPC) m.out(0xe2,uint8_t(m.in(0xe2)|0x80)); else m.out(0xe3,0x0f);
    m.advance(bit?1332:667);
    if (directPC) m.out(0xe2,uint8_t(m.in(0xe2)&0x7f)); else m.out(0xe3,0x0e);
    m.advance(bit?1330:660);
}
static void byte(uint8_t value) { pulse(true); for (int bit=7;bit>=0;--bit) pulse((value>>bit)&1); }
static void repeat(bool b,unsigned n) { while(n--) pulse(b); }
static void block(const uint8_t* p,unsigned n,unsigned mark,bool corrupt=false) {
    repeat(false,10000); repeat(true,mark); repeat(false,mark); pulse(true);
    unsigned sum=0;
    for(unsigned i=0;i<n;++i) for(unsigned j=0;j<8;++j) sum+=(p[i]>>j)&1;
    for(unsigned copy=0;copy<2;++copy) {
        for(unsigned i=0;i<n;++i) byte(uint8_t(p[i] ^ ((corrupt && copy && !i)?1:0)));
        byte(uint8_t(sum>>8)); byte(uint8_t(sum)); pulse(true);
        if(!copy) repeat(false,256);
    }
}
static std::vector<uint8_t> record(unsigned size,uint8_t seed) {
    std::vector<uint8_t> b(128+size); b[0]=2; b[1]=seed; b[0x12]=uint8_t(size); b[0x13]=uint8_t(size>>8);
    for(unsigned i=128;i<b.size();++i) b[i]=uint8_t(i*37+seed); return b;
}
static void start() { m.out(0xe3,0x0c); button(4); }
static void writeRecord(const std::vector<uint8_t>& b,bool corrupt=false) {
    start(); CHECK(m.tape().recording());
    block(b.data(),128,40); block(b.data()+128,b.size()-128,20,corrupt);
    button(8); m.out(0xe3,0x0d); CHECK(!m.tape().recording());
}
struct File {
    std::vector<uint8_t> bytes;
    unsigned writes=0, reads=0, truncates=0, syncs=0;
    unsigned failWrite=UINT32_MAX, failRead=UINT32_MAX;
    bool failSync=false, failResize=false;
    static bool read(void* c,uint32_t p,uint8_t* d,unsigned n) {
        auto& f=*static_cast<File*>(c);
        if (f.reads++==f.failRead || p>f.bytes.size() || n>f.bytes.size()-p) return false;
        std::memcpy(d,f.bytes.data()+p,n); return true;
    }
    static bool write(void* c,uint32_t p,const uint8_t* d,unsigned n) {
        auto& f=*static_cast<File*>(c);
        CHECK(n<=TapeRecorder::BufferSize && p==f.bytes.size());
        if (f.writes++==f.failWrite) { f.bytes.insert(f.bytes.end(),d,d+n/2); return false; }
        f.bytes.insert(f.bytes.end(),d,d+n); return true;
    }
    static bool resize(void* c,uint32_t n) {
        auto& f=*static_cast<File*>(c); ++f.truncates;
        if (f.failResize || n>f.bytes.size()) return false;
        f.bytes.resize(n); return true;
    }
    static bool sync(void* c) {
        auto& f=*static_cast<File*>(c); ++f.syncs;
        if(f.failSync) { f.failSync=false; return false; }
        return true;
    }
};
// Real temporary file, in addition to the fault-injecting in-memory adapter.
struct RealFile {
    std::FILE* f=std::tmpfile();
    ~RealFile() { if(f) std::fclose(f); }
    static bool read(void* c,uint32_t p,uint8_t* d,unsigned n) {
        auto* f=static_cast<RealFile*>(c)->f;
        return !std::fseek(f,long(p),SEEK_SET) && std::fread(d,1,n,f)==n;
    }
    static bool write(void* c,uint32_t p,const uint8_t* d,unsigned n) {
        auto* f=static_cast<RealFile*>(c)->f;
        return n<=512 && !std::fseek(f,long(p),SEEK_SET) && std::fwrite(d,1,n,f)==n;
    }
    static bool resize(void*,uint32_t) { return false; } // this test never aborts
    static bool sync(void* c) { return !std::fflush(static_cast<RealFile*>(c)->f); }
};
static void mount(File& f,bool rw=true) {
    CHECK(m.tape().insertFile(&f,File::read,f.bytes.size(),rw?File::write:nullptr,
        rw?File::resize:nullptr,rw?File::sync:nullptr)==Tape::Mount::Ok);
}
static void testSeek() {
    using Seek=Tape::Seek;
    using Result=Tape::SeekResult;
    auto& t=m.tape(); t.eject(); m.powerOn();
    CHECK(t.seek(Seek::Home)==Result::NoTape);
    File f; mount(f);
    CHECK(t.seek(Seek::Home)==Result::Ok && t.atEnd());
    auto a=record(7,'A'), b=record(9,'B'), c=record(3,'C');
    a[2]=0x0d; b[2]=0x80; b[3]=' '; b[4]=0x0d;
    writeRecord(a); writeRecord(b); writeRecord(c);
    CHECK(t.positionRecord()==3 && t.atEnd());
    const auto saved=f.bytes; const auto writes=f.writes, syncs=f.syncs;
    char name[18]; CHECK(!t.recordName(3,name));
    CHECK(t.seek(Seek::Previous)==Result::Ok && t.positionRecord()==2);
    CHECK(t.recordName(2,name)&&!std::strcmp(name,"C"));
    CHECK(!t.moving()&&!t.atEnd());
    CHECK(t.seek(Seek::Previous)==Result::Ok && t.positionRecord()==1);
    CHECK(t.recordName(1,name)&&!std::strcmp(name,"B?"));
    CHECK(t.seek(Seek::Home)==Result::Ok && t.positionRecord()==0);
    CHECK(t.recordName(0,name)&&!std::strcmp(name,"A"));
    CHECK(t.seek(Seek::Previous)==Result::Ok && t.positionRecord()==0);
    // The gap after a directly loaded record belongs to the next record.
    t.consumeFirstRecord(); CHECK(t.positionRecord()==1 && !t.atEnd());
    CHECK(t.seek(Seek::Next)==Result::Ok && t.positionRecord()==2);
    t.consumeFirstRecord(); CHECK(t.seek(Seek::Previous)==Result::Ok && t.positionRecord()==0);
    f.failRead=f.reads; CHECK(!t.recordName(0,name) && !t.ioFault());
    CHECK(t.positionRecord()==0 && !t.moving());
    button(4); CHECK(t.playing()); t.advanceTicks(667); CHECK(!t.readData());
    CHECK(t.seek(Seek::Next)==Result::Ok && t.positionRecord()==1 && !t.moving());
    // Seeking to a record starts exactly on the first short leader pulse.
    button(4); CHECK(t.readData()); t.advanceTicks(666); CHECK(t.readData());
    t.advanceTicks(1); CHECK(!t.readData());
    CHECK(t.seek(Seek::End)==Result::Ok && t.positionRecord()==3 && t.atEnd());
    CHECK(t.seek(Seek::Next)==Result::Ok && t.atEnd());
    // REW from the new EOT must traverse the last record, not stale segments.
    button(1); t.advanceTicks(1); CHECK(!t.atEnd()&&t.positionRecord()==2);
    CHECK(t.seek(Seek::End)==Result::Ok && !t.moving());
    CHECK(f.bytes==saved && f.writes==writes && f.syncs==syncs && t.writable());
    // A UI seek does not reset the guest's REC line. A following PLAY can
    // append immediately at EOT, with no re-arming or reopening the file.
    m.out(0xe3,0x0c); CHECK(t.seek(Seek::Home)==Result::Ok);
    CHECK(t.seek(Seek::End)==Result::Ok); button(4); CHECK(t.recording());
    block(c.data(),128,40);
    CHECK(t.seek(Seek::Home)==Result::Recording && t.recording());
    block(c.data()+128,c.size()-128,20); button(8); m.out(0xe3,0x0d);
    CHECK(t.recordCount()==4 && t.recordResult()==TapeRecorder::Result::Complete);
    // A failed write that cannot be rolled back must remain blocked.
    f.failResize=true; writeRecord(a,true);
    CHECK(t.ioFault() && t.seek(Seek::Home)==Result::IoError);
    t.eject(); f.bytes.resize(saved.size()+c.size()); mount(f);

    CHECK(t.seek(Seek::Home)==Result::Ok && t.recordCount()==4 && t.writable());
    // The newly appended record is available without remounting.
    CHECK(t.seek(Seek::End)==Result::Ok && t.seek(Seek::Previous)==Result::Ok);
    CHECK(t.positionRecord()==3 && t.recordName(3,name)&&!std::strcmp(name,"C"));
    t.eject();
}
int main() {
    testSeek();
    m.powerOn(); auto& t=m.tape(); File f;
    auto a=record(45001,0x41), b=record(65535,0x42);
    mount(f); CHECK(t.writable()&&t.atEnd()&&(m.in(0xe1)&0x38)==8);
    start(); block(a.data(),128,40); CHECK(f.bytes.size()==128); // first block already on file
    block(a.data()+128,a.size()-128,20); CHECK(f.bytes==a&&t.size()==0);
    button(8); m.out(0xe3,0x0d); CHECK(t.size()==a.size()&&f.syncs==1&&t.recordCount()==1&&!t.dirty());
    CHECK(t.firstHeader()&&!std::memcmp(t.firstHeader(),a.data(),128));
    uint8_t savedTape[TapeState::Size], olderTape[TapeState::Size];
    CHECK(TapeState::save(t,olderTape,sizeof olderTape)==TapeState::Result::Ok);
    writeRecord(b); CHECK(t.recordResult()==TapeRecorder::Result::Complete);
    std::vector<uint8_t> expected=a; expected.insert(expected.end(),b.begin(),b.end());
    CHECK(f.bytes==expected&&t.size()>Tape::MaxSize&&t.recordCount()==2&&f.syncs==2);
    // A successful append invalidates older snapshots, not the recorded data.
    CHECK(TapeState::restore(t,olderTape,sizeof olderTape)==TapeState::Result::WrongMedia);
    CHECK(TapeState::save(t,savedTape,sizeof savedTape)==TapeState::Result::Ok);
    CHECK(t.seek(Tape::Seek::Home)==Tape::SeekResult::Ok);
    CHECK(TapeState::restore(t,savedTape,sizeof savedTape)==TapeState::Result::Ok);
    CHECK(t.atEnd() && t.writable() && t.recordCount()==2 && f.bytes==expected && f.syncs==2);
    // Corrupt duplicate, interrupted session, and a short write preserve prefix.
    auto small=record(1200,0x43);
    writeRecord(small,true); CHECK(t.recordResult()==TapeRecorder::Result::Invalid&&f.bytes==expected);
    start(); block(small.data(),128,40); CHECK(f.bytes.size()==expected.size()+128);
    m.powerOn(); CHECK(f.bytes==expected&&!t.recording());
    button(2); t.advanceTicks(UINT32_MAX/8); CHECK(t.atEnd());
    f.failWrite=f.writes+1; writeRecord(small);
    CHECK(t.recordResult()==TapeRecorder::Result::IoError&&f.bytes==expected&&!t.ioFault());
    f.failRead=f.reads+1; writeRecord(small);
    CHECK(t.recordResult()==TapeRecorder::Result::IoError&&f.bytes==expected&&!t.ioFault());
    f.failSync=true; writeRecord(small);
    CHECK(t.recordResult()==TapeRecorder::Result::IoError&&f.bytes==expected&&!t.ioFault());
    // Reopen as RO; index and checksums must survive. Compare complete
    // waveform for a small tape, with cache boundaries crossing record ends.
    t.eject(); mount(f,false); CHECK(t.recordCount()==2&&!t.writable());
    CHECK(!std::memcmp(t.firstHeader(),a.data(),128));
    std::vector<uint8_t> body(a.size()-128); CHECK(t.readFirstBody(body.data(),body.size()));
    CHECK(!std::memcmp(body.data(),a.data()+128,body.size()));
    File tiny; auto x=record(1234,0x55),y=record(567,0x56);
    tiny.bytes=x; tiny.bytes.insert(tiny.bytes.end(),y.begin(),y.end()); mount(tiny,false);
    CHECK(reference.tape().insert(tiny.bytes.data(),tiny.bytes.size())); reference.powerOn();
    button(4); reference.out(0xe0,0xfb); reference.out(0xe0,0xff);
    for(unsigned i=0;i<550000;++i) { CHECK(t.readData()==reference.tape().readData()); m.advance(233); reference.advance(233); }
    CHECK(t.atEnd()==reference.tape().atEnd());
    // Abort when rollback fails; further writes must be disabled.
    File broken; mount(broken); broken.failResize=true;
    writeRecord(small,true); CHECK(t.ioFault()&&!t.writable()&&t.recordResult()==TapeRecorder::Result::IoError);
    CHECK(TapeState::save(t,savedTape,sizeof savedTape)==TapeState::Result::IoError);
    t.eject(); tiny.bytes.pop_back(); CHECK(t.insertFile(&tiny,File::read,tiny.bytes.size())==Tape::Mount::Invalid);
    CHECK(!t.inserted());
    RealFile real; CHECK(real.f);
    CHECK(t.insertFile(&real,RealFile::read,0,RealFile::write,RealFile::resize,RealFile::sync)==Tape::Mount::Ok);
    writeRecord(small); CHECK(t.recordResult()==TapeRecorder::Result::Complete);
    CHECK(!std::fseek(real.f,0,SEEK_END)&&std::ftell(real.f)==long(small.size()));
    std::vector<uint8_t> saved(small.size()); CHECK(RealFile::read(&real,0,saved.data(),saved.size())&&saved==small);
    t.eject(); CHECK(t.insertFile(&real,RealFile::read,saved.size())==Tape::Mount::Ok);
    CHECK(t.recordCount()==1&&!t.writable()); t.eject();
    // Direct launch from file-backed binary, not a pointer to a RAM image.
    File binary; binary.bytes=record(1234,0x47); binary.bytes[0]=1;
    binary.bytes[0x14]=0x00; binary.bytes[0x15]=0x70;
    binary.bytes[0x16]=0x04; binary.bytes[0x17]=0x70;
    mount(binary,false); uint16_t entry=0,stack=0;
    CHECK(m.bootTape(entry,stack)&&entry==0x7004&&stack==0x7000&&t.atEnd());
    for(unsigned i=128;i<binary.bytes.size();++i) CHECK(m.read(uint16_t(0x7000+i-128))==binary.bytes[i]);
    t.eject();
    std::puts("MZ file-backed cassette tests passed");
}
