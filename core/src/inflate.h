// Minimal RFC 1951 (deflate) decoder used for reading 3MF archives.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rs {

// Decodes a raw deflate stream. `expected` is a size hint (0 if unknown).
bool inflateRaw(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected = 0);

}  // namespace rs
