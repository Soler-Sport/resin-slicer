// Scan-converts layer contours into gray levels, either straight into per-section run encoders
// (the production path, never materialises the full image) or into a plain bitmap.
#pragma once

#include <cstdint>
#include <vector>

#include "rs/run_encoder.h"
#include "rs/slicer.h"

namespace rs {

struct RasterSpec {
  int width = 0, height = 0;   // image size in pixels
  int partitions = 1;          // vertical strips, width must be divisible by it
  int maxLevel = 7;            // highest gray level (2^bits - 1)
  int aa = 1;                  // 1 = binary (pixel-centre sampling), >1 = exact area coverage
  int grayLevels = 0;          // with aa > 1: 0 = every level of the format, N >= 2 = coverage rounded to N levels
  // gray scale (as Gray Scale Level of CHITUBOX), with aa > 1: a pixel the layer touches gets its coverage mapped
  // into grayMin..grayMax (of 255) instead of 0..255, so a barely covered edge pixel still cures; grayMax 0 = off
  int grayMin = 0, grayMax = 0;
  double pxPerMmX = 1, pxPerMmY = 1;
  bool flipX = false, flipY = false;
  double shiftX = 0, shiftY = 0;  // added to every pixel coordinate (vendor origin convention)
};

// The gray scale of a print profile into a spec: the coverage levels, mapped into min..max (0..255, put in order).
inline void setGrayScale(RasterSpec& s, bool on, int min, int max) {
  s.grayMin = s.grayMax = 0;
  if (!on) return;
  if (s.aa < 2) s.aa = 2;  // it works on the coverage of the pixels
  const int lo = min < 0 ? 0 : min > 255 ? 255 : min, hi = max < 1 ? 1 : max > 255 ? 255 : max;
  s.grayMin = lo < hi ? lo : hi;
  s.grayMax = lo < hi ? hi : lo;
}

struct RasterStats {
  uint64_t levelSum = 0;   // sum of all pixel levels (divide by maxLevel for the cured area in pixels)
  uint64_t nonzero = 0;    // pixels with level > 0
};

// Streams the layer into `enc` (one encoder per partition, owned by the caller). What `cuts` cover (drain holes)
// is taken out of the layer.
RasterStats rasterizeToEncoders(const std::vector<Contour>& contours, const RasterSpec& spec,
                                const std::vector<RunEncoder*>& enc, const std::vector<Contour>* cuts = nullptr);

// Renders into `out` (width*height levels, row major). Intended for previews and tests.
// Returns the sum of all levels.
uint64_t rasterizeToBitmap(const std::vector<Contour>& contours, const RasterSpec& spec, std::vector<uint8_t>& out,
                           const std::vector<Contour>* cuts = nullptr);

}  // namespace rs
