// Writer for the Goo v5.1 container (little-endian header, layer/image/resin tables, VUF images,
// MD5 trailer).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/profile.h"

namespace rs {

constexpr int kSmallPreview = 116;
constexpr int kBigPreview = 290;

struct GooLayer {
  LayerParams params;
  double z = 0;                             // top of the layer in mm
  std::vector<std::vector<uint8_t>> parts;  // one finished VUF block per image section
};

struct GooStats {
  uint32_t printSeconds = 0;
  float volumeMm3 = 0, grams = 0, cost = 0;
};

struct GooWriteInput {
  PrinterProfile printer;
  PrintProfile print;
  ResinProfile resin;
  GooStats stats;
  std::string softwareName = "resin_slicer";
  std::string softwareVersion = "0.1.0";
  std::string createdTime;  // "YYYY-MM-DD HH:MM:SS", empty = now
  std::vector<uint8_t> smallPreview565;  // 116*116*2 bytes (little-endian RGB565)
  std::vector<uint8_t> bigPreview565;    // 290*290*2 bytes
  std::vector<GooLayer> layers;
};

bool writeGooV51(const std::string& path, const GooWriteInput& in, std::string& err);

}  // namespace rs
