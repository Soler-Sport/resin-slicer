// Minimal RFC 1951 (deflate) decoder used for reading 3MF archives.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rs {

// Decodes a raw deflate stream. `expected` is the size the container declares (0 if unknown); the output may not
// grow past it, or past kInflateLimit when it is unknown, so a tiny archive cannot expand into gigabytes.
constexpr size_t kInflateLimit = size_t(1) << 30;
bool inflateRaw(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected = 0);

}  // namespace rs
