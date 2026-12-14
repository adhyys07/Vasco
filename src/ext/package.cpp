#include "ext/package.h"

#include <zlib.h>

#include <cstdint>
#include <cstring>

namespace {

constexpr uint64_t kMaxUnpackedBytes = 512ull * 1024 * 1024;
constexpr uint32_t kMaxEntries = 100000;

struct Bytes {
    const unsigned char* data;
    size_t size;
    uint32_t u16(size_t at) const { return (uint32_t)data[at] | ((uint32_t)data[at + 1] << 8); }
    uint32_t u32(size_t at) const { return u16(at) | (u16(at + 2) << 16); }
    bool has(size_t at, size_t length) const { return at <= size && length <= size - at; }
};

bool skip_crx_header(const Bytes& file, size_t& offset, std::string& err) {
    offset = 0;
    if (file.size < 4 || std::memcmp(file.data, "Cr24", 4) != 0) return true;
    if (!file.has(0, 16)) {
        err = "truncated CRX header";
        return false;
    }
    uint32_t version = file.u32(4);
    uint64_t end = 0;
    if (version == 2) {
        end = 16ull + file.u32(8) + file.u32(12);
    } else if (version == 3) {
        end = 12ull + file.u32(8);
    } else {
        err = "unsupported CRX version " + std::to_string(version);
        return false;
    }
    if (end > file.size) {
        err = "truncated CRX header";
        return false;
    }
    offset = (size_t)end;
    return true;
}

bool safe_entry_name(const std::string& name) {
    if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos) return false;
    size_t start = 0;
    while (start <= name.size()) {
        size_t slash = name.find('/', start);
        if (slash == std::string::npos) slash = name.size();
        if (name.compare(start, slash - start, "..") == 0) return false;
        start = slash + 1;
    }
    return true;
}

bool inflate_entry(const unsigned char* in, size_t in_size, size_t out_size, std::string& out) {
    out.assign(out_size, '\0');
    if (out_size == 0) return true;
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    stream.next_in = const_cast<Bytef*>(in);
    stream.avail_in = (uInt)in_size;
    stream.next_out = reinterpret_cast<Bytef*>(&out[0]);
    stream.avail_out = (uInt)out_size;
    int status = inflate(&stream, Z_FINISH);
    bool ok = status == Z_STREAM_END && stream.total_out == out_size;
    inflateEnd(&stream);
    return ok;
}

}


bool unpack_package(const std::string& data, FileMap& files, std::string& err) {
    files.clear();
    Bytes file{reinterpret_cast<const unsigned char*>(data.data()), data.size()};
    size_t offset = 0;
    if (!skip_crx_header(file, offset, err)) return false;
    Bytes zip{file.data + offset, file.size - offset};

    if (zip.size < 22) {
        err = "not a zip archive";
        return false;
    }
    size_t eocd = std::string::npos;
    size_t lowest = zip.size > 65557 ? zip.size - 65557 : 0;
    for (size_t at = zip.size - 22 + 1; at-- > lowest;) {
        if (zip.u32(at) == 0x06054b50) {
            eocd = at;
            break;
        }
    }
    if (eocd == std::string::npos) {
        err = "not a zip archive";
        return false;
    }
    uint32_t count = zip.u16(eocd + 10);
    uint32_t dir_size = zip.u32(eocd + 12);
    uint32_t dir_offset = zip.u32(eocd + 16);
    if (count == 0xFFFF || dir_offset == 0xFFFFFFFF) {
        err = "zip64 packages are not supported";
        return false;
    }
    if (count > kMaxEntries || !zip.has(dir_offset, dir_size)) {
        err = "corrupt zip directory";
        return false;
    }

    uint64_t total = 0;
    size_t at = dir_offset;
    for (uint32_t i = 0; i < count; i++) {
        if (!zip.has(at, 46) || zip.u32(at) != 0x02014b50) {
            err = "corrupt zip directory";
            return false;
        }
        uint32_t flags = zip.u16(at + 8);
        uint32_t method = zip.u16(at + 10);
        uint32_t packed = zip.u32(at + 20);
        uint32_t size = zip.u32(at + 24);
        uint32_t name_len = zip.u16(at + 28);
        uint32_t extra_len = zip.u16(at + 30);
        uint32_t comment_len = zip.u16(at + 32);
        uint32_t local = zip.u32(at + 42);
        if (!zip.has(at + 46, name_len)) {
            err = "corrupt zip directory";
            return false;
        }
        std::string name(reinterpret_cast<const char*>(zip.data + at + 46), name_len);
        at += 46 + (size_t)name_len + extra_len + comment_len;

        for (char& c : name) {
            if (c == '\\') c = '/';
        }
        if (name.empty() || name.back() == '/') continue;
        if (!safe_entry_name(name)) {
            err = "unsafe file name in package: " + name;
            return false;
        }
        if (flags & 1) {
            err = "encrypted packages are not supported";
            return false;
        }
        if (packed == 0xFFFFFFFF || size == 0xFFFFFFFF) {
            err = "zip64 packages are not supported";
            return false;
        }
        total += size;
        if (total > kMaxUnpackedBytes) {
            err = "package is too large";
            return false;
        }
        if (!zip.has(local, 30) || zip.u32(local) != 0x04034b50) {
            err = "corrupt zip entry " + name;
            return false;
        }
        size_t data_at = (size_t)local + 30 + zip.u16(local + 26) + zip.u16(local + 28);
        if (!zip.has(data_at, packed)) {
            err = "truncated zip entry " + name;
            return false;
        }
        const unsigned char* raw = zip.data + data_at;
        std::string content;
        if (method == 0) {
            content.assign(reinterpret_cast<const char*>(raw), packed < size ? packed : size);
        } else if (method == 8) {
            if (!inflate_entry(raw, packed, size, content)) {
                err = "cannot decompress " + name;
                return false;
            }
        } else {
            err = "unsupported compression method in " + name;
            return false;
        }
        files[name] = std::move(content);
    }
    return true;
}