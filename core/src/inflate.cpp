#include "inflate.h"

#include <algorithm>
#include <cstring>

namespace rs {

namespace {

constexpr int kMaxBits = 15;

struct BitReader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;
  uint32_t bitBuf = 0;
  int bitCnt = 0;
  bool overrun = false;

  uint32_t bits(int need) {
    while (bitCnt < need) {
      if (pos >= n) {
        overrun = true;
        return 0;
      }
      bitBuf |= static_cast<uint32_t>(p[pos++]) << bitCnt;
      bitCnt += 8;
    }
    uint32_t v = bitBuf & ((1u << need) - 1);
    bitBuf >>= need;
    bitCnt -= need;
    return v;
  }
};

// Canonical Huffman code: number of codes per length plus symbols ordered by code.
struct Huffman {
  uint16_t count[kMaxBits + 1];
  uint16_t symbol[288];
};

bool build(Huffman& h, const uint8_t* lengths, int n) {
  std::memset(h.count, 0, sizeof(h.count));
  for (int i = 0; i < n; ++i) h.count[lengths[i]]++;
  if (h.count[0] == n) return true;  // no codes: valid only if never decoded
  int left = 1;
  for (int len = 1; len <= kMaxBits; ++len) {
    left <<= 1;
    left -= h.count[len];
    if (left < 0) return false;  // over-subscribed
  }
  uint16_t offs[kMaxBits + 2];
  offs[1] = 0;
  for (int len = 1; len <= kMaxBits; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + h.count[len]);
  for (int i = 0; i < n; ++i)
    if (lengths[i] != 0) h.symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
  return true;
}

int decode(BitReader& br, const Huffman& h) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len <= kMaxBits; ++len) {
    code |= static_cast<int>(br.bits(1));
    if (br.overrun) return -1;
    int count = h.count[len];
    if (code - count < first) return h.symbol[index + (code - first)];
    index += count;
    first += count;
    first <<= 1;
    code <<= 1;
  }
  return -1;
}

const uint16_t kLenBase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                             31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint16_t kLenExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                              193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint16_t kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(BitReader& br, std::vector<uint8_t>& out, const Huffman& lit, const Huffman& dist, size_t limit) {
  for (;;) {
    int sym = decode(br, lit);
    if (sym < 0) return false;
    if (sym < 256) {
      if (out.size() >= limit) return false;
      out.push_back(static_cast<uint8_t>(sym));
    } else if (sym == 256) {
      return true;
    } else {
      sym -= 257;
      if (sym >= 29) return false;
      size_t len = kLenBase[sym] + br.bits(kLenExtra[sym]);
      int ds = decode(br, dist);
      if (ds < 0 || ds >= 30) return false;
      size_t d = kDistBase[ds] + br.bits(kDistExtra[ds]);
      if (br.overrun || d > out.size() || len > limit - out.size()) return false;
      size_t from = out.size() - d;
      for (size_t i = 0; i < len; ++i) out.push_back(out[from + i]);
    }
  }
}

}  // namespace

bool inflateRaw(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected) {
  out.clear();
  const size_t limit = expected ? expected : kInflateLimit;
  if (expected) out.reserve(std::min<size_t>(expected, size_t(1) << 28));  // the size comes from the file
  BitReader br{src, n};
  int last;
  do {
    last = static_cast<int>(br.bits(1));
    uint32_t type = br.bits(2);
    if (br.overrun) return false;
    if (type == 0) {
      br.bitBuf = 0;
      br.bitCnt = 0;
      if (br.pos + 4 > n) return false;
      uint32_t len = src[br.pos] | (src[br.pos + 1] << 8);
      uint32_t nlen = src[br.pos + 2] | (src[br.pos + 3] << 8);
      br.pos += 4;
      if ((len ^ 0xFFFF) != nlen || br.pos + len > n || len > limit - out.size()) return false;
      out.insert(out.end(), src + br.pos, src + br.pos + len);
      br.pos += len;
    } else if (type == 1) {
      Huffman lit, dist;
      uint8_t l[288];
      int i = 0;
      for (; i < 144; ++i) l[i] = 8;
      for (; i < 256; ++i) l[i] = 9;
      for (; i < 280; ++i) l[i] = 7;
      for (; i < 288; ++i) l[i] = 8;
      build(lit, l, 288);
      uint8_t dl[30];
      for (int k = 0; k < 30; ++k) dl[k] = 5;
      build(dist, dl, 30);
      if (!codes(br, out, lit, dist, limit)) return false;
    } else if (type == 2) {
      int nlen = static_cast<int>(br.bits(5)) + 257;
      int ndist = static_cast<int>(br.bits(5)) + 1;
      int ncode = static_cast<int>(br.bits(4)) + 4;
      if (nlen > 286 || ndist > 30) return false;
      static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      uint8_t lengths[320] = {};
      for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<uint8_t>(br.bits(3));
      Huffman lencode;
      if (!build(lencode, lengths, 19)) return false;
      int idx = 0;
      uint8_t all[320] = {};
      while (idx < nlen + ndist) {
        int sym = decode(br, lencode);
        if (sym < 0) return false;
        if (sym < 16) {
          all[idx++] = static_cast<uint8_t>(sym);
        } else {
          int rep, val = 0;
          if (sym == 16) {
            if (idx == 0) return false;
            val = all[idx - 1];
            rep = 3 + static_cast<int>(br.bits(2));
          } else if (sym == 17) {
            rep = 3 + static_cast<int>(br.bits(3));
          } else {
            rep = 11 + static_cast<int>(br.bits(7));
          }
          if (idx + rep > nlen + ndist) return false;
          while (rep--) all[idx++] = static_cast<uint8_t>(val);
        }
      }
      Huffman lit, dist;
      if (!build(lit, all, nlen)) return false;
      if (!build(dist, all + nlen, ndist)) return false;
      if (!codes(br, out, lit, dist, limit)) return false;
    } else {
      return false;
    }
    if (br.overrun) return false;
  } while (!last);
  return true;
}

}  // namespace rs
