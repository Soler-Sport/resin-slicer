#include "rs/vuf.h"

#include <algorithm>
#include <cstring>

namespace rs {

namespace {
// Repeat length field carries 4 bits in the tag plus up to 3 extra bytes (8 bits each).
constexpr uint64_t kMaxRepeat = (1ull << 28);  // field + 1 must stay below 2^28
}  // namespace

VufEncoder::VufEncoder(int bitWidth) : bits_(std::clamp(bitWidth, 1, 3)), modulus_(1 << (std::clamp(bitWidth, 1, 3) + 2)) {
  data_.reserve(4096);
}

void VufEncoder::emitDiff(uint8_t level) {
  // Signed 6 bit difference, taken modulo (2^(bits+2)): a rise is stored as (d - M), a fall as (d + M).
  const int d = static_cast<int>(level) - static_cast<int>(cur_);
  const int code = d > 0 ? d - modulus_ : d + modulus_;
  data_.push_back(static_cast<uint8_t>(0x80 | (code & 0x3F)));
}

void VufEncoder::emitRepeat(uint64_t n) {
  const uint64_t field = n - 1;
  int extra = field < (1u << 4) ? 0 : field < (1u << 12) ? 1 : field < (1u << 20) ? 2 : 3;
  data_.push_back(static_cast<uint8_t>(0x40 | (extra << 4) | (field & 0xF)));
  if (extra >= 1) data_.push_back(static_cast<uint8_t>((field >> 4) & 0xFF));
  if (extra >= 2) data_.push_back(static_cast<uint8_t>((field >> 12) & 0xFF));
  if (extra >= 3) data_.push_back(static_cast<uint8_t>((field >> 20) & 0xFF));
}

void VufEncoder::flush() {
  uint64_t count = pendCount_;
  if (!count) return;
  if (pendLevel_ != cur_) {
    emitDiff(pendLevel_);
    cur_ = pendLevel_;
    --count;
  }
  while (count > 0) {
    const uint64_t n = std::min<uint64_t>(count, kMaxRepeat);
    emitRepeat(n);
    count -= n;
  }
  pendCount_ = 0;
}

void VufEncoder::put(uint8_t level, uint64_t count) {
  if (!count) return;
  total_ += count;
  if (pendCount_ && pendLevel_ == level) {
    pendCount_ += count;
    return;
  }
  flush();
  pendLevel_ = level;
  pendCount_ = count;
}

std::vector<uint8_t> VufEncoder::finish() {
  flush();
  uint8_t sum = 0;
  for (uint8_t b : data_) sum = static_cast<uint8_t>(sum + b);
  std::vector<uint8_t> blk;
  blk.reserve(data_.size() + 4);
  blk.push_back(0x55);
  blk.insert(blk.end(), data_.begin(), data_.end());
  blk.push_back(static_cast<uint8_t>(~sum));
  blk.push_back(0x0D);
  blk.push_back(0x0A);
  return blk;
}

bool vufDecode(const uint8_t* block, size_t size, int bitWidth, uint8_t* out, uint64_t pixels, std::string* err) {
  auto fail = [&](const char* m) {
    if (err) *err = m;
    return false;
  };
  if (size < 5 || block[0] != 0x55) return fail("bad VUF block header");
  if (block[size - 2] != 0x0D || block[size - 1] != 0x0A) return fail("missing CR LF after VUF block");
  const uint8_t* data = block + 1;
  const size_t n = size - 4;
  uint8_t sum = 0;
  for (size_t i = 0; i < n; ++i) sum = static_cast<uint8_t>(sum + data[i]);
  if (block[size - 3] != static_cast<uint8_t>(~sum)) return fail("VUF checksum mismatch");

  const int bw = std::clamp(bitWidth, 1, 3);
  const int modulus = 1 << (bw + 2);
  uint8_t cur = 0;
  uint64_t px = 0;
  size_t p = 0;
  while (p < n) {
    const uint8_t tag = data[p];
    const int type = tag >> 6;
    if (type == 1) {
      const int extra = (tag >> 4) & 3;
      if (p + 1 + extra > n) return fail("truncated VUF run");
      uint64_t field = tag & 0xF;
      for (int k = 0; k < extra; ++k) field |= static_cast<uint64_t>(data[p + 1 + k]) << (4 + 8 * k);
      const uint64_t cnt = field + 1;
      if (px + cnt > pixels) return fail("VUF run exceeds image size");
      std::memset(out + px, cur, static_cast<size_t>(cnt));
      px += cnt;
      p += 1 + extra;
    } else if (type == 2) {
      int d = tag & 0x3F;
      if (d >= 32) d -= 64;
      int v = ((cur + d) % modulus + modulus) % modulus;
      if (v >= (1 << bw)) return fail("VUF level out of range");
      cur = static_cast<uint8_t>(v);
      if (px >= pixels) return fail("VUF stream exceeds image size");
      out[px++] = cur;
      ++p;
    } else {
      return fail("unsupported VUF chunk type");
    }
  }
  if (px != pixels) return fail("VUF stream shorter than image");
  return true;
}

}  // namespace rs
