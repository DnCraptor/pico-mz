// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ff.h"
#include "MzQuickState.h"
#include "mz2000/MachineCoreState.h"
#include "mz2000/TapeState.h"
#include "mz2000/FdcState.h"
#include "mz2000/SnapshotState.h"
#include "mz2000/Cpu.h"

namespace mz2000 {
// Only core 0, with guest stopped. Quick and named snapshots have the same
// format. Missing media are ignored; mounted media must match by content.
class MzSnapshot {
public:
    using State=SnapshotState<MachineCoreState,TapeState,FdcState>;
    using Result=State::Result;
    enum class Action { None, Save, Load };
    static Result ready(Machine& m) { return State::ready(m); }
    static Result execute(Action action,Machine& m,Cpu& cpu,FIL& tape,bool tapeOpen,
                          FIL* disks,const bool* diskOpen,unsigned slot,const char* path=nullptr) {
        QuickStatePaths paths;
        if(path && action!=Action::Load) return Result::Invalid;
        if(!path && !paths.select(slot)) return Result::Invalid;
        auto r=ready(m);
        if(r!=Result::Ok) return r;
        // The codecs know the mounted lengths; FatFs owns the real files.
        // Completed writes already call f_sync; check and sync again here.
        if(tapeOpen!=m.tape().inserted()) return Result::WrongMedia;
        if(tapeOpen) {
            if(f_size(&tape)!=m.tape().size()) return Result::WrongMedia;
            if(m.tape().writable() && f_sync(&tape)!=FR_OK) return Result::IoError;
        }
        for(unsigned i=0;i<Fdc::DriveCount;++i) {
            if(diskOpen[i]!=m.fdc().inserted(i)) return Result::WrongMedia;
            if(!diskOpen[i]) continue;
            if(f_size(&disks[i])!=m.fdc().imageSize(i)) return Result::WrongMedia;
            if(m.fdc().writable(i) && f_sync(&disks[i])!=FR_OK) return Result::IoError;
        }
        if(action==Action::Save) return save(m,cpu,paths);
        if(action==Action::Load) return load(m,cpu,path?path:paths.current,path?nullptr:paths.previous);
        return Result::Invalid;
    }
    static const char* message(Result r,Action action) {
        switch(r) {
        case Result::Ok: return action==Action::Save?"State saved":"State loaded";
        case Result::Invalid: return "Invalid or missing save state";
        case Result::WrongRom: return "Save state ROM mismatch";
        case Result::WrongBackend: return "Save state CPU backend mismatch";
        case Result::WrongMedia: return "Mounted media mismatch; eject or insert matching images";
        case Result::Busy: return "Media busy; stop recording/finish disk operation and retry";
        case Result::Unsupported: return "Unsupported media state";
        case Result::IoError: return "Save state SD I/O failed";
        case Result::Partial: return "PARTIAL LOAD: Alt+F1-F8 / select MZS / F11 reset";
        }
        return "Save state error";
    }
private:
    // Keep the FatFs sector buffer off the core-0 stack.
    static FIL& file() { static FIL f{}; return f; }
    static bool read(void* ctx,uint32_t pos,uint8_t* dst,unsigned n) {
        auto* f=static_cast<FIL*>(ctx); UINT got=0;
        return f_lseek(f,pos)==FR_OK && f_read(f,dst,n,&got)==FR_OK && got==n;
    }
    static bool write(void* ctx,uint32_t pos,const uint8_t* src,unsigned n) {
        auto* f=static_cast<FIL*>(ctx); UINT got=0;
        return f_lseek(f,pos)==FR_OK && f_write(f,src,n,&got)==FR_OK && got==n;
    }
    static FRESULT exists(const char* path) {
        FILINFO info;
        const auto r=f_stat(path,&info);
        return r==FR_OK && (info.fattrib&AM_DIR)?FR_DENIED:r;
    }
    static bool missing(FRESULT r) { return r==FR_NO_FILE || r==FR_NO_PATH; }
    static Result save(Machine& m,Cpu& cpu,const QuickStatePaths& paths) {
        auto& f=file();
        if(f_open(&f,paths.temp,FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK) return Result::IoError;
        auto r=State::save(m,cpu,write,&f);
        if(r==Result::Ok && (f_size(&f)!=State::Size || f_sync(&f)!=FR_OK)) r=Result::IoError;
        if(f_close(&f)!=FR_OK) return Result::IoError;
        if(r!=Result::Ok) { f_unlink(paths.temp); return r; }
        // Publish only a fully written, synced, closed file. Keep the last
        // current file as backup. If interrupted after the first rename,
        // Current is missing and normal Load falls back to Previous.
        const auto current=exists(paths.current);
        if(current==FR_OK) {
            const auto previous=exists(paths.previous);
            if(previous==FR_OK) { if(f_unlink(paths.previous)!=FR_OK) return Result::IoError; }
            else if(!missing(previous)) return Result::IoError;
            if(f_rename(paths.current,paths.previous)!=FR_OK) return Result::IoError;
        } else if(!missing(current)) return Result::IoError;
        return f_rename(paths.temp,paths.current)==FR_OK?Result::Ok:Result::IoError;
    }
    static Result load(Machine& m,Cpu& cpu,const char* path,const char* fallback) {
        auto& f=file();
        auto opened=f_open(&f,path,FA_READ);
        if(fallback && missing(opened)) opened=f_open(&f,fallback,FA_READ);
        if(opened!=FR_OK) return missing(opened)?Result::Invalid:Result::IoError;
        const auto r=f_size(&f)==State::Size?State::restore(m,cpu,read,&f,State::Size):Result::Invalid;
        if(f_close(&f)!=FR_OK) return r==Result::Ok || r==Result::Partial?Result::Partial:Result::IoError;
        return r;
    }
};
}
