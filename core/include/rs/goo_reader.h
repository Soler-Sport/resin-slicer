// Reader for Goo v5.1 files: header, tables, per-layer parameters and decoded images.
// Used for verification (tests, `rs_cli info`) and for previewing finished files.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/profile.h"

namespace rs {

struct GooInfo {
  std::string version, software, softwareVersion, created, machineName, machineType, profileName;
  int aa = 0, grey = 0, blur = 0;
  uint32_t layerCount = 0;
  int xres = 0, yres = 0;
  bool mirrorX = false, mirrorY = false;
  double dispW = 0, dispH = 0, dispZ = 0;
  double layerHeight = 0, exposure = 0, bottomExposure = 0, lightOff = 0;
  double liftHeight = 0, liftSpeed = 0, retractHeight = 0, retractSpeed = 0;  // normal layers, first stage
  std::vector<uint8_t> bigPreview565;  // kBigPreview squared, little-endian RGB565
  bool delayWait = false;
  uint32_t bottomLayers = 0;
  int transition = 0;
  uint32_t printSeconds = 0;
  double volume = 0, grams = 0, cost = 0;
  int partitions = 0, pixelBitWidth = 0;
  uint32_t ldtAddr = 0, idtAddr = 0, rdtAddr = 0;
  uint64_t fileSize = 0;
  bool md5Ok = false;

  struct Entry {
    uint32_t offset = 0, size = 0;
  };
  std::vector<Entry> layerDefs;  // one per layer
  std::vector<Entry> images;     // layer * partitions + partition
  Entry resin;
  uint32_t resinCount = 0;
};

bool readGooInfo(const std::string& path, GooInfo& info, std::string& err);
bool readGooLayerParams(const std::string& path, const GooInfo& info, uint32_t layer, double& z, LayerParams& lp,
                        std::string& err);
// Raw VUF blocks (wrapper and CR LF included) of one layer, one per partition.
bool readGooLayerBlocks(const std::string& path, const GooInfo& info, uint32_t layer,
                        std::vector<std::vector<uint8_t>>& blocks, std::string& err);
// Decodes and stitches a whole layer: xres*yres gray levels (0..2^bits-1), row major.
bool readGooLayer(const std::string& path, const GooInfo& info, uint32_t layer, std::vector<uint8_t>& levels,
                  std::string& err);

}  // namespace rs
