// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include "TapeRecorder.h"

namespace mz2000 {
// Multi-record MZT/MZF cassette. SD images are RO; RAM media are append-only.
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
    const uint8_t* firstHeader() const { return count_ ? image_ : nullptr; }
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
                checksum(data + pos + HeaderSize, body)};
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
        inserted_ = false; image_ = nullptr; count_ = record_ = 0;
        writableImage_=nullptr; capacity_=imageSize_=0; dirty_=recording_=recArmed_=wdata_=false;
        recordResult_=TapeRecorder::Result::Idle;
        mode_ = Mode::Stop; seg_ = End; offset_ = index_ = 0; apssPending_ = 0;
    }
    void rewind() {
        if (recording_) { recording_=false; recordResult_=TapeRecorder::Result::Invalid; }
        recArmed_=wdata_=false;
        lines_ = 0xff;
        apssPending_ = 0;
        mode_ = Mode::Stop;
        record_ = 0;
        seg_ = count_ ? 0 : End;
        index_ = offset_ = 0;
        if (count_) { loadRecord(0); cachePulse(); }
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
    // The emulator's optional tape audio remains silent during all winding.
    bool monitorData() const { return playing() && !atEnd() && offset_ < high_; }
    uint8_t portB() const {
        if (!inserted_) return 0x38;
        // RAM media permit append only at EOT. A blank/appendable tape has
        // more physical tape left even though there are no more MZT records.
        const bool appendable = ramCassette() && atEnd() && capacity_-imageSize_ >= HeaderSize+1;
        return uint8_t((appendable ? 0 : 0x10) | ((!atEnd() || appendable) ? 8 : 0) |
                       (readData() ? 0x40 : 0));
    }
    void controls(uint8_t old, uint8_t value) {
        lines_ = value;
        if (!inserted_) return;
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
        if (rose & 1) startRewind((search & 1) != 0);
        else if (rose & 2) mode_ = atEnd() ? Mode::Stop :
            (search & 2) ? Mode::SearchForward : Mode::Forward;
        if (rose & 4) {
            if (recording_) return;
            if (recArmed_ && ramCassette() && atEnd()) {
                recorder_.begin(writableImage_+imageSize_,capacity_-imageSize_,wdata_);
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
        if (recording_) { recorder_.advance(ticks); sink(ticks,false); return; }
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
    enum class Mode : uint8_t { Stop, Play, Forward, Rewind, SearchForward, SearchRewind };
    struct Segment {
        const uint8_t* data;
        uint32_t pulses;
        unsigned bytes;
        uint16_t sum;
        bool bit;
    };
    static constexpr unsigned DataSegments = 14, End = 15;
    struct Record { uint32_t offset; uint16_t headerSum, bodySum; };
    Record records_[MaxSize / (HeaderSize + 1)]{};
    Segment segments_[End]{};
    const uint8_t* image_ = nullptr;
    unsigned count_ = 0, record_ = 0;
    unsigned imageSize_ = 0, capacity_ = 0;
    uint8_t* writableImage_ = nullptr;
    TapeRecorder recorder_;
    TapeRecorder::Result recordResult_ = TapeRecorder::Result::Idle;
    bool dirty_=false, recording_=false, recArmed_=false, wdata_=false;
    void stopRecording() {
        if (!recording_) return;
        recording_=false;
        recordResult_=recorder_.finish();
        if (recordResult_ != TapeRecorder::Result::Complete) return;
        const uint8_t* p=image_+imageSize_;
        records_[count_++]={imageSize_,checksum(p,HeaderSize),checksum(p+HeaderSize,bodySize(p))};
        imageSize_+=recorder_.size();
        loadRecord(count_-1); seg_=End; index_=offset_=0; dirty_=true;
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
    void addFileBlock(unsigned& n, const uint8_t* p, unsigned bytes,
                      unsigned leader, unsigned mark, uint16_t sum) {
        const Segment block{p, (bytes + 2) * 9 + 1, bytes, sum, false};
        segments_[n++] = {nullptr, leader, 0, 0, false};
        segments_[n++] = {nullptr, mark, 0, 0, true};
        segments_[n++] = {nullptr, mark, 0, 0, false};
        segments_[n++] = {nullptr, 1, 0, 0, true};
        segments_[n++] = block;
        segments_[n++] = {nullptr, 256, 0, 0, false};
        segments_[n++] = block;
    }
    void loadRecord(unsigned record) {
        record_ = record;
        const auto& r = records_[record];
        const uint8_t* p = image_ + r.offset;
        unsigned n = 0;
        addFileBlock(n, p, HeaderSize, 10000, 40, r.headerSum);
        addFileBlock(n, p + HeaderSize, bodySize(p), 11000, 20, r.bodySum);
        segments_[DataSegments] = {nullptr, 1, 0, 0, false};
    }
    void cachePulse() {
        if (seg_ == DataSegments) { high_ = 0; duration_ = GapTicks; return; }
        const auto& s = segments_[seg_];
        bool bit = s.bit;
        if (s.data) {
            const unsigned byte = index_ / 9, b = index_ % 9;
            if (!b) bit = true; // start pulse, including final long
            else {
                const unsigned v = byte < s.bytes ? s.data[byte] :
                    byte == s.bytes ? s.sum >> 8 : s.sum & 255;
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
