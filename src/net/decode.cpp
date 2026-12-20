#include "net/decode.h"

#include <brotli/decode.h>
#include <zlib.h>

#include <cctype>
#include <vector>

namespace {

constexpr size_t kMaxDecoded = 256u * 1024 * 1024;

bool run_inflate(const unsigned char* data, size_t size, int window_bits, std::string& out, size_t limit) {
    z_stream zs{};
    if (inflateInit2(&zs, window_bits) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = (uInt)size;
    std::string result;
    char buffer[65536];
    int code = Z_OK;
    while (code == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef*>(buffer);
        zs.avail_out = sizeof(buffer);
        code = inflate(&zs, Z_NO_FLUSH);
        if (code != Z_OK && code != Z_STREAM_END) break;
        result.append(buffer, sizeof(buffer) - zs.avail_out);
        if (result.size() > limit) {
            code = Z_MEM_ERROR;
            break;
        }
        if (code == Z_OK && zs.avail_in == 0 && zs.avail_out != 0) break;
        if (code == Z_STREAM_END && zs.avail_in > 0 && window_bits > 0) {
            inflateReset(&zs);
            code = Z_OK;
        }
    }
    inflateEnd(&zs);
    if (code != Z_STREAM_END && code != Z_OK) return false;
    if (result.empty() && size > 0) return false;
    out.swap(result);
    return true;
}

std::string lower_trim(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (!std::isspace((unsigned char)c)) out += (char)std::tolower((unsigned char)c);
    }
    return out;
}

}

bool inflate_zlib(const unsigned char* data, size_t size, std::string& out, size_t limit) {
    return run_inflate(data, size, 15 + 32, out, limit) || run_inflate(data, size, -15, out, limit);
}

bool brotli_decode(const unsigned char* data, size_t size, std::string& out, size_t limit) {
    BrotliDecoderState* state = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
    if (!state) return false;
    std::string result;
    size_t available_in = size;
    const uint8_t* next_in = data;
    std::vector<uint8_t> buffer(65536);
    BrotliDecoderResult code = BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT;
    while (code == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) {
        size_t available_out = buffer.size();
        uint8_t* next_out = buffer.data();
        code = BrotliDecoderDecompressStream(state, &available_in, &next_in, &available_out, &next_out, nullptr);
        result.append(reinterpret_cast<const char*>(buffer.data()), buffer.size() - available_out);
        if (result.size() > limit) {
            code = BROTLI_DECODER_RESULT_ERROR;
            break;
        }
    }
    BrotliDecoderDestroyInstance(state);
    if (code != BROTLI_DECODER_RESULT_SUCCESS) return false;
    out.swap(result);
    return true;
}

bool decode_content(const std::string& encoding, std::string& body, std::string& err) {
    std::string list = lower_trim(encoding);
    if (list.empty() || list == "identity") return true;
    // Codings are listed in the order they were applied, so undo them from the last one.
    std::vector<std::string> codings;
    size_t start = 0;
    while (start <= list.size()) {
        size_t comma = list.find(',', start);
        if (comma == std::string::npos) comma = list.size();
        if (comma > start) codings.push_back(list.substr(start, comma - start));
        start = comma + 1;
    }
    std::string work = body;
    for (auto it = codings.rbegin(); it != codings.rend(); ++it) {
        const std::string& coding = *it;
        if (coding == "identity") continue;
        std::string decoded;
        const auto* data = reinterpret_cast<const unsigned char*>(work.data());
        bool ok = false;
        if (coding == "gzip" || coding == "x-gzip" || coding == "deflate") {
            ok = inflate_zlib(data, work.size(), decoded, kMaxDecoded);
        } else if (coding == "br") {
            ok = brotli_decode(data, work.size(), decoded, kMaxDecoded);
        } else {
            err = "unsupported content encoding: " + coding;
            return false;
        }
        if (!ok) {
            err = "could not delete the" + coding + " response";
            return false;
        }
        work.swap(decoded);
    }
    body.swap(work);
    return true;
}