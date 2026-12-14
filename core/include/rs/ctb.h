// CTB v5 container (ELEGOO Saturn 4 Ultra and compatible printers).
// Layout, per file: header(48) | settings(288, AES-CBC) | large preview | small preview | machine name |
// disclaimer text | resin block | layer table | layers (definition 88 | XOR-encrypted RLE | area) |
// signature(32) | CRC32(4). Reconstructed from a vendor-written sample; see README for what is verified.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/profile.h"
#include "rs/run_encoder.h"

namespace rs {

// Gray-level RLE of one layer: a single byte for a lone pixel, otherwise level|0x80 followed by a
// 1-4 byte run length. Levels are 7 bit (0..127).
class CtbRleEncoder : public RunEncoder {
 public:
  void put(uint8_t level, uint64_t count) override;
  uint64_t pixels() const override { return total_; }
  std::vector<uint8_t> finish() override;

 private:
  void flush();
  std::vector<uint8_t> data_;
  uint8_t level_ = 0;
  uint64_t count_ = 0, total_ = 0;
};

bool ctbRleDecode(const uint8_t* data, size_t size, uint8_t* out, uint64_t pixels, std::string* err);

// Symmetric stream cipher applied to every layer's data (seed = header key, index = layer number).
void ctbCrypt(uint32_t seed, uint32_t layerIndex, uint8_t* data, size_t size);

// 15-bit colour runs used by the embedded previews.
std::vector<uint8_t> ctbEncodePreview(const std::vector<uint8_t>& rgb888, int width, int height);
// Back to RGB888 (width*height*3); false when the runs do not fill the image exactly.
bool ctbDecodePreview(const uint8_t* data, size_t size, int width, int height, std::vector<uint8_t>& rgb888);

struct CtbLayer {
  LayerParams params;
  double z = 0;               // top of the layer, mm
  std::vector<uint8_t> rle;   // plain RLE, the writer encrypts it
  float areaMm2 = 0;          // cured area of the layer
};

struct CtbWriteInput {
  PrinterProfile printer;
  PrintProfile print;
  ResinProfile resin;
  JobStats stats;
  std::vector<CtbLayer> layers;
  std::vector<uint8_t> previewRgb;  // printer.ctb.previewWidth * previewHeight * 3 (empty = dark placeholder)
  uint32_t xorKey = 0;              // 0 = random
  uint32_t timestampMinutes = 0;    // 0 = now (unix minutes)
};

bool writeCtb5(const std::string& path, const CtbWriteInput& in, std::string& err);

struct CtbInfo {
  uint32_t version = 0;
  bool crcOk = false, signatureOk = false;
  uint32_t xres = 0, yres = 0, layerCount = 0, bottomLayers = 0, transition = 0, xorKey = 0, printSeconds = 0;
  float layerHeight = 0, exposure = 0, bottomExposure = 0, displayW = 0, displayH = 0, machineZ = 0;
  float milliliters = 0, grams = 0;
  float liftHeight = 0, liftSpeed = 0, retractSpeed = 0, bottomLiftHeight = 0, bottomLiftSpeed = 0, lightOff = 0;
  std::string machineName;
  int previewW = 0, previewH = 0;
  std::vector<uint8_t> previewRgb;  // the large preview, RGB888; empty when it cannot be decoded
  struct Layer {
    uint32_t defOffset = 0, dataOffset = 0, dataSize = 0;
    float z = 0, exposure = 0, areaMm2 = 0;
  };
  std::vector<Layer> layers;
};

bool readCtbInfo(const std::string& path, CtbInfo& info, std::string& err);
// Decoded gray levels of one layer (xres*yres, row major, 0..127).
bool readCtbLayer(const std::string& path, const CtbInfo& info, uint32_t layer, std::vector<uint8_t>& levels,
                  std::string& err);

}  // namespace rs
