// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>

namespace mz2000 {
// Fixed-size page of FAT directory entries. Names remain in the filesystem's
// native encoding. No allocation, sorting or arbitrary limit on file count.
class TapeBrowser {
public:
    static constexpr unsigned Rows = 15, NameCapacity = 256, PathCapacity = 512;
    struct Entry { char name[NameCapacity]; bool directory; };
    char path[PathCapacity] = "0:/mz";
    Entry entries[Rows]{};
    uint32_t first = 0;
    unsigned count = 0, selected = 0;
    bool more = false;

    static bool validName(const char* name) {
        return *name && std::strcmp(name, ".") && std::strcmp(name, "..") &&
            !std::strpbrk(name, "/\\:") && std::strlen(name) < NameCapacity;
    }
    static bool tapeName(const char* name) {
        if (!validName(name)) return false;
        const size_t len = std::strlen(name);
        if (len <= 4 || name[len - 4] != '.') return false;
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        return lower(name[len - 3]) == 'm' && lower(name[len - 2]) == 'z' &&
            (lower(name[len - 1]) == 't' || lower(name[len - 1]) == 'f');
    }
    static bool datName(const char* name) {
        if (!validName(name)) return false;
        const size_t len = std::strlen(name);
        if (len <= 4 || name[len - 4] != '.') return false;
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        return lower(name[len - 3]) == 'd' && lower(name[len - 2]) == 'a' &&
            lower(name[len - 1]) == 't';
    }
    static bool stateName(const char* name) {
        if (!validName(name)) return false;
        const size_t len = std::strlen(name);
        if (len <= 4 || name[len-4] != '.') return false;
        const auto lower=[](char c){return c>='A' && c<='Z' ? char(c+32) : c;};
        return lower(name[len-3])=='m' && lower(name[len-2])=='z' && lower(name[len-1])=='s';
    }
    static bool rawDiskName(const char* name) {
        if (!validName(name)) return false;
        const size_t len = std::strlen(name);
        return len > 3 && name[len-3] == '.' && name[len-2] == '2' &&
            (name[len-1] == 'd' || name[len-1] == 'D');
    }
    static bool dskName(const char* name) {
        if (!validName(name)) return false;
        const size_t len=std::strlen(name);
        if (len <= 4 || name[len-4] != '.') return false;
        const auto lower=[](char c){return c>='A' && c<='Z' ? char(c+32) : c;};
        return lower(name[len-3])=='d' && lower(name[len-2])=='s' && lower(name[len-1])=='k';
    }
    static bool diskName(const char* name) {
        if (rawDiskName(name) || dskName(name)) return true;
        if (!validName(name)) return false;
        const size_t len = std::strlen(name);
        if (len <= 4 || name[len - 4] != '.') return false;
        const char c = name[len - 3];
        return (c == 'd' || c == 'D') && name[len - 2] == '8' && name[len - 1] == '8';
    }
    bool join(char (&dst)[PathCapacity], const char* name) const {
        if (!validName(name)) return false;
        const size_t a = std::strlen(path), b = std::strlen(name);
        if (a + 1 + b >= PathCapacity) return false;
        std::memcpy(dst, path, a);
        dst[a] = '/';
        std::memcpy(dst + a + 1, name, b + 1);
        return true;
    }
    bool selectedFilePath(char (&dst)[PathCapacity]) const {
        if (selected >= count) return false;
        const auto& e = entries[selected];
        return !e.directory && (tapeName(e.name) || diskName(e.name) || datName(e.name) || stateName(e.name)) && join(dst, e.name);
    }
    bool enter(const char* name) {
        char next[PathCapacity];
        if (!join(next, name)) return false;
        std::strcpy(path, next);
        first = selected = 0;
        return true;
    }
    bool parent() {
        if (std::strcmp(path, "0:/mz") == 0) return false;
        *std::strrchr(path, '/') = '\0';
        first = selected = 0;
        return true;
    }
    void beginScan() { count = 0; more = false; skipped_ = 0; }
    // Return false once one additional matching entry proves there is a next page.
    bool offer(const char* name, bool directory) {
        if (directory ? !validName(name) : !(tapeName(name) || diskName(name) || datName(name) || stateName(name))) return true;
        if (skipped_ < first) { ++skipped_; return true; }
        if (count == Rows) { more = true; return false; }
        std::strcpy(entries[count].name, name);
        entries[count++].directory = directory;
        return true;
    }
    void endScan() { if (selected >= count) selected = count ? count - 1 : 0; }
    bool nextPage() {
        if (!more || first > UINT32_MAX - Rows) return false;
        first += Rows;
        selected = 0;
        return true;
    }
    bool prevPage() {
        if (!first) return false;
        first -= Rows;
        selected = 0;
        return true;
    }
private:
    uint32_t skipped_ = 0;
};

// FAT start cluster plus volume identifies a nonempty mounted image even
// when selected via another spelling (case, OEM names, short FAT alias).
struct MediaIdentity {
    const void* volume = nullptr;
    uint32_t cluster = 0;
    bool matches(const MediaIdentity& other) const {
        return volume && cluster && volume == other.volume && cluster == other.cluster;
    }
};
enum class DeleteMedia { Ok, Missing, Protected, Mounted, IoError };
// Inspect must close its read-only handle before returning. Never call
// unlink when identity cannot be inspected or when the image is mounted.
template<class File> DeleteMedia removeMedia(File& file, const char* path,
        const MediaIdentity* mounted, unsigned count) {
    MediaIdentity target{};
    const auto inspected = file.inspect(path, target);
    if (inspected != DeleteMedia::Ok) return inspected;
    for (unsigned i = 0; i < count; ++i)
        if (target.matches(mounted[i])) return DeleteMedia::Mounted;
    return file.remove(path);
}
}
