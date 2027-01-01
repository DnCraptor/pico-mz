// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal first firmware; Main.cpp is retained for the full platform port.
#include <cstring>
#include <pico/stdlib.h>
#include <pico/multicore.h>
#include <pico/util/queue.h>
#include <hardware/clocks.h>
#include <hardware/vreg.h>
#include <hardware/watchdog.h>
#include <hardware/regs/qmi.h>
#include <hardware/structs/qmi.h>
#include "ff.h"
#include "graphics.h"
#include "ps2kbd_mrmltr.h"
#include "mz2000/Cpu.h"
#include "MzInput.h"
#include "MzPackedVideo.h"
#include "MzTapeBrowser.h"
#include "MzNewDisk.h"
#include "MzSnapshot.h"
#include "MzAudio.h"
#include "font8x8.h"

// MzRoms.S
extern "C" {
extern const uint8_t mz_builtin_ipl[mz2000::Machine::RomSize];
extern const uint8_t mz_builtin_cgrom[mz2000::Machine::RomSize];
}

namespace {
using mz2000::Machine;
using mz2000::InputReport;
static Machine machine;
static mz2000::Cpu cpu(machine);
static FATFS fs;
static uint8_t ipl[Machine::RomSize], font[Machine::RomSize];
static FIL tapeFile;
static bool tapeFileOpen = false;
static_assert(Machine::Width == MZ_VIDEO_WIDTH && Machine::Height == MZ_VIDEO_HEIGHT);
// Same total pixel storage as the old 8-bit single buffer (128000 bytes).
alignas(4) static uint8_t frames[2][MZ_VIDEO_HEIGHT][MZ_VIDEO_STRIDE];
static bool statsDrawn[2] = {};
static uint32_t statsRevision = 1, slotStatsRevision[2] = {};
static queue_t freeFrames, readyFrames;
static uint8_t frontFrame = 0; // core 1 only
static InputReport ps2Report, usbReport;
static uint8_t usbDev = 0, usbInstance = 0;
static Machine::Monitor monitor = Machine::Monitor::Green;
static bool running = false;
static bool oldReset = false, oldMonitor = false, oldReload = false;
static bool showStats = false, oldStatsKey = false;
static bool oldTapeMonitorKey = false;
static mz2000::TapeBrowser browser;
static char mountedTape[mz2000::TapeBrowser::PathCapacity]{};
static constexpr unsigned DriveCount = mz2000::Fdc::DriveCount;
static char mountedDisk[DriveCount][mz2000::TapeBrowser::PathCapacity]{};
static FIL diskFile[DriveCount];
static bool diskFileOpen[DriveCount]{};
static unsigned selectedDrive = 0;
static const char* browserStatus = "";
static bool browserOpen = false, suppressGuest = false, restartTiming = false;
using Snapshot=mz2000::MzSnapshot;
static Snapshot::Action snapshotPending=Snapshot::Action::None;
static uint64_t snapshotDeadline=0;
static bool snapshotFaulted=false, snapshotFromBrowser=false, snapshotClockReset=false;
static unsigned snapshotSlot=0;
static char snapshotPath[mz2000::TapeBrowser::PathCapacity]{};
static mz2000::QuickStateKeys snapshotKeys;
static char snapshotNotice[79]{};
static uint64_t snapshotNoticeUntil=0;
static uint32_t oldBrowserKeys = 0;
static bool newDiskOpen = false, deleteOpen = false, createTapeOpen = false, helpOpen = false;
static mz2000::NewDiskName newDiskName;
static mz2000::NewDiskLayout newDiskLayout=mz2000::NewDiskLayout::Blank;
static InputReport oldNamePs2, oldNameUsb;
static const char* newDiskStatus = "";
static char statsLine1[78] = "Collecting timing statistics...";
static char statsLine2[78] = {};

// Bounded integer-only formatting: no pico_printf / __wrap_snprintf dependency.
struct StatsWriter {
    char* pos;
    char* end; // reserved for NUL
    template <size_t N> explicit StatsWriter(char (&dst)[N])
        : pos(dst), end(dst + N - 1) { *pos = '\0'; }
    void put(char c) { if (pos != end) { *pos++ = c; *pos = '\0'; } }
    void text(const char* s) { while (*s) put(*s++); }
    void number(uint32_t value) {
        char digits[10];
        unsigned n = 0;
        do { digits[n++] = char('0' + value % 10u); value /= 10u; } while (value);
        while (n) put(digits[--n]);
    }
};

// Flash timing from donor Main.cpp; executed in SRAM.
void __not_in_flash_func(setFlashTiming)(uint32_t mhz) {
    const uint32_t hz = mhz * 1000000u;
    const uint32_t div = (hz + 87999999u) / 88000000u;
    const uint32_t rx = div + (hz / div > 100000000u ? 1u : 0u);
    qmi_hw->m[0].timing = 0x60007000u |
        (rx << QMI_M0_TIMING_RXDELAY_LSB) |
        (div << QMI_M0_TIMING_CLKDIV_LSB);
}
void setReport(InputReport& dst, const hid_keyboard_report_t& src) {
    for (auto k : src.keycode) if (k >= 1 && k <= 3) return;
    dst.modifiers = src.modifier;
    std::memcpy(dst.keys, src.keycode, sizeof dst.keys);
    // PS/2 driver may report modifiers as HID usages in keycode[].
    for (auto k : dst.keys) if (k >= 0xe0 && k <= 0xe7)
        dst.modifiers |= uint8_t(1u << (k - 0xe0));
}
void onPs2(hid_keyboard_report_t* current, hid_keyboard_report_t*) {
    setReport(ps2Report, *current);
}
static Ps2Kbd_Mrmltr ps2(pio1, KBD_CLOCK_PIN, onPs2);
void __not_in_flash_func(videoCore)() {
    graphics_init();
    multicore_fifo_push_blocking(1);
#if defined(VGA_DRV)
    vga_core_loop();
#elif defined(SOFTTV)
    tv_core_loop();
#elif defined(HDMI_HSTX)
    hdmi_hstx_core_loop();
#else
    hdmi_dvi_core_loop();
#endif
}
void messageText(uint8_t slot, unsigned y, uint8_t color, const char* text) {
    for (unsigned x = 16; *text && x + 8 <= MZ_VIDEO_WIDTH; x += 8, ++text) {
        const uint8_t* glyph = font_8x8 + static_cast<uint8_t>(*text) * 8;
        for (unsigned j = 0; j < 8; ++j) {
            for (unsigned k = 0; k < 8; ++k) {
                if (glyph[j] & (1u << k)) {
                    auto& b = frames[slot][y+j][(x+k)/2];
                    b |= uint8_t(color << (((x+k) & 1u) * 4));
                }
            }
        }
    }
}
void message(const char* line1, const char* line2) {
    uint8_t slot;
    queue_remove_blocking(&freeFrames, &slot);
    machine.invalidateVideo();
    statsDrawn[slot] = false;
    std::memset(frames[slot], 0, sizeof frames[slot]);
    messageText(slot, 24, 7, line1);
    messageText(slot, 40, 4, line2);
    queue_add_blocking(&readyFrames, &slot);
}
// A ROM file on the card replaces the built-in one; a bad file is an error.
bool readRom(const char* path, const uint8_t* builtin, uint8_t* dst) {
    FIL f;
    const FRESULT opened = f_open(&f, path, FA_READ);
    if (opened == FR_NO_FILE || opened == FR_NO_PATH) {
        std::memcpy(dst, builtin, Machine::RomSize);
        return true;
    }
    if (opened != FR_OK) return false;
    UINT n = 0;
    const bool ok = f_size(&f) == Machine::RomSize &&
        f_read(&f, dst, Machine::RomSize, &n) == FR_OK && n == Machine::RomSize;
    f_close(&f);
    return ok;
}
// Cassette I/O is on core 0, in the bounded tape cache/decoder.
bool tapeReadAt(void* context, uint32_t offset, uint8_t* dst, unsigned size) {
    auto* f=static_cast<FIL*>(context);
    UINT n=0;
    return f_lseek(f,offset)==FR_OK && f_read(f,dst,size,&n)==FR_OK && n==size;
}
bool tapeAppend(void* context, uint32_t offset, const uint8_t* src, unsigned size) {
    auto* f=static_cast<FIL*>(context);
    UINT n=0;
    return offset==f_size(f) && f_lseek(f,offset)==FR_OK &&
        f_write(f,src,size,&n)==FR_OK && n==size;
}
bool tapeResize(void* context,uint32_t size) {
    auto* f=static_cast<FIL*>(context);
    return size<=f_size(f) && f_lseek(f,size)==FR_OK && f_truncate(f)==FR_OK;
}
bool tapeSync(void* context) { return f_sync(static_cast<FIL*>(context))==FR_OK; }
enum class TapeLoad { Ok, Missing, Invalid, IoError, Duplicate, ReadOnly, NotExecutable, UnsavedTape };
void ejectTape() {
    machine.tape().eject();
    if (tapeFileOpen) { f_close(&tapeFile); tapeFileOpen=false; }
    mountedTape[0] = '\0';
}
TapeLoad loadTape(const char* path, bool direct=false, bool write=false) {
    if (machine.tape().recording()) return TapeLoad::UnsavedTape;
    // Check headers and direct launch before changing the mounted medium.
    FIL probe;
    const BYTE flags=write ? FA_READ|FA_WRITE|FA_OPEN_EXISTING : FA_READ;
    const FRESULT r=f_open(&probe,path,flags);
    if (r==FR_NO_FILE || r==FR_NO_PATH) return TapeLoad::Missing;
    if (write && (r==FR_DENIED || r==FR_WRITE_PROTECTED)) return TapeLoad::ReadOnly;
    if (r!=FR_OK) return TapeLoad::IoError;
    const auto size=f_size(&probe);
    uint8_t header[mz2000::Tape::HeaderSize];
    unsigned count=0;
    TapeLoad result=TapeLoad::Ok;
    if (size>UINT32_MAX) result=TapeLoad::Invalid;
    else if (direct && !size) result=TapeLoad::NotExecutable;
    else for (FSIZE_t pos=0;pos<size;) {
        if (++count>mz2000::Tape::MaxRecords || size-pos<=sizeof header) {
            result=TapeLoad::Invalid; break;
        }
        if (!tapeReadAt(&probe,uint32_t(pos),header,sizeof header)) {
            result=TapeLoad::IoError; break;
        }
        const unsigned body=mz2000::Tape::bodySize(header);
        if (!body || body>size-pos-sizeof header) { result=TapeLoad::Invalid; break; }
        if (direct && !pos) {
            mz2000::Tape::Program program{};
            if (!mz2000::Tape::directProgram(header,program)) { result=TapeLoad::NotExecutable; break; }
        }
        pos+=sizeof header+body;
    }
    if (f_close(&probe)!=FR_OK) return TapeLoad::IoError;
    if (result!=TapeLoad::Ok) return result;
    ejectTape();
    if (f_open(&tapeFile,path,flags)!=FR_OK) return TapeLoad::IoError;
    tapeFileOpen=true;
    const auto mounted=machine.tape().insertFile(&tapeFile,tapeReadAt,uint32_t(size),
        write?tapeAppend:nullptr,write?tapeResize:nullptr,write?tapeSync:nullptr);
    if (mounted!=mz2000::Tape::Mount::Ok) {
        ejectTape();
        return mounted==mz2000::Tape::Mount::Invalid?TapeLoad::Invalid:TapeLoad::IoError;
    }
    std::strcpy(mountedTape,path);
    if (direct) {
        uint16_t entry,stack;
        if (!machine.bootTape(entry,stack)) {
            cpu.reset(); restartTiming=true; return TapeLoad::IoError;
        }
        cpu.start(entry,stack);
        restartTiming=true;
    }
    return TapeLoad::Ok;
}
// Disk image I/O is on core 0 only: track-cache misses and complete sector
// writes. No FatFs access from HDMI, DMA handlers or the T-state clock.
bool diskReadAt(void* context, uint32_t offset, uint8_t* dst, unsigned size) {
    auto* f = static_cast<FIL*>(context);
    UINT n = 0;
    return f_lseek(f, offset) == FR_OK && f_read(f, dst, size, &n) == FR_OK && n == size;
}
bool diskWriteAt(void* context, uint32_t offset, const uint8_t* src, unsigned size) {
    auto* f = static_cast<FIL*>(context);
    UINT n = 0;
    const auto length = f_size(f);
    if (offset > length || size > length-offset) return false;
    if (f_lseek(f, offset) != FR_OK || f_write(f, src, size, &n) != FR_OK || n != size)
        return false;
    return f_sync(f) == FR_OK;
}
void ejectDisk(unsigned drive) {
    machine.fdc().eject(drive);
    if (diskFileOpen[drive]) { f_close(&diskFile[drive]); diskFileOpen[drive] = false; }
    mountedDisk[drive][0] = '\0';
}
TapeLoad loadDisk(const char* path, unsigned drive, mz2000::D88::Format format, bool write) {
    ejectDisk(drive);
    const FRESULT r = f_open(&diskFile[drive], path, FA_READ);
    if (r == FR_NO_FILE || r == FR_NO_PATH) return TapeLoad::Missing;
    if (r != FR_OK) return TapeLoad::IoError;
    diskFileOpen[drive] = true;
    // FF_FS_LOCK is disabled. Compare FAT object identity rather than spelling
    // (case, short aliases) to prevent stale buffers from duplicate opens.
    for (unsigned i=0; i<DriveCount; ++i) {
        if (i != drive && diskFileOpen[i] && diskFile[i].obj.fs == diskFile[drive].obj.fs &&
            diskFile[i].obj.sclust == diskFile[drive].obj.sclust) {
            ejectDisk(drive); return TapeLoad::Duplicate;
        }
    }
    if (write) {
        const FRESULT closed = f_close(&diskFile[drive]);
        diskFileOpen[drive] = false;
        if (closed != FR_OK) return TapeLoad::IoError;
        const FRESULT opened = f_open(&diskFile[drive], path, FA_READ | FA_WRITE | FA_OPEN_EXISTING);
        if (opened == FR_DENIED || opened == FR_WRITE_PROTECTED) return TapeLoad::ReadOnly;
        if (opened != FR_OK) return TapeLoad::IoError;
        diskFileOpen[drive] = true;
    }
    const uint64_t size = f_size(&diskFile[drive]);
    if (size > UINT32_MAX) { ejectDisk(drive); return TapeLoad::Invalid; }
    const auto result = machine.fdc().mount(diskReadAt, &diskFile[drive], uint32_t(size), drive, format,
                                          write ? diskWriteAt : nullptr);
    if (result != mz2000::D88::Mount::Ok) {
        ejectDisk(drive);
        return result == mz2000::D88::Mount::Invalid ? TapeLoad::Invalid : TapeLoad::IoError;
    }
    std::strcpy(mountedDisk[drive], path);
    if (write && !machine.fdc().writable(drive)) return TapeLoad::ReadOnly;
    return TapeLoad::Ok;
}
// The new file is created exclusively while the existing disk is still
// mounted. Do not eject or reset any drive on creation/write failure.
using mz2000::CreateDisk;
struct NewDiskFile {
    FIL f;
    mz2000::OpenNewDisk openNew(const char* path) {
        const FRESULT result=f_open(&f,path,FA_WRITE | FA_CREATE_NEW);
        if (result==FR_EXIST) return mz2000::OpenNewDisk::Exists;
        return result==FR_OK ? mz2000::OpenNewDisk::Ok : mz2000::OpenNewDisk::IoError;
    }
    bool write(const uint8_t* data,unsigned size) {
        UINT n=0;
        return f_write(&f,data,size,&n)==FR_OK && n==size;
    }
    bool sync() { return f_sync(&f)==FR_OK; }
    bool close() { return f_close(&f)==FR_OK; }
    bool remove(const char* path) { return f_unlink(path)==FR_OK; }
};
NewDiskFile& newMediaFile() {
    // Keep FatFs' sector buffer off the core-0 stack (the generator and
    // filename/path already use stack). Only the paused browser uses this.
    static NewDiskFile file{};
    return file;
}
CreateDisk createNewDisk(const char* path,const char* name) {
    return mz2000::BlankD88::create(newMediaFile(),path,name,newDiskLayout);
}
CreateDisk createNewTape(const char* path) {
    return mz2000::createMedia(newMediaFile(),path,[](NewDiskFile&) { return true; });
}
// FF_FS_LOCK=0: protect open media by live FAT identity.
using mz2000::DeleteMedia;
using mz2000::MediaIdentity;
DeleteMedia deleteResult(FRESULT r) {
    if (r == FR_OK) return DeleteMedia::Ok;
    if (r == FR_NO_FILE || r == FR_NO_PATH) return DeleteMedia::Missing;
    if (r == FR_DENIED || r == FR_WRITE_PROTECTED || r == FR_LOCKED) return DeleteMedia::Protected;
    return DeleteMedia::IoError;
}
struct DeleteMediaFile {
    DeleteMedia inspect(const char* path, MediaIdentity& identity) {
        {
            FILINFO info;
            const auto r = f_stat(path, &info);
            if (r != FR_OK) return deleteResult(r);
            if (info.fattrib & (AM_DIR | AM_RDO | AM_HID | AM_SYS)) return DeleteMedia::Protected;
        }
        FIL f;
        const auto r = f_open(&f, path, FA_READ);
        if (r != FR_OK) return deleteResult(r);
        identity = {f.obj.fs, f.obj.sclust};
        // An empty invalid media file is deletable, but a nonempty file
        // without a valid start cluster cannot be safely identified.
        const bool valid = identity.volume && (identity.cluster >= 2 || !f_size(&f));
        // Empty FAT/exFAT files have no start cluster. Conservatively
        // protect all empty media on this volume while a blank tape is open.
        const bool emptyMounted=tapeFileOpen && !identity.cluster &&
            (!tapeFile.obj.sclust || machine.tape().ioFault()) && identity.volume==tapeFile.obj.fs;
        const auto closed = f_close(&f);
        if (emptyMounted) return DeleteMedia::Mounted;
        return valid && closed == FR_OK ? DeleteMedia::Ok : DeleteMedia::IoError;
    }
    DeleteMedia remove(const char* path) { return deleteResult(f_unlink(path)); }
};
DeleteMedia deleteMedia(const char* path) {
    if (machine.tape().recording()) return DeleteMedia::Mounted;
    MediaIdentity mounted[DriveCount+1]{};
    if (tapeFileOpen) mounted[0]={tapeFile.obj.fs,tapeFile.obj.sclust};
    for (unsigned i=0; i<DriveCount; ++i)
        if (diskFileOpen[i]) mounted[i+1] = {diskFile[i].obj.fs, diskFile[i].obj.sclust};
    DeleteMediaFile file;
    return mz2000::removeMedia(file, path, mounted, DriveCount+1);
}
void openBrowser(const char* status = "");
bool boot() {
    if (f_mount(&fs, "0:", 1) != FR_OK) {
        message("MZ-2000: SD mount failed", "Insert SD and press F10 to retry");
        return false;
    }
    if (!readRom("0:/mz/ipl.rom", mz_builtin_ipl, ipl)) {
        message("MZ-2000: invalid IPL ROM file", "/mz/ipl.rom: 2048 bytes, or delete it; then F10");
        return false;
    }
    if (!readRom("0:/mz/cgrom.rom", mz_builtin_cgrom, font)) {
        message("MZ-2000: invalid CGROM file", "/mz/cgrom.rom: 2048 bytes, or delete it; then F10");
        return false;
    }
    ejectTape();
    for (unsigned drive=0; drive<DriveCount; ++drive) ejectDisk(drive);
    selectedDrive = 0;
    machine.setRoms(ipl, font);
    machine.powerOn();
    cpu.reset();
    restartTiming = true;
    openBrowser("Insert media / run DAT / Alt+Enter MZT; Esc/F10: IPL");
    return true;
}
void render() {
    if(snapshotNoticeUntil && time_us_64()>=snapshotNoticeUntil) {
        snapshotNoticeUntil=0;
        machine.invalidateVideo();
        ++statsRevision;
    }
    uint8_t slot;
    // Do not stall emulated time if the previous frame is still pending.
    if (!queue_try_remove(&freeFrames, &slot)) return;
    for (unsigned y = 0; y < Machine::Height; ++y) {
        if (showStats && y >= 184) continue; // overlay owns these rows
        const bool dirty = machine.takeVideoDirty(y, slot);
        if (dirty || (statsDrawn[slot] && y >= 184))
            machine.renderPackedLine(y, frames[slot][y], monitor);
    }
    if (showStats && (!statsDrawn[slot] || slotStatsRevision[slot] != statsRevision)) {
        // Draw only on the unpublished back buffer.
        std::memset(frames[slot][184], 0, 16 * MZ_VIDEO_STRIDE);
        messageText(slot, 184, 7, statsLine1);
        messageText(slot, 192, 7, statsLine2);
    }
    if(snapshotNoticeUntil) {
        std::memset(frames[slot][192],0,8*MZ_VIDEO_STRIDE);
        messageText(slot,192,7,snapshotNotice);
    }
    statsDrawn[slot] = showStats;
    slotStatsRevision[slot] = statsRevision;
    queue_add_blocking(&readyFrames, &slot);
}
// FatFs is used only on core 0, including directory scans. A page needs
// about 3.6 KiB, independent of the number of files on the card.
bool readBrowserPage() {
    DIR dir;
    FILINFO info;
    static_assert(sizeof info.fname <= mz2000::TapeBrowser::NameCapacity);
    for (;;) {
        browser.beginScan();
        FRESULT r = f_opendir(&dir, browser.path);
        if (r != FR_OK) { browser.endScan(); return false; }
        while ((r = f_readdir(&dir, &info)) == FR_OK && info.fname[0]) {
            if (info.fattrib & (AM_HID | AM_SYS)) continue;
            if (!browser.offer(info.fname, (info.fattrib & AM_DIR) != 0)) break;
        }
        const FRESULT closeResult = f_closedir(&dir);
        if (r != FR_OK || closeResult != FR_OK) {
            browser.beginScan(); browser.endScan(); return false;
        }
        // A removed file/card can leave a later page empty.
        if (!browser.count && browser.first) { browser.first = browser.selected = 0; continue; }
        browser.endScan();
        return true;
    }
}
// The font is an ASCII UI font. Keep the full OEM name for FatFs; render
// unsupported characters as '?' without changing the path used for opening.
void browserText(uint8_t slot, unsigned y, uint8_t color, const char* prefix, const char* name) {
    char line[79];
    StatsWriter w(line);
    w.text(prefix);
    size_t room = sizeof line - 1 - std::strlen(line), len = std::strlen(name);
    if (len > room && room >= 3) {
        // Retain the end of a long filename/path, including its extension.
        const size_t head = (room - 3) / 2;
        for (size_t i = 0; i < head; ++i) {
            unsigned char c = name[i]; w.put(c >= 32 && c <= 126 ? char(c) : '?');
        }
        w.text("...");
        name += len - (room - 3 - head);
    }
    for (; *name; ++name) {
        unsigned char c = *name; w.put(c >= 32 && c <= 126 ? char(c) : '?');
    }
    messageText(slot, y, color, line);
}
// The paused browser owns the free packed framebuffer until it is returned.
// Stage the complete DAT before changing RAM, CPU or the mounted tape image.
TapeLoad loadDat(const char* path) {
    if (machine.tape().recording()) return TapeLoad::UnsavedTape;
    FIL f;
    const FRESULT r = f_open(&f, path, FA_READ);
    if (r == FR_NO_FILE || r == FR_NO_PATH) return TapeLoad::Missing;
    if (r != FR_OK) return TapeLoad::IoError;
    const auto size = f_size(&f);
    static_assert(Machine::MaxDatSize <= sizeof frames[0]);
    if (!size || size > Machine::MaxDatSize) {
        f_close(&f);
        return TapeLoad::Invalid;
    }
    uint8_t slot;
    queue_remove_blocking(&freeFrames, &slot);
    auto* data = reinterpret_cast<uint8_t*>(&frames[slot]);
    UINT n = 0;
    const bool readOK = f_read(&f, data, static_cast<UINT>(size), &n) == FR_OK && n == size;
    const bool closeOK = f_close(&f) == FR_OK;
    const bool loaded = readOK && closeOK && machine.loadDat(data, n);
    // Do not publish the staged bytes as video. Browser redraw / closeBrowser
    // reconstructs this slot; the front frame is never modified here.
    machine.invalidateVideo();
    statsDrawn[slot] = false;
    queue_add_blocking(&freeFrames, &slot);
    if (!loaded) return TapeLoad::IoError;
    cpu.reset();
    restartTiming = true;
    return TapeLoad::Ok;
}
void drawBrowser() {
    uint8_t slot;
    // UI is paused; waiting for one free slot cannot stall guest time.
    queue_remove_blocking(&freeFrames, &slot);
    statsDrawn[slot] = false;
    std::memset(frames[slot], 0, sizeof frames[slot]);
    browserText(slot, 8, 7, "Dir: ", browser.path + 2);
    const auto& tape=machine.tape();
    browserText(slot,16,6,tape.writable()?"Tape RW: ":"Tape RO: ",
        mountedTape[0]?mountedTape+2:"(empty)");
    char tapeInfo[79]; StatsWriter tw(tapeInfo);
    if (tape.inserted()) {
        if (tape.recording()) tw.text("REC ");
        if (tape.atEnd()) {
            tw.text("EOT / "); tw.number(tape.recordCount()); tw.text(" records");
        } else {
            const unsigned record=tape.positionRecord();
            tw.text("Record "); tw.number(record+1); tw.put('/'); tw.number(tape.recordCount());
            char name[18];
            tw.text(": "); tw.text(tape.recordName(record,name)?name:"[name I/O error]");
        }
        if (tape.recordResult()==mz2000::TapeRecorder::Result::Invalid) tw.text(" [REC ERROR]");
        if (tape.recordResult()==mz2000::TapeRecorder::Result::Full) tw.text(" [FULL]");
        if (tape.recordResult()==mz2000::TapeRecorder::Result::IoError) tw.text(" [SD ERROR]");
        if (tape.ioFault()) tw.text(" [REMOUNT]");
    }
    messageText(slot,24,6,tapeInfo);
    char page[79];
    StatsWriter w(page);
    w.text("MZ-2000 MEDIA  Page "); w.number(browser.first / mz2000::TapeBrowser::Rows + 1);
    if (browser.more) w.text(" +");
    w.text("  Tape audio: ");
    w.text(machine.tapeMonitor() ? "ON" : "OFF");
    messageText(slot, 0, 7, page);
    for (unsigned drive=0; drive<DriveCount; ++drive) {
        char prefix[] = "  Disk 1 RO: ";
        prefix[0] = drive == selectedDrive ? '>' : ' ';
        prefix[7] = char('1' + drive);
        prefix[10] = machine.fdc().writable(drive) ? 'W' : 'O';
        browserText(slot, 32 + drive * 8, drive == selectedDrive ? 6 : 7, prefix,
                    mountedDisk[drive][0] ? mountedDisk[drive] + 2 : "(empty)");
    }
    static_assert(64 + mz2000::TapeBrowser::Rows * 8 == 184, "Browser rows overlap status");
    for (unsigned i = 0; i < browser.count; ++i) {
        const auto& e = browser.entries[i];
        const bool selected = i == browser.selected;
        browserText(slot, 64 + i * 8, selected ? 6 : e.directory ? 5 : 7,
            selected ? (e.directory ? "> [D] " : ">     ") : (e.directory ? "  [D] " : "      "), e.name);
    }
    if (!browser.count) messageText(slot, 64, 7, "(no matching entries)");
    browserText(slot, 184, 6, "", browserStatus);
    messageText(slot, 192, 7, "F1: Help");
    queue_add_blocking(&readyFrames, &slot);
}
void drawHelp() {
    uint8_t slot;
    queue_remove_blocking(&freeFrames,&slot);
    statsDrawn[slot]=false;
    std::memset(frames[slot],0,sizeof frames[slot]);
    messageText(slot,0,6,"MEDIA BROWSER HELP");
    messageText(slot,16,7,"Up/Down, PgUp/PgDn  Select file / page");
    messageText(slot,24,7,"Backspace / Left    Parent directory");
    messageText(slot,32,7,"R                   Refresh directory");
    messageText(slot,40,7,"Enter               Insert RO / open folder / run DAT");
    messageText(slot,48,7,"Ctrl+Enter          Insert RW");
    messageText(slot,56,7,"Shift+Enter         Insert and reset (Ctrl: RW)");
    messageText(slot,64,7,"Alt+Enter           Direct launch MZT/MZF");
    messageText(slot,72,7,"1-4                 Select disk drive");
    messageText(slot,80,7,"N / D               New disk / eject disk");
    messageText(slot,88,7,"B / E               New cassette / eject cassette");
    messageText(slot,96,7,"Home / End          Tape beginning / end");
    messageText(slot,104,7,"[ / ]               Previous / next tape record");
    messageText(slot,112,7,"Ctrl+Shift+F8       Tape audio on/off");
    messageText(slot,120,7,"Delete              Delete selected file (confirmation)");
    messageText(slot,128,7,"F11                 Reset guest, rewind tape");
    messageText(slot,136,7,"Esc / F10           Resume guest (from browser)");
    messageText(slot,144,7,"Ctrl+F1-F8          Save state 1-8 (also in guest)");
    messageText(slot,152,7,"Alt+F1-F8           Load state 1-8 (also in guest)");
    messageText(slot,160,7,"Enter on MZS        Load named state and resume");
    messageText(slot,168,6,"Tape positioning stops motion; no reset or reopen.");
    messageText(slot,176,6,"Stop recording before moving or ejecting a tape.");
    messageText(slot,192,7,"F1 / Esc / F10: Return to browser");
    queue_add_blocking(&readyFrames,&slot);
}
void drawNewDisk() {
    uint8_t slot;
    queue_remove_blocking(&freeFrames,&slot);
    statsDrawn[slot]=false;
    std::memset(frames[slot],0,sizeof frames[slot]);
    messageText(slot,0,7,createTapeOpen?"CREATE NEW CASSETTE":"CREATE NEW DISK");
    browserText(slot,16,7,"Dir: ",browser.path+2);
    char drive[]="Drive: 1"; drive[7]=char('1'+selectedDrive);
    if (!createTapeOpen) messageText(slot,32,7,drive);
    char line[79]; StatsWriter w(line);
    w.text("Filename: "); w.text(newDiskName.text); w.put('_');
    messageText(slot,56,6,line);
    if (createTapeOpen) messageText(slot,80,7,"MZT / append to SD / mount RW");
    else messageText(slot,80,7,newDiskLayout==mz2000::NewDiskLayout::DiskBasic
        ? "Format: MZ Disk BASIC (Tab to change)" : "Format: Blank (Tab to change)");
    if (!createTapeOpen) messageText(slot,88,7,"D88 / 2D / 320 KiB data / mount RW");
    messageText(slot,96,7,createTapeOpen?"A-Z, 0-9, - and _; .mzt is appended automatically":"A-Z, 0-9, - and _; .d88 is appended automatically");
    messageText(slot,112,7,"Existing files are never overwritten");
    browserText(slot,152,6,"",newDiskStatus);
    messageText(slot,184,7,"Enter: create and insert without reset   Esc/F10: cancel");
    queue_add_blocking(&readyFrames,&slot);
}
void drawDelete() {
    uint8_t slot;
    queue_remove_blocking(&freeFrames, &slot);
    statsDrawn[slot] = false;
    std::memset(frames[slot], 0, sizeof frames[slot]);
    messageText(slot, 0, 6, "DELETE FILE FROM SD?");
    // Show the entire target path, without the list's middle ellipsis.
    char path[mz2000::TapeBrowser::PathCapacity];
    if (browser.selectedFilePath(path)) {
        const char* p = path + 2;
        for (unsigned y = 24; *p; y += 8) {
            char line[77];
            unsigned n = 0;
            while (*p && n < sizeof line - 1) {
                const unsigned char c = *p++;
                line[n++] = c >= 32 && c <= 126 ? char(c) : '?';
            }
            line[n] = '\0';
            messageText(slot, y, 7, line);
        }
    }
    messageText(slot, 112, 7, "This permanently removes the file from the SD card.");
    messageText(slot, 128, 7, "Mounted media must be ejected first (D/E).");
    messageText(slot, 184, 6, "Enter: delete permanently    Esc/F10: cancel");
    queue_add_blocking(&readyFrames, &slot);
}
void openBrowser(const char* status) {
    browserOpen = true;
    helpOpen = false;
    machine.releaseKeys();
    browserStatus = readBrowserPage() ? status : "Cannot read directory; R to retry or Backspace";
    drawBrowser();
}
void closeBrowser(bool reset) {
    if (snapshotFaulted && !reset) {
        browserStatus=Snapshot::message(Snapshot::Result::Partial,Snapshot::Action::Load);
        drawBrowser(); return;
    }
    if (reset) { machine.powerOn(); cpu.reset(); restartTiming = true; snapshotFaulted=false; }
    browserOpen = false;
    helpOpen = false;
    suppressGuest = true;
    machine.releaseKeys();
    // Both slots may have held a menu; restore all guest rows on reuse.
    machine.invalidateVideo();
    render();
}
void requestSnapshot(Snapshot::Action action,unsigned slot,const char* path=nullptr) {
    snapshotPending=action;
    snapshotSlot=slot;
    snapshotFromBrowser=browserOpen;
    snapshotPath[0]='\0';
    if(path) std::strcpy(snapshotPath,path); // browser.join checked capacity
    snapshotDeadline=time_us_64()+3000000u;
    machine.releaseKeys(); suppressGuest=true;
}
void finishSnapshot(Snapshot::Result result) {
    const auto action=snapshotPending;
    const bool named=snapshotPath[0]!=0;
    snapshotPending=Snapshot::Action::None;
    snapshotClockReset=true;
    if(result==Snapshot::Result::Partial) snapshotFaulted=true;
    if(result==Snapshot::Result::Ok && action==Snapshot::Action::Load) {
        snapshotFaulted=false; restartTiming=true;
    }
    suppressGuest=true;
    machine.releaseKeys();
    StatsWriter notice(snapshotNotice);
    if(!named) { notice.text("Slot "); notice.number(snapshotSlot); notice.text(": "); }
    notice.text(Snapshot::message(result,action));
    if(snapshotFaulted || (snapshotFromBrowser && !(named && result==Snapshot::Result::Ok))) {
        snapshotNoticeUntil=0;
        // Rescan after saving so the newly created MZS is immediately visible.
        openBrowser(snapshotNotice);
    } else {
        snapshotNoticeUntil=time_us_64()+2000000u;
        if(browserOpen) closeBrowser(false);
        else render();
    }
}
// At a run() boundary, on core 0. Only a pending request pays for readiness
// polling. Never force an incomplete disk/cassette write to complete.
bool serviceSnapshot() {
    if(snapshotPending==Snapshot::Action::None) return false;
    const auto ready=Snapshot::ready(machine);
    if(ready==Snapshot::Result::Busy && !snapshotFaulted && time_us_64()<snapshotDeadline) {
        if(browserOpen) closeBrowser(false);
        return false;
    }
    if(ready!=Snapshot::Result::Ok) { finishSnapshot(ready); return true; }
    finishSnapshot(Snapshot::execute(snapshotPending,machine,cpu,tapeFile,tapeFileOpen,diskFile,diskFileOpen,
        snapshotSlot,snapshotPath[0]?snapshotPath:nullptr));
    return true;
}
bool held(uint8_t key) { return ps2Report.has(key) || usbReport.has(key); }
bool anyGuestKey() {
    if (ps2Report.modifiers || usbReport.modifiers) return true;
    for (auto k : ps2Report.keys) if (k) return true;
    for (auto k : usbReport.keys) if (k) return true;
    return false;
}
enum BrowserKey : uint32_t { Up=1, Down=2, PgUp=4, PgDown=8, Parent=16,
    Enter=32, Escape=64, Eject=128, Refresh=256, EjectDisk=512,
    Drive1=1024, Drive2=2048, Drive3=4096, Drive4=8192, NewDisk=16384, DeleteFile=32768, BlankTape=65536,
    Help=131072, TapeHome=262144, TapeEnd=524288, TapePrev=1048576, TapeNext=2097152 };
uint32_t browserKeys() {
    const auto bit = [](bool down, BrowserKey key) { return down ? uint32_t(key) : 0u; };
    return bit(held(0x52), Up) | bit(held(0x51), Down) |
        bit(held(0x4b), PgUp) | bit(held(0x4e), PgDown) |
        bit(held(0x2a) || held(0x50), Parent) |
        bit(held(0x28) || held(0x58), Enter) | bit(held(0x29), Escape) |
        bit(held(0x08), Eject) | bit(held(0x15), Refresh) |
        bit(held(0x07), EjectDisk) |
        bit(held(0x1e), Drive1) | bit(held(0x1f), Drive2) |
        bit(held(0x20), Drive3) | bit(held(0x21), Drive4) |
        bit(held(0x11), NewDisk) | bit(held(0x4c), DeleteFile) |
        bit(held(0x05), BlankTape) | bit(held(0x3a), Help) |
        bit(held(0x4a), TapeHome) | bit(held(0x4d), TapeEnd) |
        bit(held(0x2f), TapePrev) | bit(held(0x30), TapeNext);
}
void handleBrowser(uint32_t edges) {
    if (!edges) return;
    if (edges & Escape) { closeBrowser(false); return; }
    if (edges & Help) { helpOpen=true; drawHelp(); return; }
    browserStatus = "";
    bool scan = false;
    if (edges & (TapeHome | TapeEnd | TapePrev | TapeNext)) {
        using Tape=mz2000::Tape;
        const auto action=(edges & TapeHome)?Tape::Seek::Home:
            (edges & TapeEnd)?Tape::Seek::End:
            (edges & TapePrev)?Tape::Seek::Previous:Tape::Seek::Next;
        switch(machine.tape().seek(action)) {
        case Tape::SeekResult::Ok: break;
        case Tape::SeekResult::NoTape: browserStatus="No cassette inserted"; break;
        case Tape::SeekResult::Recording: browserStatus="Stop recording in guest first"; break;
        case Tape::SeekResult::IoError: browserStatus="Tape SD error; remount cassette"; break;
        }
    }
    else if (edges & (Drive1 | Drive2 | Drive3 | Drive4)) {
        for (unsigned drive=0; drive<DriveCount; ++drive)
            if (edges & (Drive1 << drive)) { selectedDrive=drive; break; }
    }
    else if (edges & BlankTape) {
        if (machine.tape().recording()) browserStatus="Stop recording in guest first";
        else {
            newDiskName.reset(); newDiskStatus=""; newDiskOpen=true; createTapeOpen=true;
            oldNamePs2=ps2Report; oldNameUsb=usbReport;
            drawNewDisk(); return;
        }
    }
    else if (edges & NewDisk) {
        newDiskName.reset(); newDiskStatus=""; newDiskOpen=true; createTapeOpen=false;
        newDiskLayout=mz2000::NewDiskLayout::Blank;
        oldNamePs2=ps2Report; oldNameUsb=usbReport; // do not type the opening N
        drawNewDisk(); return;
    }
    else if (edges & DeleteFile) {
        char path[mz2000::TapeBrowser::PathCapacity];
        if (browser.selectedFilePath(path)) {
            deleteOpen = true; drawDelete(); return;
        }
        browserStatus = "Select a media file (not a directory)";
    }
    else if (edges & Parent) scan = browser.parent();
    else if (edges & Refresh) scan = true;
    else if (edges & Eject) {
        if (machine.tape().recording())
            browserStatus="Stop recording in guest first";
        else ejectTape();
    }
    else if (edges & EjectDisk) { ejectDisk(selectedDrive); }
    else if (edges & PgUp) scan = browser.prevPage();
    else if (edges & PgDown) scan = browser.nextPage();
    else if (edges & Up) {
        if (browser.selected) --browser.selected;
        else if (browser.prevPage()) { scan = true; browser.selected = mz2000::TapeBrowser::Rows - 1; }
    } else if (edges & Down) {
        if (browser.selected + 1 < browser.count) ++browser.selected;
        else scan = browser.nextPage();
    } else if ((edges & Enter) && browser.count) {
        const auto& e = browser.entries[browser.selected];
        if (e.directory) {
            scan = browser.enter(e.name);
            if (!scan) browserStatus = "Directory path too long";
        } else {
            char path[mz2000::TapeBrowser::PathCapacity];
            if (!browser.join(path, e.name)) browserStatus = "File path too long";
            else if (mz2000::TapeBrowser::stateName(e.name)) {
                requestSnapshot(Snapshot::Action::Load,0,path);
                return;
            } else if(snapshotFaulted) {
                browserStatus=Snapshot::message(Snapshot::Result::Partial,Snapshot::Action::Load);
            } else {
                const bool disk = mz2000::TapeBrowser::diskName(e.name);
                const bool dat = mz2000::TapeBrowser::datName(e.name);
                const bool reset = held(0xe1) || held(0xe5);
                const bool direct = !disk && !dat && (held(0xe2) || held(0xe6));
                const auto format = mz2000::TapeBrowser::rawDiskName(e.name) ?
                    mz2000::D88::Format::Raw2D : mz2000::TapeBrowser::dskName(e.name) ?
                    mz2000::D88::Format::Dsk : mz2000::D88::Format::D88;
                const bool write = held(0xe0) || held(0xe4);
                switch (dat ? loadDat(path) : disk ? loadDisk(path, selectedDrive, format, write) : loadTape(path, direct, write)) {
                case TapeLoad::Ok:
                    // Normal insertion resumes the running guest. Only an
                    // explicit Shift requests IPL reset; DAT already booted.
                    closeBrowser(!dat && !direct && reset); return;
                case TapeLoad::Missing: browserStatus = "File disappeared; R to refresh"; break;
                case TapeLoad::Invalid: browserStatus = dat ? "DAT must contain 1-64000 bytes" : disk ? "Invalid D88/DSK/2D disk image" : "Invalid MZT/MZF or too many records"; break;
                case TapeLoad::IoError: browserStatus = "SD I/O failed; inspect mounted media above"; break;
                case TapeLoad::Duplicate: browserStatus = "Disk image already mounted in another drive"; break;
                case TapeLoad::ReadOnly: browserStatus = "Write protected/unsupported RW; use Enter for RO"; break;
                case TapeLoad::NotExecutable: browserStatus = "Not a direct-boot binary; use Enter for cassette LOAD"; break;
                case TapeLoad::UnsavedTape: browserStatus = "Stop recording in guest first"; break;
                }
            }
        }
    }
    if (scan && !readBrowserPage()) browserStatus = "Cannot read directory; R to retry or Backspace";
    drawBrowser();
}
void handleNewDisk(uint32_t edges, bool cancel) {
    if (cancel || (edges & Escape)) {
        newDiskOpen=false; createTapeOpen=false; drawBrowser(); return;
    }
    if (edges & Enter) {
        char name[mz2000::NewDiskName::Capacity];
        char path[mz2000::TapeBrowser::PathCapacity];
        if (!newDiskName.filename(name,createTapeOpen)) newDiskStatus="Enter a name (1-48 letters, digits, - or _)";
        else if (!browser.join(path,name)) newDiskStatus="File path too long";
        else {
            switch (createTapeOpen?createNewTape(path):createNewDisk(path,name)) {
            case CreateDisk::Exists: newDiskStatus="File already exists; choose another name"; break;
            case CreateDisk::IoError: newDiskStatus="Cannot create/write disk on SD"; break;
            case CreateDisk::Partial: newDiskStatus="SD failure; incomplete file may remain"; break;
            case CreateDisk::Ok:
                newDiskOpen=false;
                if (createTapeOpen) {
                    createTapeOpen=false;
                    if (loadTape(path,false,true)==TapeLoad::Ok) { closeBrowser(false); return; }
                    readBrowserPage(); browserStatus="Cassette created, but mount failed; select it with Ctrl+Enter";
                    drawBrowser(); return;
                }
                if (loadDisk(path,selectedDrive,mz2000::D88::Format::D88,true)==TapeLoad::Ok) {
                    closeBrowser(false); return;
                }
                // A complete file is kept even if subsequent mounting fails.
                readBrowserPage(); browserStatus="Disk created, but mount failed; select it to retry";
                drawBrowser(); return;
            }
        }
        drawNewDisk();
    } else {
        const bool shift=held(0xe1)||held(0xe5);
        const bool modified=held(0xe0)||held(0xe4)||held(0xe2)||held(0xe6)||held(0xe3)||held(0xe7);
        bool changed=false;
        if (!modified) {
            auto edit=[&](uint8_t key) {
                if (oldNamePs2.has(key) || oldNameUsb.has(key)) return;
                if (key==0x2b && !createTapeOpen) { // Tab: toggle layout; not part of filename
                    newDiskLayout=newDiskLayout==mz2000::NewDiskLayout::Blank
                        ? mz2000::NewDiskLayout::DiskBasic : mz2000::NewDiskLayout::Blank;
                    changed=true;
                } else changed|=newDiskName.edit(key,shift);
            };
            for(auto k:ps2Report.keys) edit(k);
            for(auto k:usbReport.keys) if(!ps2Report.has(k)) edit(k);
        }
        if (changed) { newDiskStatus=""; drawNewDisk(); }
    }
    oldNamePs2=ps2Report; oldNameUsb=usbReport;
}
void handleDelete(uint32_t edges, bool cancel) {
    if (cancel || (edges & Escape)) {
        deleteOpen = false; browserStatus = "Delete cancelled"; drawBrowser(); return;
    }
    if (!(edges & Enter)) return;
    deleteOpen = false;
    char path[mz2000::TapeBrowser::PathCapacity];
    if (!browser.selectedFilePath(path)) browserStatus = "No valid media file selected";
    else {
        switch (deleteMedia(path)) {
        case DeleteMedia::Ok:
            browserStatus = "File deleted";
            if (browser.count == 1 && browser.prevPage())
                browser.selected = mz2000::TapeBrowser::Rows - 1;
            break;
        case DeleteMedia::Missing: browserStatus = "File disappeared"; break;
        case DeleteMedia::Protected: browserStatus = "File protected; not deleted"; break;
        case DeleteMedia::Mounted: browserStatus = "Eject mounted disk/tape before deleting"; break;
        case DeleteMedia::IoError: browserStatus = "SD error while deleting; inspect directory"; break;
        }
        if (!readBrowserPage()) browserStatus = "Cannot read directory; R to retry";
    }
    drawBrowser();
}
void inputTick() {
    tuh_task();
    ps2.tick();
    const bool reload = held(0x43), reset = held(0x44), mode = held(0x45);
    const bool reloadEdge = reload && !oldReload, resetEdge = reset && !oldReset;
    const bool modeEdge = mode && !oldMonitor;
    const bool statsKey = held(0x42) && (held(0xe0) || held(0xe4)); // Ctrl+F9
    const bool statsEdge = statsKey && !oldStatsKey;
    const bool ctrl=held(0xe0)||held(0xe4), alt=held(0xe2)||held(0xe6);
    const bool shift=held(0xe1)||held(0xe5), gui=held(0xe3)||held(0xe7);
    uint8_t fkeys=0;
    for(unsigned i=0;i<mz2000::QuickStatePaths::Count;++i)
        if(held(uint8_t(0x3a+i))) fkeys|=uint8_t(1u<<i);
    const auto quick=snapshotKeys.update(fkeys,ctrl,alt,shift,gui);
    const bool tapeMonitorKey=held(0x41) && ctrl && shift && !alt && !gui; // Ctrl+Shift+F8
    const bool tapeMonitorEdge = tapeMonitorKey && !oldTapeMonitorKey;
    oldTapeMonitorKey = tapeMonitorKey;
    const uint32_t keys = browserKeys(), edges = keys & ~oldBrowserKeys;
    oldBrowserKeys = keys;
    oldStatsKey = statsKey;
    oldReload = reload; oldReset = reset; oldMonitor = mode;
    if (held(0x4c) && (held(0xe0) || held(0xe4)) && (held(0xe2) || held(0xe6))) {
        watchdog_reboot(0, 0, 0);
        while (true) tight_loop_contents();
    }
    if (snapshotPending!=Snapshot::Action::None) {
        machine.releaseKeys();
        if(reloadEdge || (edges & Escape)) {
            snapshotPending=Snapshot::Action::None;
            snapshotClockReset=true;
            openBrowser("Save/load cancelled; guest paused");
        }
        return;
    }
    // Host chords never enter the MZ keyboard matrix. Consume held chords
    // even after the request completes; do not re-trigger on modifier changes.
    if(quick.consume && running && !newDiskOpen && !deleteOpen && !helpOpen) {
        if(quick.slot && (!snapshotFaulted || quick.load))
            requestSnapshot(quick.load?Snapshot::Action::Load:Snapshot::Action::Save,quick.slot);
        machine.releaseKeys(); suppressGuest=true;
        return;
    }
    // A partially restored guest may browse for a different MZS, but may
    // not change media, save or resume until a successful load or reset.
    if (snapshotFaulted) {
        if(resetEdge) closeBrowser(true);
        else if(reloadEdge || (edges & Escape)) closeBrowser(false);
        else handleBrowser(edges & (Up|Down|PgUp|PgDown|Parent|Refresh|Enter));
        return;
    }
    if (newDiskOpen) { handleNewDisk(edges,reloadEdge); return; }
    if (deleteOpen) { handleDelete(edges,reloadEdge || resetEdge); return; }
    if (helpOpen) {
        if (reloadEdge || (edges & (Help | Escape))) {
            helpOpen=false; drawBrowser();
        }
        return; // Modal: do not execute guest reset, media or navigation keys.
    }
    if (tapeMonitorEdge) {
        machine.setTapeMonitor(!machine.tapeMonitor());
        machine.releaseKeys();
        suppressGuest = true;
        if (browserOpen) drawBrowser();
        return;
    }
    if (browserOpen) {
        if (reloadEdge) closeBrowser(false);
        else if (resetEdge) closeBrowser(true);
        else handleBrowser(edges);
        return;
    }
    if (reloadEdge) {
        if (!running) running = boot();
        else openBrowser();
        machine.releaseKeys();
        suppressGuest = true;
        return;
    }
    if (statsEdge) showStats = !showStats;
    if (running && resetEdge) { machine.powerOn(); cpu.reset(); restartTiming = true; }
    if (modeEdge) {
        monitor = monitor == Machine::Monitor::Green ? Machine::Monitor::Colour : Machine::Monitor::Green;
        machine.invalidateVideo();
    }
    if (suppressGuest) {
        machine.releaseKeys();
        if (!anyGuestKey()) suppressGuest = false;
        return;
    }
    mz2000::applyInput(machine, ps2Report, usbReport);
}
}
extern "C" const uint8_t* __not_in_flash_func(mz_video_acquire_frame)(void) {
    uint8_t next;
    if (queue_try_remove(&readyFrames, &next)) {
        const uint8_t previous = frontFrame;
        frontFrame = next;
        // All rows from the previous frame have already been encoded.
        queue_add_blocking(&freeFrames, &previous);
    }
    return &frames[frontFrame][0][0];
}
// Native USB host: one boot keyboard; merge its state with PS/2.
extern "C" void tuh_hid_mount_cb(uint8_t dev, uint8_t instance,
                                  const uint8_t*, uint16_t) {
    if (!usbDev && tuh_hid_interface_protocol(dev, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        usbDev = dev;
        usbInstance = instance;
        tuh_hid_receive_report(dev, instance);
    }
}
extern "C" void tuh_hid_umount_cb(uint8_t dev, uint8_t instance) {
    if (dev == usbDev && instance == usbInstance) { usbDev = 0; usbReport = {}; }
}
extern "C" void tuh_hid_report_received_cb(uint8_t dev, uint8_t instance,
                                            const uint8_t* data, uint16_t len) {
    if (dev != usbDev || instance != usbInstance) return;
    if (len == sizeof(hid_keyboard_report_t)) {
        hid_keyboard_report_t report;
        std::memcpy(&report, data, sizeof report);
        setReport(usbReport, report);
    }
    tuh_hid_receive_report(dev, instance);
}
int main() {
    vreg_disable_voltage_limit();
    vreg_set_voltage(VREG_VOLTAGE_1_50);
    sleep_ms(33);
    setFlashTiming(CPU_MHZ);
    set_sys_clock_khz(CPU_MHZ * 1000u, true);
    ps2.init_gpio();
    tuh_init(BOARD_TUH_RHPORT);
    queue_init(&freeFrames, sizeof(uint8_t), 1);
    queue_init(&readyFrames, sizeof(uint8_t), 1);
    const uint8_t back = 1;
    queue_add_blocking(&freeFrames, &back);
    multicore_launch_core1(videoCore);
    multicore_fifo_pop_blocking(); // framebuffer initialized by core1
    running = boot();
    startAudio();
    machine.setAudioSink(audioSinkSample);
    uint64_t deadline = time_us_64();
    unsigned frameTicks = 0;
    uint64_t statsSince = deadline;
    uint32_t measuredTicks = 0, maxRenderUs = 0, cpuUs = 0, renderUs = 0, resyncs = 0;
    uint32_t previousMissing = 0, previousDropped = 0, fill = 0;
    audioStats(&previousMissing, &previousDropped, &fill);
    bool wasBrowser = browserOpen;
    while (true) {
        inputTick();
        serviceSnapshot();
        // Menu time is not emulated time. HDMI will output silence when the
        // old ring contents drain; pause intervals are excluded from stats.
        if (browserOpen || wasBrowser || restartTiming || snapshotClockReset) {
            snapshotClockReset=false;
            deadline = statsSince = time_us_64();
            measuredTicks = maxRenderUs = cpuUs = renderUs = resyncs = 0;
            audioStats(&previousMissing, &previousDropped, &fill);
            if (restartTiming) { frameTicks = 0; restartTiming = false; }
        }
        wasBrowser = browserOpen;
        if (browserOpen) { sleep_ms(1); continue; }
        if (running && !snapshotFaulted) {
            unsigned budget = Machine::CpuHz / 1000;
            while (budget) {
                const unsigned remain = Machine::FrameTicks - frameTicks;
                unsigned n = budget < remain ? budget : remain;
                if(snapshotPending!=Snapshot::Action::None && n>128) n=128;
                const uint64_t cpuStart = time_us_64();
                cpu.run(n);
                cpuUs += uint32_t(time_us_64() - cpuStart);
                measuredTicks += n;
                budget -= n;
                frameTicks += n;
                if (frameTicks == Machine::FrameTicks) {
                    const uint64_t start = time_us_64();
                    render();
                    const uint32_t us = uint32_t(time_us_64() - start);
                    renderUs += us;
                    if (us > maxRenderUs) maxRenderUs = us;
                    frameTicks = 0;
                }
                if(snapshotPending!=Snapshot::Action::None) {
                    if(serviceSnapshot()) break;
                }
            }
        }
        if(browserOpen || snapshotClockReset) continue;
        deadline += 1000;
        uint64_t now = time_us_64();
        if (now - statsSince >= 1000000u) {
            uint32_t missing, dropped;
            audioStats(&missing, &dropped, &fill);
            const uint32_t elapsed = uint32_t(now - statsSince);
            const unsigned khz = unsigned(uint64_t(measuredTicks) * 1000u / elapsed);
            // Report actual ticks per wall-clock second, and counts over this interval.
            if (showStats) {
                StatsWriter a(statsLine1);
                a.text("Z80 "); a.number(khz);
                a.text(" kHz  Render max "); a.number(maxRenderUs);
                a.text(" us  Resync "); a.number(resyncs);
                a.text(" CPUms "); a.number(cpuUs / 1000u);
                StatsWriter b(statsLine2);
                b.text("PCM missing "); b.number(missing - previousMissing);
                b.text("  dropped "); b.number(dropped - previousDropped);
                b.text("  fill "); b.number(fill);
                b.text(" Renderms "); b.number(renderUs / 1000u);
                b.text("  Out "); b.text(audioOutputName());
                ++statsRevision;
            }
            previousMissing = missing;
            previousDropped = dropped;
            statsSince = now;
            measuredTicks = maxRenderUs = cpuUs = renderUs = resyncs = 0;
            now = time_us_64();
        }
        if (now < deadline) sleep_us(deadline - now);
        else if (now - deadline > 2000) { deadline = now; ++resyncs; }
    }
}
