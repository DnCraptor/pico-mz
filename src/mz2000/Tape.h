// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include "TapeRecorder.h"

namespace mz2000 {
// Multi-record MZT/MZF cassette. File media use bounded I/O caches.
// All positions are in emulated Z80 T-states; no pre-expanded pulse buffer.
// Pulse format: nezipop/mzplayer js/tape.js, see stage1 MIT notice.
class Tape {
public:
    static constexpr unsigned HeaderSize = 128, MaxSize = 80 * 1024;
    static constexpr unsigned GapTicks = 4000000; // 1 second between records
    // The caller must provide a complete 128-byte header.
    static unsigned bodySize(const uint8_t* header) {
        return unsigned(header[0x12]) | (unsigned(header[0x13]) << 8);
    }
    // Direct launch is deliberately restricted to a self-contained binary
    // whose entry lies within its loaded body. The IPL aliases 8000h to
    // normal RAM 0000h; recognize the conventional 8000h/0000h boot header.
    struct Program { unsigned size; uint16_t load, entry; };
    static bool directProgram(const uint8_t* header, Program& program) {
        if (!header || header[0] != 1) return false;
        const unsigned size = bodySize(header);
        unsigned load = unsigned(header[0x14]) | (unsigned(header[0x15]) << 8);
        const unsigned entry = unsigned(header[0x16]) | (unsigned(header[0x17]) << 8);
        if (load == 0x8000 && entry == 0 && size <= 0x7fe0) load = 0;
        if (!size || size > 65536u - load || entry < load || entry >= load + size)
            return false;
        program = {size, uint16_t(load), uint16_t(entry)};
        return true;
    }
    const uint8_t* firstHeader() const { return count_ ? (reader_ ? firstHeader_ : image_) : nullptr; }
    bool readFirstBody(uint8_t* dst,unsigned n) {
        if (!count_ || n!=bodySize(firstHeader())) return false;
        return readAt(HeaderSize,dst,n);
    }
    using Reader=TapeRecorder::Reader;
    using Writer=TapeRecorder::Writer;
    using Resize=bool (*)(void*,uint32_t);
    using Sync=bool (*)(void*);
    static constexpr unsigned MaxRecords=MaxSize/(HeaderSize+1);
    enum class Mount { Ok, Invalid, IoError };
    // Caller keeps the file open. An empty file is a blank cassette.
    // Validate every record and compute checksums in bounded chunks.
    Mount insertFile(void* context,Reader read,uint32_t size,Writer write=nullptr,
                     Resize resize=nullptr,Sync sync=nullptr) {
        eject();
        if (!read || (write && (!resize || !sync))) return Mount::IoError;
        context_=context; reader_=read; writer_=write; resize_=resize; sync_=sync;
        imageSize_=size;
        uint32_t pos=0; unsigned count=0;
        uint8_t header[HeaderSize];
        while (pos<size) {
            if (count==MaxRecords || size-pos<=HeaderSize) { eject(); return Mount::Invalid; }
            if (!readAt(pos,header,sizeof header)) { eject(); return Mount::IoError; }
            const unsigned body=bodySize(header);
            if (!body || body>size-pos-HeaderSize) { eject(); return Mount::Invalid; }
            if (!count) for(unsigned i=0;i<HeaderSize;++i) firstHeader_[i]=header[i];
            uint16_t sum=0;
            for(unsigned done=0;done<body;) {
                unsigned n=body-done; if(n>sizeof cache_) n=sizeof cache_;
                if(!readAt(pos+HeaderSize+done,cache_,n)) { eject(); return Mount::IoError; }
                sum=uint16_t(sum+checksum(cache_,n)); done+=n;
            }
            records_[count++]={pos,checksum(header,sizeof header),sum,uint16_t(body)};
            pos+=HeaderSize+body;
        }
        count_=count; inserted_=true; rewind(); return Mount::Ok;
    }
    bool fileCassette() const { return reader_!=nullptr; }
    bool writable() const { return writableImage_ || (writer_ && !ioFault_); }
    bool ioFault() const { return ioFault_; }
    // The first file was consumed by direct loading. Stop at the beginning
    // of its trailing gap (or EOT for a single-file tape), not at its leader.
    void consumeFirstRecord() {
        rewind();
        if (!count_) return;
        seg_ = count_ > 1 ? DataSegments : End;
        if (!atEnd()) cachePulse();
    }
    // Caller owns the image; keep it unchanged until eject(). Build a compact
    // record index (including checksums) only at insertion, not during PLAY.
    bool insert(const uint8_t* data, size_t size) {
        eject();
        if (!data || size <= HeaderSize || size > MaxSize) return false;
        unsigned count = 0;
        for (size_t pos = 0; pos < size;) {
            if (size - pos <= HeaderSize) return false;
            const unsigned body = bodySize(data + pos);
            if (!body || body > size - pos - HeaderSize) return false;
            records_[count++] = {uint32_t(pos), checksum(data + pos, HeaderSize),
                checksum(data + pos + HeaderSize, body),uint16_t(body)};
            pos += HeaderSize + body;
        }
        image_ = data;
        imageSize_ = unsigned(size);
        count_ = count;
        inserted_ = true;
        rewind();
        return true;
    }
    // A new RAM cassette uses the same storage as the read-only image.
    bool blank(uint8_t* data, unsigned capacity) {
        if (!data || capacity < HeaderSize+1 || capacity > MaxSize) return false;
        eject(); image_ = data; writableImage_ = data; capacity_ = capacity;
        inserted_ = true; rewind(); return true;
    }
    bool ramCassette() const { return writableImage_ != nullptr; }
    bool recording() const { return recording_; }
    bool dirty() const { return dirty_; }
    const uint8_t* data() const { return image_; }
    unsigned size() const { return imageSize_; }
    void markSaved() { dirty_ = false; }
    TapeRecorder::Result recordResult() const { return recordResult_; }
    // 8255 port C: REC active low, WDATA on bit 7, including BSR writes.
    void setPC(uint8_t value) {
        recArmed_ = !(value & 0x40);
        wdata_ = (value & 0x80) != 0;
        if (recording_) {
            recorder_.write(wdata_);
            if (!recArmed_) stopRecording();
        }
    }
    void eject() {
        if (recording_) stopRecording(true);
        reader_=nullptr; writer_=nullptr; resize_=nullptr; sync_=nullptr; context_=nullptr;
        ioFault_=false; cacheLen_=0;
        inserted_ = false; image_ = nullptr; count_ = record_ = 0;
        writableImage_=nullptr; capacity_=imageSize_=0; dirty_=recording_=recArmed_=wdata_=false;
        recordResult_=TapeRecorder::Result::Idle;
        mode_ = Mode::Stop; seg_ = End; offset_ = index_ = 0; apssPending_ = 0;
    }
    void rewind() {
        if (recording_) stopRecording(true);
        recArmed_=wdata_=false;
        lines_ = 0xff;
        apssPending_ = 0;
        mode_ = Mode::Stop;
        record_ = 0;
        seg_ = count_ ? 0 : End;
        index_ = offset_ = 0;
        if (count_) { loadRecord(0); cachePulse(); }
    }
    // Host transport controls. Preserve the guest PPI levels; only the
    // mechanical position, motion and pending APSS button latch change.
    enum class Seek { Home, End, Previous, Next };
    enum class SeekResult { Ok, NoTape, Recording, IoError };
    // Zero-based record under the head (next record while in a gap).
    // recordCount() denotes EOT, including an inserted blank cassette.
    unsigned positionRecord() const {
        return atEnd() ? count_ : record_ + unsigned(seg_ == DataSegments);
    }
    SeekResult seek(Seek action) {
        if (!inserted_) return SeekResult::NoTape;
        if (recording_) return SeekResult::Recording;
        if (ioFault_) return SeekResult::IoError;
        unsigned target = positionRecord();
        switch (action) {
        case Seek::Home: target=0; break;
        case Seek::End: target=count_; break;
        case Seek::Previous: if (target) --target; break;
        case Seek::Next: if (target<count_) ++target; break;
        }
        mode_=Mode::Stop; apssPending_=0;
        index_=offset_=0;
        if (target==count_) {
            if (count_) loadRecord(count_-1); // REW from EOT uses last record
            seg_=End;
        } else {
            loadRecord(target); seg_=0; cachePulse();
        }
        return SeekResult::Ok;
    }
    // MZT name is a 17-byte field; CR terminates it. The UI uses an ASCII
    // font, so replace nonprintable/non-ASCII bytes rather than drawing them.
    // No change to the playback cache or transport on success or failure.
    bool recordName(unsigned record, char (&name)[18]) const {
        name[0]='\0';
        if (record>=count_ || ioFault_) return false;
        uint8_t raw[17];
        if (!readAt(records_[record].offset+1,raw,sizeof raw)) return false;
        unsigned n=0;
        for (;n<sizeof raw && raw[n]!=0x0d && raw[n];++n)
            name[n]=raw[n]>=32 && raw[n]<=126 ? char(raw[n]) : '?';
        while (n && name[n-1]==' ') --n;
        name[n]='\0';
        return true;
    }
    unsigned recordCount() const { return count_; }
    bool inserted() const { return inserted_; }
    bool playing() const { return mode_ == Mode::Play; }
    bool atEnd() const { return seg_ == End; }
    bool moving() const { return recording_ || mode_ != Mode::Stop; }
    // APSS-P engages the head during winding. The guest, not the deck,
    // detects the gap through PB6 and issues STOP (MZ-1Z001 at 04B1h).
    bool readData() const {
        return (playing() || mode_ == Mode::SearchForward || mode_ == Mode::SearchRewind) &&
            !atEnd() && offset_ < high_;
    }
    // Monitor WDATA during REC and RDATA during PLAY. Winding stays silent;
    // do not expose WDATA to the guest PB6 input.
    bool monitorData() const {
        return recording_ ? wdata_ : playing() && !atEnd() && offset_ < high_;
    }
    uint8_t portB() const {
        if (!inserted_ || ioFault_) return 0x38;
        // Writable media permit append only at EOT. A blank/appendable tape has
        // more physical tape left even though there are no more MZT records.
        const bool appendable = writable() && atEnd() && count_<MaxRecords && available()>=HeaderSize+1;
        return uint8_t((appendable ? 0 : 0x10) | ((!atEnd() || appendable) ? 8 : 0) |
                       (readData() ? 0x40 : 0));
    }
    void controls(uint8_t old, uint8_t value) {
        lines_ = value;
        if (!inserted_ || ioFault_) return;
        // Buttons act on release, but APSS preparation belongs to the press.
        // BASIC writes 7Fh (prepare), FDh (FF pressed, PA7 released), FFh.
        // Preserve the intent even though PA7 is already high on release.
        const uint8_t fell = uint8_t(old & ~value & 3);
        apssPending_ = uint8_t((apssPending_ & ~fell) |
            ((old & value & 0x80) ? 0 : fell));
        const uint8_t rose = uint8_t(~old & value);
        const uint8_t search = apssPending_ & rose;
        apssPending_ &= uint8_t(~rose);
        if (rose & 8) { stopRecording(); apssPending_ = 0; mode_ = Mode::Stop; return; }
        if (recording_ && (rose & 3)) stopRecording();
        if (ioFault_) return;
        if (rose & 1) startRewind((search & 1) != 0);
        else if (rose & 2) mode_ = atEnd() ? Mode::Stop :
            (search & 2) ? Mode::SearchForward : Mode::Forward;
        if (rose & 4) {
            if (recording_) return;
            if (recArmed_ && writable() && atEnd() && count_<MaxRecords && available()>=HeaderSize+1) {
                if (writer_) recorder_.beginFile(context_,reader_,writer_,imageSize_,available(),wdata_);
                else recorder_.begin(writableImage_+imageSize_,available(),wdata_);
                cacheLen_=0;
                recording_=true; recordResult_=TapeRecorder::Result::Active; mode_=Mode::Stop;
            } else mode_ = atEnd() ? Mode::Stop : Mode::Play;
        }
    }
    // Advance a constant-control interval. PLAY skips directly to pulse
    // boundaries; retain the existing exact single-step behavior for seeks.
    void advanceTicks(unsigned ticks) {
        if (recording_) { recorder_.advance(ticks); return; }
        while (ticks && mode_ != Mode::Stop) {
            if (mode_ == Mode::Play) {
                const unsigned remaining = duration_ - offset_;
                const unsigned n = ticks < remaining ? ticks : remaining;
                advance(n);
                ticks -= n;
            } else {
                tick();
                --ticks;
            }
        }
    }
    // Emit constant monitor audio intervals before advancing the tape clock.
    // PLAY splits at both edges of each pulse; seeking is silent, including the
    // tick on which a seek ends and automatic playback starts.
    template<class Sink> void advanceMonitored(unsigned ticks, Sink sink) {
        if (recording_) { sink(ticks, wdata_); recorder_.advance(ticks); return; }
        while (ticks) {
            if (mode_ == Mode::Stop) { sink(ticks, false); return; }
            if (mode_ == Mode::Play) {
                const bool high = monitorData();
                const unsigned remaining = (high ? high_ : duration_) - offset_;
                const unsigned n = ticks < remaining ? ticks : remaining;
                sink(n, high);
                advance(n);
                ticks -= n;
            } else {
                // Preserve the existing seek stepping, but batch silent PCM.
                unsigned n = 0;
                do { tick(); ++n; }
                while (n < ticks && mode_ != Mode::Play && mode_ != Mode::Stop);
                sink(n, false);
                ticks -= n;
            }
        }
    }
    void tick() {
        if (recording_) { recorder_.advance(1); return; }
        switch (mode_) {
        case Mode::Stop: return;
        case Mode::Play: advance(1); return;
        case Mode::SearchForward:
        case Mode::Forward: advance(8); return;
        case Mode::SearchRewind:
        case Mode::Rewind: retreat(8); return;
        }
    }
private:
    friend class TapeState;
    enum class Mode : uint8_t { Stop, Play, Forward, Rewind, SearchForward, SearchRewind };
    struct Segment {
        uint32_t data; // byte offset in image; UINT32_MAX for fixed pulses
        uint32_t pulses;
        unsigned bytes;
        uint16_t sum;
        bool bit;
    };
    static constexpr unsigned DataSegments = 14, End = 15;
    struct Record { uint32_t offset; uint16_t headerSum, bodySum, body; };
    Record records_[MaxRecords]{};
    void* context_=nullptr;
    Reader reader_=nullptr; Writer writer_=nullptr; Resize resize_=nullptr; Sync sync_=nullptr;
    bool ioFault_=false;
    uint8_t cache_[512]{}, firstHeader_[HeaderSize]{};
    uint32_t cachePos_=0; unsigned cacheLen_=0;
    unsigned available() const { return writer_ ? UINT32_MAX-imageSize_ : capacity_-imageSize_; }
    bool readAt(uint32_t pos,uint8_t* dst,unsigned n) const {
        if (pos>imageSize_ || n>imageSize_-pos) return false;
        if (reader_) return reader_(context_,pos,dst,n);
        for(unsigned i=0;i<n;++i) dst[i]=image_[pos+i];
        return true;
    }
    bool byteAt(uint32_t pos,uint8_t& v) {
        if (!reader_) { v=image_[pos]; return true; }
        if (!cacheLen_ || pos<cachePos_ || pos-cachePos_>=cacheLen_) {
            cachePos_=pos & ~uint32_t(511);
            cacheLen_=imageSize_-cachePos_;
            if(cacheLen_>sizeof cache_) cacheLen_=sizeof cache_;
            if(!readAt(cachePos_,cache_,cacheLen_)) {
                cacheLen_=0; ioFault_=true; mode_=Mode::Stop;
                recordResult_=TapeRecorder::Result::IoError; return false;
            }
        }
        v=cache_[pos-cachePos_]; return true;
    }
    Segment segments_[End]{};
    const uint8_t* image_ = nullptr;
    unsigned count_ = 0, record_ = 0;
    unsigned imageSize_ = 0, capacity_ = 0;
    uint8_t* writableImage_ = nullptr;
    TapeRecorder recorder_;
    TapeRecorder::Result recordResult_ = TapeRecorder::Result::Idle;
    bool dirty_=false, recording_=false, recArmed_=false, wdata_=false;
    void stopRecording(bool abort=false) {
        if (!recording_) return;
        recording_=false;
        recordResult_=abort ? TapeRecorder::Result::Invalid : recorder_.finish();
        if (writer_) {
            if (recordResult_==TapeRecorder::Result::Complete) {
                // Read the first header before publishing a new tape; it is
                // not yet part of the committed imageSize_.
                if ((!count_ && !reader_(context_,imageSize_,firstHeader_,HeaderSize)) || !sync_(context_))
                    recordResult_=TapeRecorder::Result::IoError;
            }
            if (recordResult_!=TapeRecorder::Result::Complete) {
                if (!resize_(context_,imageSize_) || !sync_(context_)) {
                    ioFault_=true; recordResult_=TapeRecorder::Result::IoError;
                }
                cacheLen_=0; return;
            }
        }
        if (recordResult_!=TapeRecorder::Result::Complete) return;
        const unsigned body=recorder_.size()-HeaderSize;
        records_[count_++]={imageSize_,recorder_.headerSum(),recorder_.bodySum(),uint16_t(body)};
        imageSize_+=recorder_.size(); cacheLen_=0;
        loadRecord(count_-1); seg_=End; index_=offset_=0; dirty_=!writer_;
    }
    unsigned segmentCount() const { return record_ + 1 < count_ ? End : DataSegments; }
    bool atStart() const { return !record_ && !seg_ && !index_ && !offset_; }
    Mode mode_ = Mode::Stop;
    bool inserted_ = false;
    uint8_t lines_ = 0xff, apssPending_ = 0;
    unsigned seg_ = End, index_ = 0, offset_ = 0;
    unsigned high_ = 667, duration_ = 1327;
    static uint16_t checksum(const uint8_t* p, unsigned n) {
        unsigned sum = 0;
        for (unsigned i = 0; i < n; ++i)
            for (unsigned b = 0; b < 8; ++b) sum += (p[i] >> b) & 1;
        return uint16_t(sum);
    }
    static void addFileBlock(Segment* segments, unsigned& n, uint32_t p, unsigned bytes,
                      unsigned leader, unsigned mark, uint16_t sum) {
        const Segment block{p, (bytes + 2) * 9 + 1, bytes, sum, false};
        segments[n++] = {UINT32_MAX, leader, 0, 0, false};
        segments[n++] = {UINT32_MAX, mark, 0, 0, true};
        segments[n++] = {UINT32_MAX, mark, 0, 0, false};
        segments[n++] = {UINT32_MAX, 1, 0, 0, true};
        segments[n++] = block;
        segments[n++] = {UINT32_MAX, 256, 0, 0, false};
        segments[n++] = block;
    }
    static void buildSegments(const Record& r, Segment* segments) {
        const uint32_t p = r.offset;
        unsigned n = 0;
        addFileBlock(segments, n, p, HeaderSize, 10000, 40, r.headerSum);
        addFileBlock(segments, n, p + HeaderSize, r.body, 11000, 20, r.bodySum);
        segments[DataSegments] = {UINT32_MAX, 1, 0, 0, false};
    }
    void loadRecord(unsigned record) {
        record_ = record;
        buildSegments(records_[record], segments_);
    }
    void cachePulse() {
        if (seg_ == DataSegments) { high_ = 0; duration_ = GapTicks; return; }
        const auto& s = segments_[seg_];
        bool bit = s.bit;
        if (s.data!=UINT32_MAX) {
            const unsigned byte = index_ / 9, b = index_ % 9;
            if (!b) bit = true; // start pulse, including final long
            else {
                uint8_t v;
                if (byte<s.bytes) { if (!byteAt(s.data+byte,v)) return; }
                else v=uint8_t(byte==s.bytes ? s.sum>>8 : s.sum);
                bit = ((v >> (8-b)) & 1) != 0;
            }
        }
        high_ = bit ? 1332 : 667;
        duration_ = bit ? 2662 : 1327;
    }
    void startRewind(bool search = false) {
        if (!count_) { mode_=Mode::Stop; return; }
        if (atStart()) {
            mode_ = (lines_ & 0x40) ? Mode::Stop : Mode::Play;
        } else mode_ = search ? Mode::SearchRewind : Mode::Rewind;
    }
    void advance(unsigned ticks) {
        offset_ += ticks;
        if (offset_ < duration_) return;
        offset_ -= duration_;
        if (++index_ == segments_[seg_].pulses) {
            ++seg_; index_ = 0;
            if (seg_ == segmentCount()) {
                if (record_ + 1 < count_) { loadRecord(record_ + 1); seg_ = 0; }
                else seg_ = End;
            }
        }
        if (atEnd()) {
            offset_ = 0;
            if (mode_ == Mode::Play && !(lines_ & 0x20)) startRewind();
            else mode_ = Mode::Stop;
        } else cachePulse();
    }
    void retreat(unsigned ticks) {
        if (offset_ >= ticks) {
            offset_ -= ticks;
            if (atStart()) startRewind();
            return;
        }
        const unsigned rest = ticks - offset_;
        if (!index_) {
            if (atEnd()) seg_ = DataSegments - 1;
            else if (!seg_) {
                if (!record_) { offset_ = 0; startRewind(); return; }
                loadRecord(record_ - 1);
                seg_ = DataSegments; // the preceding inter-record silence
            } else --seg_;
            index_ = segments_[seg_].pulses;
        }
        --index_;
        cachePulse();
        offset_ = duration_ - rest;
    }
};
}
