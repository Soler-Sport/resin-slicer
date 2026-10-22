// Scan-converts layer contours into gray levels, either straight into per-partition VUF
// encoders (the production path, never materialises the full image) or into a plain bitmap.
#pragma once

#include <cstdint>
#include <vector>

#include "rs/slicer.h"
#include "rs/vuf.h"

namespace rs {

struct RasterSpec {
  int width = 0, height = 0;   // image size in pixels
  int partitions = 1;          // vertical strips, width must be divisible by it
  int maxLevel = 7;            // highest gray level (2^bits - 1)
  int aa = 1;                  // 1 = binary (pixel-centre sampling), >1 = sub-scanlines with exact x coverage
  double pxPerMmX = 1, pxPerMmY = 1;
  bool flipX = false, flipY = false;
};

// Streams the layer into `enc` (one encoder per partition). Returns the sum of all pixel levels
// (divide by maxLevel and multiply by the pixel area to get the cured area).
uint64_t rasterizeToEncoders(const std::vector<Contour>& contours, const RasterSpec& spec,
                             std::vector<VufEncoder>& enc);

// Renders into `out` (width*height levels, row major). Intended for previews and tests.
uint64_t rasterizeToBitmap(const std::vector<Contour>& contours, const RasterSpec& spec, std::vector<uint8_t>& out);

}  // namespace rs
