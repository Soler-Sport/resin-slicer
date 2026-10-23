// Common interface of the per-layer image encoders: the rasteriser feeds them runs of equal gray
// levels in scan order, and each file format turns that into its own byte stream.
#pragma once

#include <cstdint>
#include <vector>

namespace rs {

class RunEncoder {
 public:
  virtual ~RunEncoder() = default;
  virtual void put(uint8_t level, uint64_t count) = 0;
  virtual uint64_t pixels() const = 0;
  // Flushes pending state and returns the finished stream.
  virtual std::vector<uint8_t> finish() = 0;
};

}  // namespace rs
