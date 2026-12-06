// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>

namespace mz2000 {
// D88, CPC/Extended DSK and headerless 2D. All drives share one track cache.
// Existing sectors and fixed-size standard MFM tracks may be written through a bounded writer.
// D88 offsets and CHRN fields are stored in on-disk order; the inverted
// MZ CPU bus is handled by Fdc, not by the image reader.
class D88 {
public:
    static constexpr unsigned TrackCount = 164, HeaderSize = 0x2b0, CacheSize = 8192;
    using Reader = bool (*)(void*, uint32_t, uint8_t*, unsigned);
    using Writer = bool (*)(void*, uint32_t, const uint8_t*, unsigned);
    enum class Mount { Ok, Invalid, IoError };
    enum class Format { D88, Raw2D, Dsk };
    static constexpr unsigned RawTracks=80, RawSectors=16, RawSectorBytes=256;
    static constexpr unsigned RawTrackBytes=RawSectors*RawSectorBytes, RawSize=RawTracks*RawTrackBytes;
    static constexpr unsigned MfmTrackBytes=6250; // 250 kbit/s, 300 rpm
    static constexpr unsigned StandardTrackBytes=RawSectors*(16+RawSectorBytes);
    static constexpr unsigned FormatInputOffset=CacheSize-MfmTrackBytes;
    struct Sector {
        const uint8_t* header;
        const uint8_t* data() const { return header + 16; }
        unsigned size() const { return le16(header + 14); }
    };
    struct Cache {
        const D88* owner = nullptr;
        unsigned track = TrackCount, count = 0;
        uint8_t bytes[CacheSize]{};
        void invalidate() { owner = nullptr; track = TrackCount; count = 0; }
        void invalidate(const D88* disk) { if (owner == disk) invalidate(); }
        Sector sector(unsigned index) const {
            if (index >= count) return {nullptr};
            const uint8_t* p = bytes;
            while (index--) p += 16 + le16(p + 14);
            return {p};
        }
    };
    void eject() { reader_ = nullptr; writer_ = nullptr; fileSize_=0; writeFault_=false; }
    uint32_t fileSize() const { return inserted() ? fileSize_ : 0; }
    bool inserted() const { return reader_ != nullptr; }
    bool writable() const { return inserted() && writer_; }
    bool supportsDeletedWrite() const { return format_ != Format::Raw2D; }
    Mount mount(Reader reader, void* context, uint32_t size, Format format = Format::D88,
                Writer writer = nullptr) {
        eject();
        if (!reader) return Mount::Invalid;
        fileSize_ = size; // physical container, including read-only trailing bytes
        format_ = format;
        if (format == Format::Raw2D) {
            if (size != RawSize) return Mount::Invalid;
            size_=size; context_=context; reader_=reader; writer_=writer;
            return Mount::Ok;
        }
        if (format == Format::Dsk) {
            const auto result = mountDsk(reader, context, size);
            if (result == Mount::Ok) writer_ = writer;
            return result;
        }
        if (size < HeaderSize) return Mount::Invalid;
        uint8_t h[HeaderSize];
        if (!reader(context, 0, h, sizeof h)) return Mount::IoError;
        // 2D and 2DD use the same logical CHRN/track layout here. Keep
        // the declared disk boundary separate from the physical file size:
        // some dumps have redundant trailing tracks or another disk appended.
        // Only the first declared disk is exposed; such files stay read-only.
        const uint32_t diskSize = le32(h + 0x1c);
        if ((h[0x1b] != 0 && h[0x1b] != 0x10) ||
            diskSize < HeaderSize || diskSize > size) return Mount::Invalid;
        const bool trailing = diskSize != size;
        bool any = false;
        for (unsigned i = 0; i < TrackCount; ++i) {
            const uint32_t o = le32(h + 0x20 + i * 4);
            if (o && (o < HeaderSize || o > diskSize - 16)) return Mount::Invalid;
            offsets_[i] = o;
            any |= o != 0;
        }
        if (!any) return Mount::Invalid;
        for (unsigned i = 0; i < TrackCount; ++i) if (offsets_[i]) {
            uint32_t end = diskSize;
            for (unsigned j = 0; j < TrackCount; ++j) if (i != j && offsets_[j]) {
                if (offsets_[i] == offsets_[j]) return Mount::Invalid;
                if (offsets_[j] > offsets_[i] && offsets_[j] < end) end = offsets_[j];
            }
            const uint32_t span = end - offsets_[i];
            if (span < 16 || span > CacheSize) return Mount::Invalid;
            // Before accepting extra file bytes, verify that the final track
            // fits entirely inside the declared boundary. A truncated sector
            // must not be mistaken for a legitimate trailing-data dump.
            if (trailing && end == diskSize) {
                uint8_t sh[16];
                uint32_t pos = offsets_[i];
                unsigned count = 0;
                for (unsigned k = 0; k == 0 || k < count; ++k) {
                    if (diskSize-pos < sizeof sh) return Mount::Invalid;
                    if (!reader(context,pos,sh,sizeof sh)) return Mount::IoError;
                    if (!k) {
                        count = le16(sh+4);
                        if (!count || count > span/16) return Mount::Invalid;
                    }
                    const unsigned len = le16(sh+14);
                    if (le16(sh+4) != count || len > diskSize-pos-sizeof sh)
                        return Mount::Invalid;
                    pos += sizeof sh + len;
                }
            }
        }
        size_ = diskSize; context_ = context; reader_ = reader;
        if (!h[0x1a] && !trailing) writer_ = writer; // protect ambiguous containers
        return Mount::Ok;
    }
    // Sector headers are validated on first use of the track. No pointer is
    // returned for a malformed track; partial reads never become cache hits.
    bool track(unsigned index, Cache& cache) const {
        if (!inserted() || index >= TrackCount) return false;
        if (format_ == Format::Raw2D ? index >= RawTracks : !offsets_[index]) return false;
        if (cache.owner == this && cache.track == index) return true;
        cache.invalidate();
        if (format_ == Format::Raw2D) {
            if (!reader_(context_, index * RawTrackBytes, cache.bytes, RawTrackBytes)) return false;
            // Expand in place, backwards, to the common D88 sector layout.
            // Raw 2D stores physical side 0 then side 1, sectors 1..16.
            for (unsigned i=RawSectors; i--;) {
                auto* h=cache.bytes + i*(16+RawSectorBytes);
                std::memmove(h+16, cache.bytes+i*RawSectorBytes, RawSectorBytes);
                std::memset(h, 0, 16);
                h[0]=uint8_t(index/2); h[1]=uint8_t(index&1); h[2]=uint8_t(i+1); h[3]=1;
                h[4]=RawSectors; h[14]=0; h[15]=1;
            }
            cache.count=RawSectors; cache.track=index; cache.owner=this;
            return true;
        }
        const uint32_t start = offsets_[index];
        uint32_t end = size_;
        for (auto o : offsets_) if (o > start && o < end) end = o;
        const unsigned span = end - start;
        if (format_ == Format::Dsk) return trackDsk(index, start, span, cache);
        if (span > CacheSize || !reader_(context_, start, cache.bytes, span)) return false;
        const unsigned n = le16(cache.bytes + 4);
        if (!n || n > span / 16) return false;
        unsigned p = 0;
        for (unsigned i = 0; i < n; ++i) {
            if (p > span - 16 || le16(cache.bytes + p + 4) != n) return false;
            const unsigned len = le16(cache.bytes + p + 14);
            if (len > span - p - 16) return false;
            p += 16 + len;
        }
        cache.count = n; cache.track = index; cache.owner = this;
        return true;
    }
    // Only the completed sector is committed; the FDC stages its bytes in
    // the existing track cache. The writer must flush before reporting success.
    bool writeSector(Cache& cache, uint8_t* h, bool deleted) {
        if (!writable() || cache.owner != this || cache.track >= TrackCount) return false;
        const unsigned len = le16(h+14);
        uint32_t offset;
        const uint8_t* src;
        unsigned n;
        if (format_ == Format::Raw2D) {
            if (deleted || len != RawSectorBytes || !h[2] || h[2] > RawSectors) return false;
            offset = cache.track * RawTrackBytes + (h[2]-1u)*RawSectorBytes;
            src = h+16; n = len;
        } else if (format_ == Format::D88) {
            // The actual physical record offset, not CHRN (IDs can repeat).
            offset = offsets_[cache.track] + uint32_t(h-cache.bytes);
            h[7] = deleted ? 0x10 : 0;
            h[8] = 0; // a successful write regenerates the data CRC
            src = h; n = 16+len;
        } else if (format_ == Format::Dsk) {
            // DSK stores the sector descriptors in the track header, followed
            // by payloads in descriptor order. Bytes 9..11 of the synthetic
            // cache header retain ST1, ST2 and the physical descriptor index.
            const unsigned index = h[11];
            const uint32_t start = offsets_[cache.track];
            offset = start + 256u + uint32_t(h-cache.bytes) - 16u*index;
            const uint8_t flags[2] = {uint8_t(h[9] & ~0x20u),
                uint8_t((h[10] & ~0x60u) | (deleted ? 0x40u : 0))};
            // Commit data first, then update only the two affected status
            // bytes if necessary. Never rewrite the CHRN/length or padding.
            if (!commit(cache, offset, h+16, len)) return false;
            if ((flags[0] != h[9] || flags[1] != h[10]) &&
                !commit(cache, start+0x18u+8u*index+4u, flags, sizeof flags)) return false;
            h[7] = deleted ? 0x10 : 0;
            h[8] = 0;
            h[9] = flags[0]; h[10] = flags[1];
            return true;
        } else return false;
        return commit(cache, offset, src, n);
    }
    // Format an already allocated 16x256 MFM track. Do not relocate tracks,
    // extend an image or overwrite an unallocated EDSK/D88 track.
    bool canFormat(unsigned index) const {
        if (!writable() || index >= TrackCount) return false;
        if (format_ == Format::Raw2D) return index < RawTracks;
        const uint32_t start=offsets_[index];
        if (!start) return false;
        uint32_t end=size_;
        for (auto o : offsets_) if (o > start && o < end) end=o;
        return end-start == StandardTrackBytes;
    }
    // Raw Write Track tokens were staged at the end of the shared cache.
    // Validate all ID/data fields before a single bounded, flushed write.
    // The input lives 1942 bytes above the output; even a minimum-length
    // 270-token record cannot overlap the unread input for 16 records.
    bool formatTrack(unsigned index, Cache& cache, unsigned tokens) {
        cache.invalidate();
        if (!canFormat(index) || tokens > MfmTrackBytes) return false;
        const uint8_t* input=cache.bytes+FormatInputOffset;
        unsigned p=0, seen=0;
        auto mark=[&]() -> uint8_t {
            unsigned sync=0;
            while (p<tokens) {
                const uint8_t b=input[p++];
                if (b==0xf5) { ++sync; continue; }
                if (sync>=3 && (b==0xfe || b==0xfb || b==0xf8)) return b;
                sync=0;
            }
            return 0;
        };
        for (unsigned i=0;i<RawSectors;++i) {
            if (mark()!=0xfe || tokens-p<5) return false;
            const uint8_t c=input[p++], h=input[p++], r=input[p++], n=input[p++];
            if (input[p++]!=0xf7 || c!=index/2 || h!=(index&1) ||
                !r || r>RawSectors || n!=1 || (seen & (1u<<(r-1)))) return false;
            seen |= 1u<<(r-1);
            const uint8_t dam=mark();
            if ((dam!=0xfb && dam!=0xf8) || (dam==0xf8 && format_==Format::Raw2D) ||
                tokens-p<RawSectorBytes+1 || input[p+RawSectorBytes]!=0xf7) return false;
            // Special write-track tokens in payload are not literal bytes.
            // Do not silently produce a sector with an altered CRC or length.
            for (unsigned j=0;j<RawSectorBytes;++j)
                if (input[p+j]>=0xf5 && input[p+j]<=0xf7) return false;
            auto* dst=cache.bytes+i*(16+RawSectorBytes);
            std::memcpy(dst+16,input+p,RawSectorBytes);
            std::memset(dst,0,16);
            dst[0]=c; dst[1]=h; dst[2]=r; dst[3]=n; dst[4]=RawSectors;
            dst[7]=dam==0xf8 ? 0x10 : 0; dst[15]=1;
            p+=RawSectorBytes+1;
        }
        if (mark()) return false; // extra address mark / seventeenth sector
        if (format_==Format::D88)
            return commit(cache,offsets_[index],cache.bytes,StandardTrackBytes);
        if (format_==Format::Raw2D) {
            // RAW stores sectors by R rather than rotational order. Sort the
            // 16 staged records in place, then remove their synthetic headers.
            for (unsigned i=0;i<RawSectors;++i) {
                auto* a=cache.bytes+i*(16+RawSectorBytes);
                while (a[2]!=i+1) {
                    auto* b=cache.bytes+(a[2]-1u)*(16+RawSectorBytes);
                    for (unsigned j=0;j<16+RawSectorBytes;++j) {
                        const uint8_t tmp=a[j]; a[j]=b[j]; b[j]=tmp;
                    }
                }
            }
            for (unsigned i=0;i<RawSectors;++i)
                std::memmove(cache.bytes+i*RawSectorBytes,
                    cache.bytes+i*(16+RawSectorBytes)+16,RawSectorBytes);
            return commit(cache,index*RawTrackBytes,cache.bytes,RawTrackBytes);
        }
        // Standard/Extended DSK with the same allocated track size. Build
        // the track descriptor and compact payload, keeping physical order.
        uint8_t header[256]{};
        std::memcpy(header,"Track-Info\r\n",12);
        header[0x10]=uint8_t(index/2); header[0x11]=uint8_t(index&1);
        header[0x12]=1; header[0x13]=2; // 250 kbit/s, MFM
        header[0x14]=1; header[0x15]=RawSectors; header[0x16]=0x36; header[0x17]=0xe5;
        for (unsigned i=0;i<RawSectors;++i) {
            auto* src=cache.bytes+i*(16+RawSectorBytes);
            auto* id=header+0x18+8*i;
            std::memcpy(id,src,4);
            id[5]=src[7]?0x40:0;
            id[7]=1; // actual length 256 (also valid for standard DSK)
            std::memmove(cache.bytes+i*RawSectorBytes,src+16,RawSectorBytes);
        }
        std::memmove(cache.bytes+256,cache.bytes,RawTrackBytes);
        std::memcpy(cache.bytes,header,sizeof header);
        return commit(cache,offsets_[index],cache.bytes,StandardTrackBytes);
    }
private:
    friend class FdcState;
    bool commit(Cache& cache, uint32_t offset, const uint8_t* src, unsigned n) {
        if (offset > size_ || n > size_-offset || !writer_(context_, offset, src, n)) {
            // A short/failed write is not a successful cached update. Further
            // writes require remounting, and the next read reloads the image.
            writer_ = nullptr;
            writeFault_ = true;
            cache.invalidate();
            return false;
        }
        return true;
    }
    static unsigned le16(const uint8_t* p) { return p[0] | (unsigned(p[1]) << 8); }
    static uint32_t le32(const uint8_t* p) { return le16(p) | (uint32_t(le16(p+2)) << 16); }
    Reader reader_ = nullptr;
    Writer writer_ = nullptr;
    void* context_ = nullptr;
    uint32_t size_ = 0, fileSize_ = 0, offsets_[TrackCount]{};
    Format format_ = Format::D88;
    bool extended_ = false, writeFault_ = false;

    Mount mountDsk(Reader reader, void* context, uint32_t size) {
        constexpr unsigned Header = 256;
        uint8_t h[Header];
        if (size < Header) return Mount::Invalid;
        if (!reader(context, 0, h, Header)) return Mount::IoError;
        extended_ = std::memcmp(h, "EXTENDED CPC DSK File\r\nDisk-Info\r\n", 34) == 0;
        if (!extended_ && std::memcmp(h, "MV - CPCEMU Disk-File\r\nDisk-Info\r\n", 34))
            return Mount::Invalid;
        const unsigned cylinders=h[0x30], sides=h[0x31];
        if (!cylinders || cylinders > TrackCount/2 || (sides != 1 && sides != 2))
            return Mount::Invalid;
        const unsigned fixed=le16(h+0x32);
        if (!extended_ && fixed < Header) return Mount::Invalid;
        if (extended_ && cylinders*sides > Header-0x34) return Mount::Invalid;
        for (auto& o : offsets_) o=0;
        uint32_t pos=Header;
        bool any=false;
        for (unsigned c=0;c<cylinders;++c) for (unsigned side=0;side<sides;++side) {
            const unsigned span=extended_ ? unsigned(h[0x34+c*sides+side])*256u : fixed;
            if (!span) continue; // EDSK unformatted track occupies no bytes
            if (span < Header || span > size-pos) return Mount::Invalid;
            offsets_[2*c+side]=pos;
            pos+=span; any=true;
        }
        if (!any || pos != size) return Mount::Invalid;
        size_=size; context_=context; reader_=reader;
        return Mount::Ok;
    }
    bool trackDsk(unsigned index, uint32_t start, unsigned span, Cache& cache) const {
        constexpr unsigned Header=256, MaxSectors=(Header-0x18)/8;
        uint8_t h[Header];
        if (span < Header || !reader_(context_,start,h,Header) ||
            std::memcmp(h,"Track-Info\r\n",12)) return false;
        const unsigned n=h[0x15];
        if (!n || n>MaxSectors || (!extended_ && h[0x14]>5) || h[0x13]>2) return false;
        // Standard DSK uses the track's size code; EDSK records each stored length.
        // Reject multiple weak-sector copies and other oversized sectors; no
        // silent truncation. Short EDSK sectors are read at their stored length.
        unsigned payload=0;
        for (unsigned i=0;i<n;++i) {
            const uint8_t* id=h+0x18+8*i;
            if (id[3]>5) return false;
            const unsigned len=extended_ ? le16(id+6) : 128u<<h[0x14];
            if (extended_ && len>(128u<<id[3])) return false;
            if (len>span-Header-payload || len>CacheSize-n*16-payload) return false;
            payload+=len;
        }
        if (payload && !reader_(context_,start+Header,cache.bytes,payload)) return false;
        // Expand backwards into the common D88 sector representation. No
        // additional track-sized buffer; track padding is never copied.
        unsigned src=payload, dst=payload+16*n;
        for (unsigned i=n;i--;) {
            const uint8_t* id=h+0x18+8*i;
            const unsigned len=extended_ ? le16(id+6) : 128u<<h[0x14];
            src-=len; dst-=len+16;
            auto* sector=cache.bytes+dst;
            std::memmove(sector+16,cache.bytes+src,len);
            std::memset(sector,0,16);
            for (unsigned k=0;k<4;++k) sector[k]=id[k];
            sector[4]=uint8_t(n);
            sector[6]=h[0x13]==1 ? 0x40 : 0; // FM; 0/2 = unknown/MFM
            sector[7]=(id[5]&0x40) ? 0x10 : 0; // deleted data mark
            if (id[5]&0x01) sector[8]=0xf0; // missing data mark
            else if (id[4]&0x01) sector[8]=0xe0; // missing ID address mark
            else if (!len) sector[8]=0xf0;
            else if ((id[4]|id[5])&0x20) sector[8]=(id[5]&0x20) ? 0xb0 : 0xa0;
            // Synthetic D88 reserved bytes, used only for DSK write-back.
            sector[9]=id[4]; sector[10]=id[5]; sector[11]=uint8_t(i);
            sector[14]=uint8_t(len); sector[15]=uint8_t(len>>8);
        }
        cache.count=n; cache.track=index; cache.owner=this;
        return true;
    }
};

// MB8877, sector-level first implementation. Register bus D8..DB inverted;
// DC drive/motor and DD side are direct CPU bits (MAME mz2000.cpp).
// No rotation-dependent sector search or per-byte DRQ/lost-data deadline yet.
// The first DRQ is delayed by 400 emulated T-states, as in MZ-2K Player.
class Fdc {
public:
    enum Status : uint8_t { Busy=1, Drq=2, Index=2, Track0=4, Crc=8,
        Rnf=16, Head=32, Deleted=32, WriteFault=32, Protect=64, NotReady=128 };
    static constexpr unsigned FirstDrqTicks = 400, Revolution = 800000, IndexTicks = 16000;
    static constexpr unsigned SectorSearchTicks = 5 * Revolution;
    static constexpr unsigned DriveCount = 4;
    D88::Mount mount(D88::Reader reader, void* context, uint32_t size, unsigned drive = 0,
                     D88::Format format = D88::Format::D88, D88::Writer writer = nullptr) {
        if (drive >= DriveCount) return D88::Mount::Invalid;
        if (!inserted()) reset();
        mediaChanged(drive);
        const auto result = disks_[drive].mount(reader, context, size, format, writer);
        if (result == D88::Mount::Ok) mounted_ |= uint8_t(1u << drive);
        return result;
    }
    void eject(unsigned drive = 0) {
        if (drive >= DriveCount) return;
        mediaChanged(drive);
        disks_[drive].eject();
        if (!inserted()) reset();
    }
    bool inserted() const { return mounted_ != 0; }
    bool inserted(unsigned drive) const { return drive < DriveCount && (mounted_ & (1u << drive)); }
    bool writable(unsigned drive) const { return inserted(drive) && disks_[drive].writable(); }
    uint32_t imageSize(unsigned drive) const { return inserted(drive) ? disks_[drive].fileSize() : 0; }
    void reset() {
        drive_=side_=track_=data_=command_=status_=addressIndex_=0;
        sector_=1; direction_=1; type1_=true; motor_=singleDensity_=false;
        for (auto& c : cylinder_) c=0;
        rotation_=0; clearTransfer();
    }
    void advance(unsigned ticks) {
        if (delay_) delay_ = ticks >= delay_ ? 0 : delay_ - ticks;
        if (searchTicks_) {
            if (ticks >= searchTicks_) {
                status_=searchStatus_;
                clearTransfer();
            } else searchTicks_ -= ticks;
        }
        if (motor_ && ready()) {
            if (ticks >= Revolution) ticks %= Revolution;
            rotation_ += ticks;
            if (rotation_ >= Revolution) rotation_ -= Revolution;
        }
    }
    uint8_t in(unsigned port) {
        // With no mounted image, retain previous behavior (FDC absent).
        if (!inserted()) return 0xff;
        uint8_t v;
        switch (port & 0xff) {
        case 0xd8: v = status(); break;
        case 0xd9: v = track_; break;
        case 0xda: v = sector_; break;
        case 0xdb: v = readData(); break;
        default: return 0xff;
        }
        return uint8_t(~v);
    }
    void out(unsigned port, uint8_t value) {
        if (!inserted()) return;
        const uint8_t v = uint8_t(~value);
        switch (port & 0xff) {
        case 0xd8: command(v); break;
        case 0xd9: if (!(status_ & Busy)) track_=v; break;
        case 0xda: if (!(status_ & Busy)) sector_=v; break;
        case 0xdb: writeData(v); break;
        case 0xdc:
            // Same approximation as MAME: DC bit 2 not decoded.
            if (drive_ != (value & 3)) { abortTransfer(); addressIndex_=0; }
            if (formatting_ && !(value & 0x80)) abortTransfer();
            drive_=value & 3; motor_=(value & 0x80)!=0; break;
        case 0xdd:
            if (side_ != (value & 1)) { abortTransfer(); addressIndex_=0; }
            side_=value & 1; break;
        case 0xde:
            if (singleDensity_ != bool(value & 1)) abortTransfer();
            singleDensity_=value & 1; break;
        }
    }
private:
    friend class FdcState;
    D88 disks_[DriveCount];
    D88::Cache cache_;
    uint8_t mounted_=0;
    uint8_t cylinder_[DriveCount]{}, drive_=0, side_=0, track_=0, sector_=1, data_=0;
    uint8_t command_=0, status_=0, finalStatus_=0, address_[6]{};
    unsigned addressIndex_=0, rotation_=0, delay_=0, pos_=0, length_=0;
    unsigned searchTicks_=0, formatBytes_=0;
    uint8_t searchStatus_=0;
    int direction_=1;
    bool type1_=true, motor_=false, singleDensity_=false, multi_=false, formatting_=false;
    const uint8_t* transfer_=nullptr;
    uint8_t* writeHeader_=nullptr;
    bool ready() const { return inserted(drive_); }
    bool loadTrack() { return ready() && disks_[drive_].track(unsigned(cylinder_[drive_])*2 + side_, cache_); }
    void mediaChanged(unsigned drive) {
        // Invalidate before closing/replacing the backing file. A different
        // drive may be mid-transfer and its cache must remain untouched.
        if (drive == drive_) { clearTransfer(); status_=0; type1_=true; addressIndex_=0; }
        cache_.invalidate(&disks_[drive]);
        mounted_ &= uint8_t(~(1u << drive));
    }
    void clearTransfer() {
        // An interrupted write only touched RAM. Discard the staging cache.
        if (writeHeader_ || formatting_) cache_.invalidate();
        formatting_=false; formatBytes_=0;
        writeHeader_=nullptr;
        transfer_=nullptr; pos_=length_=delay_=searchTicks_=0;
        multi_=false; finalStatus_=searchStatus_=0;
    }
    void abortTransfer() { if (status_ & Busy) { clearTransfer(); status_=Rnf; } }
    uint8_t status() const {
        // NOT READY is a live drive signal, not a sticky command error.
        uint8_t s=status_ & uint8_t(~NotReady);
        if (type1_) {
            if (ready() && !writable(drive_)) s |= Protect;
            if (drive_ < DriveCount && !cylinder_[drive_]) s |= Track0;
            if (ready() && motor_ && rotation_ < IndexTicks) s |= Index;
        } else if (delay_) s &= uint8_t(~Drq);
        if (!ready()) s |= NotReady;
        return s;
    }
    bool density(const uint8_t* h) const { return bool(h[6] & 0x40) == singleDensity_; }
    bool verify() {
        if (!loadTrack()) return false;
        for (unsigned i=0; i<cache_.count; ++i) {
            const auto h=cache_.sector(i).header;
            if (h[0]==track_ && density(h) && h[8]!=0xa0 && h[8]!=0xe0 && h[8]!=0xf0) return true;
        }
        return false;
    }
    void command(uint8_t v) {
        const unsigned hi=v>>4;
        if (hi==0xd) {
            if (!(status_ & Busy)) type1_=true;
            clearTransfer(); status_=0; return;
        }
        if (status_ & Busy) return;
        command_=v; clearTransfer(); status_=0; type1_=hi<8;
        if (!ready()) { status_=NotReady; return; }
        if (type1_) {
            int target=cylinder_[drive_];
            if (hi==0) { target=0; track_=0; direction_=-1; }
            else if (hi==1) { target+=int(data_)-int(track_); direction_=data_>=track_?1:-1; track_=data_; }
            else {
                if (hi>=4) direction_=hi<6?1:-1;
                target+=direction_;
                if (v & 0x10) {
                    if (direction_>0 && track_!=255) ++track_;
                    if (direction_<0 && track_!=0) --track_;
                }
            }
            cylinder_[drive_]=uint8_t(target<0?0:target>81?81:target);
            addressIndex_=0;
            if (v & 8) status_|=Head;
            if ((v & 4) && !verify()) status_|=Rnf;
            return;
        }
        if (hi==8 || hi==9) { multi_=hi==9; loadSector(); return; }
        if (hi==0xa || hi==0xb) {
            if (!writable(drive_)) { status_=Protect; return; }
            if ((v & 1) && !disks_[drive_].supportsDeletedWrite()) { status_=WriteFault; return; }
            multi_=hi==0xb; loadSector(true); return;
        }
        if (hi==0xf) {
            if (!writable(drive_)) { status_=Protect; return; }
            if (singleDensity_ || !disks_[drive_].canFormat(unsigned(cylinder_[drive_])*2+side_)) {
                status_=WriteFault; return;
            }
            cache_.invalidate(); formatting_=true;
            status_=Busy|Drq; delay_=FirstDrqTicks;
            return;
        }
        if (hi==0xc) { readAddress(); return; }
        // Raw Read Track (including address marks/gaps) is not implemented.
        status_=Rnf;
    }
    void begin(const uint8_t* p, unsigned n, uint8_t finish) {
        transfer_=p; length_=n; pos_=0; finalStatus_=finish;
        status_=Busy|Drq|(finish & Deleted); delay_=FirstDrqTicks;
    }
    void loadSector(bool writing = false) {
        transfer_=nullptr; writeHeader_=nullptr; delay_=0; status_=Rnf;
        if (!loadTrack()) return;
        for (unsigned i=0; i<cache_.count; ++i) {
            const auto s=cache_.sector(i); const auto h=s.header;
            if (h[0]!=track_ || h[2]!=sector_ || !density(h) ||
                ((command_ & 2) && h[1]!=((command_>>3)&1))) continue;
            if (h[8]==0xa0) { status_=Rnf|Crc; continue; }
            if (h[8]==0xe0 || h[8]==0xf0 || !s.size()) continue;
            if (writing) {
                // In-place writes cannot change the sector's physical length
                // or create a missing data mark / repair a corrupt ID field.
                if (h[3]>5 || s.size()!=(128u<<h[3]) || (h[8] && h[8]!=0xb0)) continue;
                begin(s.data(), s.size(), 0);
                writeHeader_=cache_.bytes+(h-cache_.bytes);
            } else begin(s.data(), s.size(), uint8_t((h[7]?Deleted:0)|(h[8]==0xb0?Crc:0)));
            return;
        }
    }
    static uint16_t crcByte(uint16_t crc, uint8_t b) {
        crc ^= uint16_t(b)<<8;
        for (unsigned i=0;i<8;++i) crc=uint16_t((crc<<1)^((crc&0x8000)?0x1021:0));
        return crc;
    }
    void readAddress() {
        status_=Rnf;
        if (!loadTrack()) return;
        const unsigned n=cache_.count;
        for (unsigned i=0;i<n;++i) {
            const unsigned j=addressIndex_%n; addressIndex_=j+1;
            const auto h=cache_.sector(j).header;
            if (!density(h) || h[8]==0xe0) continue;
            uint16_t crc=0xffff;
            if (!singleDensity_) for (unsigned k=0;k<3;++k) crc=crcByte(crc,0xa1);
            crc=crcByte(crc,0xfe);
            for (unsigned k=0;k<4;++k) { address_[k]=h[k]; crc=crcByte(crc,h[k]); }
            if (h[8]==0xa0) crc ^= 1; // D88 retains error flag, not original CRC bytes
            address_[4]=uint8_t(crc>>8); address_[5]=uint8_t(crc);
            sector_=h[0];
            begin(address_,sizeof address_,h[8]==0xa0?Crc:0); return;
        }
    }
    void nextSector(bool writing) {
        ++sector_;
        loadSector(writing);
        if (!transfer_) {
            // Multiple-sector commands keep searching for the next ID until
            // Force Interrupt or the record-not-found timeout.
            searchStatus_=status_;
            status_=Busy;
            searchTicks_=SectorSearchTicks;
        }
    }
    void writeData(uint8_t v) {
        if (!(status_ & Busy)) { data_=v; return; }
        if (delay_) return;
        if (formatting_) {
            data_=v;
            cache_.bytes[D88::FormatInputOffset+pos_++]=v;
            formatBytes_+=v==0xf7 ? 2 : 1;
            if (formatBytes_<D88::MfmTrackBytes) return;
            const bool ok=formatBytes_==D88::MfmTrackBytes &&
                disks_[drive_].formatTrack(unsigned(cylinder_[drive_])*2+side_,cache_,pos_);
            status_=ok ? 0 : WriteFault;
            clearTransfer(); return;
        }
        if (!writeHeader_) return;
        data_=v;
        writeHeader_[16+pos_++]=v;
        if (pos_ != length_) return;
        const bool ok=disks_[drive_].writeSector(cache_, writeHeader_, command_ & 1);
        writeHeader_=nullptr; transfer_=nullptr;
        if (!ok) cache_.invalidate();
        status_=ok ? 0 : WriteFault;
        if (ok && multi_) nextSector(true);
        else clearTransfer();
    }
    uint8_t readData() {
        if (!transfer_ || writeHeader_ || delay_) return data_;
        data_=transfer_[pos_++];
        if (pos_==length_) {
            transfer_=nullptr; status_=finalStatus_;
            if (multi_ && !(status_ & Crc)) {
                nextSector(false);
            }
            else clearTransfer();
        }
        return data_;
    }
};
}
