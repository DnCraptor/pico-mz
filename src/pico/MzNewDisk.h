// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include "mz2000/Fdc.h"

namespace mz2000 {
// Deliberately bounded ASCII filename input, independent of the guest keyboard.
// A stem or a name ending in .d88/.mzt is accepted; no paths or FAT aliases typed
// by the user can escape the current directory.
struct NewDiskName {
    static constexpr unsigned MaxStem = 48, Capacity = MaxStem + 5;
    char text[Capacity]{};
    unsigned length = 0;
    void reset() { length=0; text[0]='\0'; }
    bool edit(uint8_t key, bool shift) {
        if (key == 0x2a || key == 0x4c) { // Backspace/Delete
            if (!length) return false;
            text[--length]='\0'; return true;
        }
        char c = 0;
        if (key >= 0x04 && key <= 0x1d) c=char((shift?'A':'a')+key-0x04);
        else if (key >= 0x1e && key <= 0x27 && !shift) c=key==0x27?'0':char('1'+key-0x1e);
        else if (key >= 0x59 && key <= 0x62) c=key==0x62?'0':char('1'+key-0x59);
        else if (key == 0x2d) c=shift?'_':'-';
        else if ((key == 0x37 && !shift) || key == 0x63) c='.';
        if (!c || length == Capacity-1) return false;
        text[length++]=c; text[length]='\0'; return true;
    }
    bool filename(char (&dst)[Capacity], bool tape=false) const {
        const char* dot=std::strchr(text,'.');
        const unsigned n=dot?unsigned(dot-text):length;
        if (!n || n>MaxStem) return false;
        if (dot && std::strcmp(dot,tape?".mzt":".d88") && std::strcmp(dot,tape?".MZT":".D88")) return false;
        for (unsigned i=0;i<n;++i) {
            const char c=text[i];
            if (!((c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='-' || c=='_')) return false;
        }
        std::memcpy(dst,text,n); std::memcpy(dst+n,tape?".mzt":".d88",5);
        return true;
    }
};

// Stream a standard 40-cylinder, two-sided MFM disk. D88 stores physical
// data, so 0x1a becomes the conventional erased 0xe5 on the inverted MZ bus.
// Optionally initialize a nonbootable MZ Disk BASIC data disk. No whole-disk
// or track buffer is allocated.
enum class CreateDisk { Ok, Exists, IoError, Partial };
enum class OpenNewDisk { Ok, Exists, IoError };
enum class NewDiskLayout { Blank, DiskBasic };
// Shared exclusive-create transaction for D88 generation and RAM tape export.
// A failed write never removes a pre-existing file or an open file.
template<class File,class Writer> CreateDisk createMedia(File& file,const char* path,Writer writer) {
    const auto opened=file.openNew(path);
    if (opened==OpenNewDisk::Exists) return CreateDisk::Exists;
    if (opened!=OpenNewDisk::Ok) return CreateDisk::IoError;
    const bool written=writer(file);
    const bool synced=written && file.sync();
    const bool closed=file.close();
    if (synced && closed) return CreateDisk::Ok;
    if (closed && file.remove(path)) return CreateDisk::IoError;
    return CreateDisk::Partial;
}


struct BlankD88 {
    static constexpr unsigned Tracks=D88::RawTracks, Sectors=D88::RawSectors;
    static constexpr unsigned SectorBytes=D88::RawSectorBytes, RecordBytes=16+SectorBytes;
    static constexpr unsigned Size=D88::HeaderSize+Tracks*Sectors*RecordBytes;
    static constexpr uint8_t Fill=0x1a;
    // MZ Disk BASIC 2D uses logical sides 1,0 within each cylinder, 48
    // reserved sectors, a 256-byte allocation map and 64 directory slots.
    // See https://daimonsoft.info/argo/mz2000disk.html and the physical
    // side mapping in L3DiskEx data/basic_types.xml (MZ-2D).
    // All fields below are guest bytes until inverted for the D88 payload.
    static void basicSector(uint8_t* data,unsigned logical) {
        constexpr unsigned Reserved=48, Total=Tracks*Sectors;
        constexpr uint8_t Volume=1;
        std::memset(data,0xbf,SectorBytes); // nonbootable / unused sectors
        if (logical==15) {
            std::memset(data,0,SectorBytes);
            data[0]=Volume; data[1]=Reserved; // start of file data
            data[2]=uint8_t(Reserved); data[3]=uint8_t(Reserved>>8);
            data[4]=uint8_t(Total); data[5]=uint8_t(Total>>8);
            for(unsigned i=0;i<Reserved;++i) data[6+i/8]|=uint8_t(1u<<(i%8));
            // 255: cluster size multiplier minus one = 0 (256 bytes).
        } else if (logical>=16 && logical<24) {
            std::memset(data,0,SectorBytes);
            for(unsigned i=0;i<SectorBytes;i+=32) std::memset(data+i+1,0x0d,17);
            if (logical==16) { data[0]=0x80; data[1]=Volume; }
        }
        for(unsigned i=0;i<SectorBytes;++i) data[i]^=0xff;
    }
    template<class Sink> static bool generate(const char* name, Sink sink,
                                              NewDiskLayout layout=NewDiskLayout::Blank) {
        uint8_t bytes[D88::HeaderSize]{};
        static_assert(RecordBytes<=sizeof bytes);
        for(unsigned i=0;i<16 && name[i] && name[i]!='.';++i) bytes[i]=uint8_t(name[i]);
        auto put32=[&](unsigned p,uint32_t v) {
            for(unsigned i=0;i<4;++i) bytes[p+i]=uint8_t(v>>(8*i));
        };
        put32(0x1c,Size);
        for(unsigned t=0;t<Tracks;++t) put32(0x20+4*t,D88::HeaderSize+t*Sectors*RecordBytes);
        if (!sink(bytes,unsigned(sizeof bytes))) return false;
        std::memset(bytes,0,16);
        bytes[3]=1; bytes[4]=Sectors; bytes[14]=uint8_t(SectorBytes); bytes[15]=uint8_t(SectorBytes>>8);
        std::memset(bytes+16,Fill,SectorBytes);
        for(unsigned t=0;t<Tracks;++t) {
            bytes[0]=uint8_t(t/2); bytes[1]=uint8_t(t&1);
            for(unsigned r=1;r<=Sectors;++r) {
                bytes[2]=uint8_t(r);
                if (layout==NewDiskLayout::DiskBasic) basicSector(bytes+16,(t^1u)*Sectors+r-1);
                if (!sink(bytes,RecordBytes)) return false;
            }
        }
        return true;
    }
    // The platform adapter must open exclusively and report short writes as
    // failures. Never remove a pre-existing file or an open file on error.
    template<class File> static CreateDisk create(File& file,const char* path,const char* name,
                                                  NewDiskLayout layout=NewDiskLayout::Blank) {
        return createMedia(file,path,[&](File& opened) {
            return generate(name,[&](const uint8_t* p,unsigned n){return opened.write(p,n);},layout);
        });
    }
};
}
