#include "rs/crypto.h"

#include <cstring>

namespace rs {

// ---------------------------------------------------------------- SHA-256

namespace {

const uint32_t kSha[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void shaBlock(uint32_t h[8], const uint8_t* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = (static_cast<uint32_t>(p[i * 4]) << 24) | (p[i * 4 + 1] << 16) | (p[i * 4 + 2] << 8) | p[i * 4 + 3];
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t t1 = hh + S1 + ch + kSha[i] + w[i];
    const uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t t2 = S0 + maj;
    hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

}  // namespace

std::array<uint8_t, 32> sha256(const void* data, size_t len) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const uint8_t* p = static_cast<const uint8_t*>(data);
  size_t left = len;
  while (left >= 64) {
    shaBlock(h, p);
    p += 64;
    left -= 64;
  }
  uint8_t tail[128] = {};
  std::memcpy(tail, p, left);
  tail[left] = 0x80;
  const size_t tailLen = left < 56 ? 64 : 128;
  const uint64_t bits = static_cast<uint64_t>(len) * 8;
  for (int i = 0; i < 8; ++i) tail[tailLen - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
  shaBlock(h, tail);
  if (tailLen == 128) shaBlock(h, tail + 64);
  std::array<uint8_t, 32> out{};
  for (int i = 0; i < 8; ++i)
    for (int j = 0; j < 4; ++j) out[static_cast<size_t>(i * 4 + j)] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
  return out;
}

// ------------------------------------------------------------------ CRC32

uint32_t crc32(const void* data, size_t len, uint32_t seed) {
  // table[k][b]: the byte b with k more bytes after it, so that eight bytes are taken at once (a slice file has hundreds of MB)
  static const auto table = [] {
    std::array<std::array<uint32_t, 256>, 8> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[0][i] = c;
    }
    for (size_t k = 1; k < 8; ++k)
      for (size_t i = 0; i < 256; ++i) t[k][i] = t[0][t[k - 1][i] & 0xFF] ^ (t[k - 1][i] >> 8);
    return t;
  }();
  uint32_t c = ~seed;
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (; len >= 8; len -= 8, p += 8) {
    c ^= static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
    c = table[7][c & 0xFF] ^ table[6][(c >> 8) & 0xFF] ^ table[5][(c >> 16) & 0xFF] ^ table[4][c >> 24] ^ table[3][p[4]] ^
        table[2][p[5]] ^ table[1][p[6]] ^ table[0][p[7]];
  }
  for (; len > 0; --len) c = table[0][(c ^ *p++) & 0xFF] ^ (c >> 8);
  return ~c;
}

// ------------------------------------------------------------------ AES-256

namespace {

struct AesTables {
  uint8_t sbox[256], inv[256];
  AesTables() {
    uint8_t p = 1, q = 1;
    do {
      p = static_cast<uint8_t>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));  // p *= 3
      q ^= static_cast<uint8_t>(q << 1);                                  // q /= 3
      q ^= static_cast<uint8_t>(q << 2);
      q ^= static_cast<uint8_t>(q << 4);
      if (q & 0x80) q ^= 0x09;
      auto rotl = [](uint8_t v, int n) { return static_cast<uint8_t>((v << n) | (v >> (8 - n))); };
      sbox[p] = static_cast<uint8_t>(q ^ rotl(q, 1) ^ rotl(q, 2) ^ rotl(q, 3) ^ rotl(q, 4) ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; ++i) inv[sbox[i]] = static_cast<uint8_t>(i);
  }
};
const AesTables& T() {
  static const AesTables t;
  return t;
}

inline uint8_t xt(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x >> 7) * 0x1B)); }
uint8_t gmul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  while (b) {
    if (b & 1) r ^= a;
    a = xt(a);
    b >>= 1;
  }
  return r;
}

void addKey(uint8_t* s, const uint8_t* k) {
  for (int i = 0; i < 16; ++i) s[i] ^= k[i];
}
void subBytes(uint8_t* s, const uint8_t* box) {
  for (int i = 0; i < 16; ++i) s[i] = box[s[i]];
}
void shiftRows(uint8_t* s) {
  uint8_t t[16];
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) t[c * 4 + r] = s[((c + r) % 4) * 4 + r];
  std::memcpy(s, t, 16);
}
void invShiftRows(uint8_t* s) {
  uint8_t t[16];
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) t[((c + r) % 4) * 4 + r] = s[c * 4 + r];
  std::memcpy(s, t, 16);
}
void mixColumns(uint8_t* s) {
  for (int c = 0; c < 4; ++c) {
    uint8_t* a = s + c * 4;
    const uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
    a[0] = static_cast<uint8_t>(xt(a0) ^ (xt(a1) ^ a1) ^ a2 ^ a3);
    a[1] = static_cast<uint8_t>(a0 ^ xt(a1) ^ (xt(a2) ^ a2) ^ a3);
    a[2] = static_cast<uint8_t>(a0 ^ a1 ^ xt(a2) ^ (xt(a3) ^ a3));
    a[3] = static_cast<uint8_t>((xt(a0) ^ a0) ^ a1 ^ a2 ^ xt(a3));
  }
}
void invMixColumns(uint8_t* s) {
  for (int c = 0; c < 4; ++c) {
    uint8_t* a = s + c * 4;
    const uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
    a[0] = static_cast<uint8_t>(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
    a[1] = static_cast<uint8_t>(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
    a[2] = static_cast<uint8_t>(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
    a[3] = static_cast<uint8_t>(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
  }
}

}  // namespace

Aes256::Aes256(const uint8_t key[32]) {
  const AesTables& t = T();
  uint8_t w[240];
  std::memcpy(w, key, 32);
  uint8_t rcon = 1;
  for (int i = 8; i < 60; ++i) {
    uint8_t tmp[4];
    std::memcpy(tmp, w + (i - 1) * 4, 4);
    if (i % 8 == 0) {
      const uint8_t r0 = tmp[0];
      tmp[0] = static_cast<uint8_t>(t.sbox[tmp[1]] ^ rcon);
      tmp[1] = t.sbox[tmp[2]];
      tmp[2] = t.sbox[tmp[3]];
      tmp[3] = t.sbox[r0];
      rcon = xt(rcon);
    } else if (i % 8 == 4) {
      for (int k = 0; k < 4; ++k) tmp[k] = t.sbox[tmp[k]];
    }
    for (int k = 0; k < 4; ++k) w[i * 4 + k] = static_cast<uint8_t>(w[(i - 8) * 4 + k] ^ tmp[k]);
  }
  for (int r = 0; r < 15; ++r) std::memcpy(rk_[r], w + r * 16, 16);
}

void Aes256::encryptBlock(const uint8_t in[16], uint8_t out[16]) const {
  const AesTables& t = T();
  uint8_t s[16];
  std::memcpy(s, in, 16);
  addKey(s, rk_[0]);
  for (int r = 1; r < 14; ++r) {
    subBytes(s, t.sbox);
    shiftRows(s);
    mixColumns(s);
    addKey(s, rk_[r]);
  }
  subBytes(s, t.sbox);
  shiftRows(s);
  addKey(s, rk_[14]);
  std::memcpy(out, s, 16);
}

void Aes256::decryptBlock(const uint8_t in[16], uint8_t out[16]) const {
  const AesTables& t = T();
  uint8_t s[16];
  std::memcpy(s, in, 16);
  addKey(s, rk_[14]);
  for (int r = 13; r >= 1; --r) {
    invShiftRows(s);
    subBytes(s, t.inv);
    addKey(s, rk_[r]);
    invMixColumns(s);
  }
  invShiftRows(s);
  subBytes(s, t.inv);
  addKey(s, rk_[0]);
  std::memcpy(out, s, 16);
}

void aesCbcEncrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out) {
  const Aes256 aes(key);
  uint8_t prev[16];
  std::memcpy(prev, iv, 16);
  for (size_t off = 0; off + 16 <= len; off += 16) {
    uint8_t blk[16];
    for (int i = 0; i < 16; ++i) blk[i] = static_cast<uint8_t>(in[off + static_cast<size_t>(i)] ^ prev[i]);
    aes.encryptBlock(blk, out + off);
    std::memcpy(prev, out + off, 16);
  }
}

void aesCbcDecrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out) {
  const Aes256 aes(key);
  uint8_t prev[16];
  std::memcpy(prev, iv, 16);
  for (size_t off = 0; off + 16 <= len; off += 16) {
    uint8_t blk[16], next[16];
    std::memcpy(next, in + off, 16);
    aes.decryptBlock(in + off, blk);
    for (int i = 0; i < 16; ++i) out[off + static_cast<size_t>(i)] = static_cast<uint8_t>(blk[i] ^ prev[i]);
    std::memcpy(prev, next, 16);
  }
}

}  // namespace rs
