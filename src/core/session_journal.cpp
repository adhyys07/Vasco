#include "core/session_journal.h"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <utility>
#ifdef _WIN32
#include <io.h>
#include <sys/locking.h>
#else
#include <unistd.h>
#include <sys/file.h>
#include <fcntl.h>
#endif

namespace {
constexpr uint32_t magic = 0x31534a56;
constexpr uint32_t limit = 1024 * 1024;
uint32_t checksum(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) { h ^= c; h *= 16777619u; }
    return h;
}
void encode(uint32_t n, unsigned char* p) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<unsigned char>(n >> (8*i));
}
uint32_t decode(const unsigned char* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
// Serialize writers across browser processes, including tail repair.
class WriterLock {
    FILE* file_ = nullptr;
public:
    explicit WriterLock(const std::string& path) {
        file_ = std::fopen((path + ".lock").c_str(), "ab+");
        if (!file_) return;
#ifdef _WIN32
        std::rewind(file_);
        if (_locking(_fileno(file_), _LK_LOCK, 1) != 0) {
#else
        if (flock(fileno(file_), LOCK_EX) != 0) {
#endif
            std::fclose(file_);
            file_ = nullptr;
        }
    }
    ~WriterLock() {
        if (!file_) return;
#ifdef _WIN32
        std::rewind(file_);
        _locking(_fileno(file_), _LK_UNLCK, 1);
#else
        flock(fileno(file_), LOCK_UN);
#endif
        std::fclose(file_);
    }
    bool held() const { return file_ != nullptr; }
};
struct Scan { uintmax_t valid = 0; bool found = false; bool io_error = false; };
Scan scan(const std::string& path, std::string& snapshot) {
    Scan result;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { result.io_error = errno != ENOENT; return result; }
    for (;;) {
        std::array<unsigned char, 12> header{};
        if (std::fread(header.data(), 1, header.size(), f) != header.size()) break;
        uint32_t size = decode(header.data()+4);
        if (decode(header.data()) != magic || size > limit) break;
        std::string data(size, '\0');
        if (std::fread(data.data(), 1, size, f) != size || checksum(data) != decode(header.data()+8)) break;
        snapshot = std::move(data);
        result.valid += header.size() + size;
        result.found = true;
    }
    result.io_error = std::ferror(f) != 0;
    std::fclose(f);
    return result;
}
}
SessionJournal::SessionJournal(std::string path) : path_(std::move(path)) {}
bool SessionJournal::recover(std::string& snapshot) const { return scan(path_, snapshot).found; }
bool SessionJournal::append(const std::string& snapshot) const {
    if (snapshot.size() > limit) return false;
    // Discard a torn tail before appending. The previous valid record remains intact.
    WriterLock lock(path_);
    if (!lock.held()) return false;
    std::string previous;
    Scan state = scan(path_, previous);
    if (state.io_error) return false;
    std::error_code ec;
    if (std::filesystem::exists(path_, ec)) {
        auto size = std::filesystem::file_size(path_, ec);
        if (ec) return false;
        if (size != state.valid) {
            std::filesystem::resize_file(path_, state.valid, ec);
            if (ec) return false;
        }
    } else if (ec) return false;
    bool existed = std::filesystem::exists(path_, ec);
    if (ec) return false;
    FILE* f = std::fopen(path_.c_str(), "ab");
    if (!f) return false;
    std::array<unsigned char, 12> header{};
    encode(magic, header.data());
    encode(static_cast<uint32_t>(snapshot.size()), header.data()+4);
    encode(checksum(snapshot), header.data()+8);
    bool ok = std::fwrite(header.data(), 1, header.size(), f) == header.size()
        && std::fwrite(snapshot.data(), 1, snapshot.size(), f) == snapshot.size()
        && std::fflush(f) == 0;
    if (ok) {
#ifdef _WIN32
        ok = _commit(_fileno(f)) == 0;
#else
        ok = fsync(fileno(f)) == 0;
#endif
    }
    if (std::fclose(f) != 0) ok = false;
#ifndef _WIN32
    // Persist the new directory entry as well as the file contents.
    if (ok && !existed) {
        auto parent = std::filesystem::path(path_).parent_path();
        int dir = open(parent.empty() ? "." : parent.c_str(), O_RDONLY);
        if (dir < 0) return false;
        ok = fsync(dir) == 0;
        close(dir);
    }
#else
    (void)existed;
#endif
    return ok;
}
