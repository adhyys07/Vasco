#pragma once
#include <cstddef>
#include <string>

bool decode_content(const std::string& encoding, std::string& body, std::string& err);
bool inflate_zlib(const unsigned char* data, size_t size, std::string& out, size_t limit);
bool brotli_decode(const unsigned char* data, size_t size, std::string& out, size_t limit);