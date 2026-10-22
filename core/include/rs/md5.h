// Streaming MD5 (RFC 1321). Used for the integrity trailer of Goo v5 files.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace rs {

class Md5 {
 public:
  Md5();
  void update(const void* data, size_t len);
  // Returns the 32 character lowercase hex digest; the object must not be reused afterwards.
  std::string hexDigest();

 private:
  void block(const uint8_t* p);
  uint32_t state_[4];
  uint64_t bytes_ = 0;
  uint8_t buf_[64];
  size_t used_ = 0;
};

}  // namespace rs
