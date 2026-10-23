// Small, dependency-free primitives needed by the CTB container: SHA-256, AES-256 (CBC), CRC32.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace rs {

std::array<uint8_t, 32> sha256(const void* data, size_t len);

// zlib-compatible CRC32 (polynomial 0xEDB88320). Pass the previous result as `seed` to continue.
uint32_t crc32(const void* data, size_t len, uint32_t seed = 0);

class Aes256 {
 public:
  explicit Aes256(const uint8_t key[32]);
  void encryptBlock(const uint8_t in[16], uint8_t out[16]) const;
  void decryptBlock(const uint8_t in[16], uint8_t out[16]) const;

 private:
  uint8_t rk_[15][16];
};

// `len` must be a multiple of 16; no padding is added or removed.
void aesCbcEncrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out);
void aesCbcDecrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out);

}  // namespace rs
