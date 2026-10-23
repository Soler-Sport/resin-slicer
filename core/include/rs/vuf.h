// Image codec used by Goo v5 layer sections ("VUF"): a stream of run and difference chunks over
// quantised gray levels, wrapped as 0x55 | data | ~sum(data) | CR LF.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/run_encoder.h"

namespace rs {

class VufEncoder : public RunEncoder {
 public:
  // `bitWidth` is the gray quantisation (3 => levels 0..7). Supported range: 1..3.
  explicit VufEncoder(int bitWidth);

  // Appends `count` pixels of `level` in scan order.
  void put(uint8_t level, uint64_t count) override;

  uint64_t pixels() const override { return total_; }
  // Flushes and returns the complete block (including wrapper and CR LF).
  std::vector<uint8_t> finish() override;

 private:
  void flush();
  void emitDiff(uint8_t level);
  void emitRepeat(uint64_t n);

  int bits_;
  int modulus_;
  uint8_t cur_ = 0;
  uint8_t pendLevel_ = 0;
  uint64_t pendCount_ = 0;
  uint64_t total_ = 0;
  std::vector<uint8_t> data_;
};

// Decodes a block produced by VufEncoder (or by a compatible writer). `out` receives
// exactly `pixels` levels. Returns false and fills `err` if the stream is malformed.
bool vufDecode(const uint8_t* block, size_t size, int bitWidth, uint8_t* out, uint64_t pixels, std::string* err);

}  // namespace rs
