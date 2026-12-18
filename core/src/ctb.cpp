#include "rs/ctb.h"
#include "fs_path.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>

#include "rs/crypto.h"

namespace rs {

namespace {

// Container constants shared by every file of this format.
const uint8_t kKey[32] = {0xd0, 0x5b, 0x8e, 0x33, 0x71, 0xde, 0x3d, 0x1a, 0xe5, 0x4f, 0x22, 0xdd, 0xdf, 0x5b, 0xfd, 0x94,
                          0xab, 0x5d, 0x64, 0x3a, 0x9d, 0x7e, 0xbf, 0xaf, 0x42, 0x03, 0xf3, 0x10, 0xd8, 0x52, 0x2a, 0xea};
const uint8_t kIv[16] = {0x0f, 0x01, 0x0a, 0x05, 0x05, 0x0b, 0x06, 0x07, 0x08, 0x06, 0x0a, 0x0c, 0x0c, 0x0d, 0x09, 0x0f};
constexpr uint32_t kMagic = 0x12FD0107;
constexpr size_t kHeaderSize = 48, kSettingsSize = 288, kLayerDefSize = 88, kResinSize = 56;

const char kDisclaimer[] =
    "Layout and record format for the ctb and cbddlp file types are the copyrighted programs or codes of CBD "
    "Technology (China) Inc..The Customer or User shall not in any manner reproduce, distribute, modify, decompile, "
    "disassemble, decrypt, extract, reverse engineer, lease, assign, or sublicense the said programs or codes.";
static_assert(sizeof(kDisclaimer) - 1 == 320, "disclaimer block must be 320 bytes");

struct CtbSettings {
  uint64_t checksum = 0;
  uint32_t layerPointersOffset = 0;
  float displayWidth = 0, displayHeight = 0, machineZ = 0;
  uint32_t unknown1 = 0, unknown2 = 0;
  float totalHeight = 0, layerHeight = 0, exposure = 0, bottomExposure = 0, lightOff = 0;
  uint32_t bottomLayerCount = 0, resX = 0, resY = 0, layerCount = 0, largePreviewOffset = 0, smallPreviewOffset = 0,
           printTime = 0, projectorType = 1;
  float bottomLiftHeight = 0, bottomLiftSpeed = 0, liftHeight = 0, liftSpeed = 0, retractSpeed = 0, milliliters = 0,
        grams = 0, cost = 0, bottomLightOff = 0;
  uint32_t unknown3 = 1;
  uint16_t lightPwm = 255, bottomLightPwm = 255;
  uint32_t xorKey = 0;
  float bottomLiftHeight2 = 0, bottomLiftSpeed2 = 0, liftHeight2 = 0, liftSpeed2 = 0, retractHeight2 = 0,
        retractSpeed2 = 0, restAfterLift = 0;
  uint32_t machineNameOffset = 0, machineNameSize = 0;
  uint8_t antiAliasFlag = 7;
  uint16_t pad0 = 0;
  uint8_t perLayerSettings = 0;
  uint32_t timestampMinutes = 0, antiAliasLevel = 1;
  float restAfterRetract = 0, restAfterLift2 = 0;
  uint32_t transition = 0;
  float bottomRetractSpeed = 0, bottomRetractSpeed2 = 0;
  uint32_t pad1 = 0;
  float four1 = 4;
  uint32_t pad2 = 0;
  float four2 = 4, restAfterRetract2 = 0, restAfterLift3 = 0, restBeforeLift = 0, bottomRetractHeight2 = 0;
  uint32_t unknown6 = 0, unknown7 = 0, unknown8 = 1, lastLayerIndex = 0, pad3 = 0, pad4 = 0, pad5 = 0, pad6 = 0,
           disclaimerOffset = 0, disclaimerSize = 0, pad7 = 0, resinAddress = 0, pad8 = 0, pad9 = 0;
};

// Single ordered description of the 288-byte block, used for both reading and writing.
template <class F>
void visitSettings(CtbSettings& s, F&& f) {
  f(s.checksum); f(s.layerPointersOffset); f(s.displayWidth); f(s.displayHeight); f(s.machineZ);
  f(s.unknown1); f(s.unknown2); f(s.totalHeight); f(s.layerHeight); f(s.exposure); f(s.bottomExposure);
  f(s.lightOff); f(s.bottomLayerCount); f(s.resX); f(s.resY); f(s.layerCount); f(s.largePreviewOffset);
  f(s.smallPreviewOffset); f(s.printTime); f(s.projectorType); f(s.bottomLiftHeight); f(s.bottomLiftSpeed);
  f(s.liftHeight); f(s.liftSpeed); f(s.retractSpeed); f(s.milliliters); f(s.grams); f(s.cost); f(s.bottomLightOff);
  f(s.unknown3); f(s.lightPwm); f(s.bottomLightPwm); f(s.xorKey); f(s.bottomLiftHeight2); f(s.bottomLiftSpeed2);
  f(s.liftHeight2); f(s.liftSpeed2); f(s.retractHeight2); f(s.retractSpeed2); f(s.restAfterLift);
  f(s.machineNameOffset); f(s.machineNameSize); f(s.antiAliasFlag); f(s.pad0); f(s.perLayerSettings);
  f(s.timestampMinutes); f(s.antiAliasLevel); f(s.restAfterRetract); f(s.restAfterLift2); f(s.transition);
  f(s.bottomRetractSpeed); f(s.bottomRetractSpeed2); f(s.pad1); f(s.four1); f(s.pad2); f(s.four2);
  f(s.restAfterRetract2); f(s.restAfterLift3); f(s.restBeforeLift); f(s.bottomRetractHeight2); f(s.unknown6);
  f(s.unknown7); f(s.unknown8); f(s.lastLayerIndex); f(s.pad3); f(s.pad4); f(s.pad5); f(s.pad6);
  f(s.disclaimerOffset); f(s.disclaimerSize); f(s.pad7); f(s.resinAddress); f(s.pad8); f(s.pad9);
}

struct Out {
  std::vector<uint8_t> b;
  template <class T>
  void put(T v) {
    uint8_t t[sizeof(T)];
    std::memcpy(t, &v, sizeof(T));  // little-endian host
    b.insert(b.end(), t, t + sizeof(T));
  }
  void raw(const void* p, size_t n) {
    const uint8_t* q = static_cast<const uint8_t*>(p);
    b.insert(b.end(), q, q + n);
  }
};

struct In {
  const uint8_t* p;
  template <class T>
  void get(T& v) {
    std::memcpy(&v, p, sizeof(T));
    p += sizeof(T);
  }
};

uint32_t u32at(const std::vector<uint8_t>& d, size_t o) {
  uint32_t v = 0;
  if (o + 4 <= d.size()) std::memcpy(&v, &d[o], 4);
  return v;
}

}  // namespace

// ------------------------------------------------------------------ layer RLE

void CtbRleEncoder::flush() {
  if (!count_) return;
  uint64_t n = count_;
  while (n > 0) {
    const uint64_t run = std::min<uint64_t>(n, 0x0FFFFFFF);
    if (run == 1) {
      data_.push_back(level_ & 0x7F);
    } else {
      data_.push_back(static_cast<uint8_t>(0x80 | (level_ & 0x7F)));
      if (run < 0x80) {
        data_.push_back(static_cast<uint8_t>(run));
      } else if (run < 0x4000) {
        data_.push_back(static_cast<uint8_t>(0x80 | (run >> 8)));
        data_.push_back(static_cast<uint8_t>(run));
      } else if (run < 0x200000) {
        data_.push_back(static_cast<uint8_t>(0xC0 | (run >> 16)));
        data_.push_back(static_cast<uint8_t>(run >> 8));
        data_.push_back(static_cast<uint8_t>(run));
      } else {
        data_.push_back(static_cast<uint8_t>(0xE0 | (run >> 24)));
        data_.push_back(static_cast<uint8_t>(run >> 16));
        data_.push_back(static_cast<uint8_t>(run >> 8));
        data_.push_back(static_cast<uint8_t>(run));
      }
    }
    n -= run;
  }
  count_ = 0;
}

void CtbRleEncoder::put(uint8_t level, uint64_t count) {
  if (!count) return;
  total_ += count;
  if (count_ && level_ == level) {
    count_ += count;
    return;
  }
  flush();
  level_ = level;
  count_ = count;
}

std::vector<uint8_t> CtbRleEncoder::finish() {
  flush();
  return std::move(data_);
}

bool ctbRleDecode(const uint8_t* d, size_t size, uint8_t* out, uint64_t pixels, std::string* err) {
  auto fail = [&](const char* m) {
    if (err) *err = m;
    return false;
  };
  size_t i = 0;
  uint64_t px = 0;
  while (i < size) {
    const uint8_t c = d[i++];
    const uint8_t level = c & 0x7F;
    uint64_t n = 1;
    if (c & 0x80) {
      if (i >= size) return fail("truncated CTB run");
      const uint8_t b = d[i++];
      if (!(b & 0x80)) {
        n = b;
      } else if ((b & 0xC0) == 0x80) {
        if (i + 1 > size) return fail("truncated CTB run");
        n = (static_cast<uint64_t>(b & 0x3F) << 8) | d[i++];
      } else if ((b & 0xE0) == 0xC0) {
        if (i + 2 > size) return fail("truncated CTB run");
        n = (static_cast<uint64_t>(b & 0x1F) << 16) | (static_cast<uint64_t>(d[i]) << 8) | d[i + 1];
        i += 2;
      } else if ((b & 0xF0) == 0xE0) {
        if (i + 3 > size) return fail("truncated CTB run");
        n = (static_cast<uint64_t>(b & 0x0F) << 24) | (static_cast<uint64_t>(d[i]) << 16) |
            (static_cast<uint64_t>(d[i + 1]) << 8) | d[i + 2];
        i += 3;
      } else {
        return fail("bad CTB run length");
      }
    }
    if (px + n > pixels) return fail("CTB run exceeds image size");
    std::memset(out + px, level, static_cast<size_t>(n));
    px += n;
  }
  if (px != pixels) return fail("CTB layer shorter than image");
  return true;
}

void ctbCrypt(uint32_t seed, uint32_t layerIndex, uint8_t* data, size_t size) {
  const uint32_t key = seed * 0x2d83cdacu + 0xd8a83423u;
  uint32_t k = (layerIndex * 0x1e1530cdu + 0xec3d47cdu) * key;
  for (size_t i = 0; i < size; i += 4) {
    const size_t n = std::min<size_t>(4, size - i);
    for (size_t j = 0; j < n; ++j) data[i + j] ^= static_cast<uint8_t>(k >> (8 * j));
    k += key;
  }
}

std::vector<uint8_t> ctbEncodePreview(const std::vector<uint8_t>& rgb, int w, int h) {
  std::vector<uint8_t> out;
  const size_t total = static_cast<size_t>(w) * h;
  auto color = [&](size_t i) -> uint16_t {
    return static_cast<uint16_t>(((rgb[i * 3] >> 3) << 11) | ((rgb[i * 3 + 1] >> 3) << 6) | (rgb[i * 3 + 2] >> 3));
  };
  auto put16 = [&](uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>(v >> 8));
  };
  for (size_t i = 0; i < total;) {
    const uint16_t c = color(i);
    size_t n = 1;
    while (i + n < total && n < 4095 && color(i + n) == c) ++n;
    if (n == 1) {
      put16(c);
    } else {
      put16(static_cast<uint16_t>(c | 0x20));
      put16(static_cast<uint16_t>(0x3000 | (n - 1)));
    }
    i += n;
  }
  return out;
}

bool ctbDecodePreview(const uint8_t* d, size_t size, int w, int h, std::vector<uint8_t>& rgb) {
  const size_t total = static_cast<size_t>(w) * h;
  rgb.assign(total * 3, 0);
  size_t px = 0;
  for (size_t i = 0; i + 1 < size;) {
    const uint16_t c = static_cast<uint16_t>(d[i] | (d[i + 1] << 8));
    i += 2;
    size_t n = 1;
    if (c & 0x20) {
      if (i + 1 >= size) return false;
      n = ((d[i] | (d[i + 1] << 8)) & 0x0FFF) + 1u;
      i += 2;
    }
    if (px + n > total) return false;
    const uint8_t r = static_cast<uint8_t>((c >> 11) << 3), g = static_cast<uint8_t>(((c >> 6) & 0x1F) << 3),
                  b = static_cast<uint8_t>((c & 0x1F) << 3);
    for (; n; --n, ++px) {
      rgb[px * 3] = r;
      rgb[px * 3 + 1] = g;
      rgb[px * 3 + 2] = b;
    }
  }
  return px == total;
}

// --------------------------------------------------------------------- writer

bool writeCtb5(const std::string& path, const CtbWriteInput& in, std::string& err) {
  const PrinterProfile& pr = in.printer;
  const PrintProfile& pp = in.print;
  const CtbConsts& cc = pr.ctb;
  if (in.layers.empty()) {
    err = "no layers to write";
    return false;
  }
  const uint32_t LC = static_cast<uint32_t>(in.layers.size());

  std::vector<uint8_t> rgb = in.previewRgb;
  const size_t previewBytes = static_cast<size_t>(cc.previewWidth) * cc.previewHeight * 3;
  if (rgb.size() != previewBytes) {
    rgb.assign(previewBytes, 0);
    for (size_t i = 0; i < previewBytes; i += 3) rgb[i] = rgb[i + 1] = rgb[i + 2] = 8;
  }
  const std::vector<uint8_t> preview = ctbEncodePreview(rgb, cc.previewWidth, cc.previewHeight);

  uint32_t key = in.xorKey;
  if (!key) {
    std::random_device rd;
    key = rd() | 1u;
  }
  const uint32_t minutes = in.timestampMinutes ? in.timestampMinutes : static_cast<uint32_t>(std::time(nullptr) / 60);

  const std::string machine = pr.machineType;
  const std::string resinType = in.resin.type.empty() ? "Standard" : in.resin.type;
  const std::string strings[3] = {resinType, in.resin.name.empty() ? "Resin" : in.resin.name, pp.name};
  size_t stringBytes = 0;
  for (const auto& s : strings) stringBytes += s.size();

  const uint32_t largeOff = static_cast<uint32_t>(kHeaderSize + kSettingsSize);
  const uint32_t smallOff = largeOff + 16 + static_cast<uint32_t>(preview.size());
  const uint32_t nameOff = smallOff + 16 + static_cast<uint32_t>(preview.size());
  const uint32_t disclaimerOff = nameOff + static_cast<uint32_t>(machine.size());
  const uint32_t resinOff = disclaimerOff + 320;
  const uint32_t tableOff = resinOff + static_cast<uint32_t>(kResinSize - 16 + stringBytes);
  const uint32_t layersOff = tableOff + 16 * LC;
  // Where each layer block goes (its fields, its encrypted data, then its area and a zero word): worked out first,
  // so that the blocks can be written one by one later instead of all of them held in memory once more.
  std::vector<uint32_t> defOffsets(LC);
  uint32_t maxData = 0;
  uint64_t end = layersOff;
  for (uint32_t i = 0; i < LC; ++i) {
    defOffsets[i] = static_cast<uint32_t>(std::min<uint64_t>(end, UINT32_MAX));
    maxData = std::max<uint32_t>(maxData, static_cast<uint32_t>(in.layers[i].rle.size()));
    end += kLayerDefSize + in.layers[i].rle.size() + 8;
  }
  if (end + 32 + 4 > UINT32_MAX) {  // every place in the file is a 32-bit number: the printer would read wrong bytes
    err = "the slice file would be larger than 4 GB, more than the CTB format can address";
    return false;
  }
  const uint32_t sigOff = static_cast<uint32_t>(end);

  const LayerParams bottom = layerParams(pp, 0);
  CtbSettings s;
  s.layerPointersOffset = tableOff;
  s.displayWidth = static_cast<float>(pr.sizeX);
  s.displayHeight = static_cast<float>(pr.sizeY);
  s.machineZ = static_cast<float>(pr.sizeZ);
  s.layerHeight = static_cast<float>(pp.layerHeight);
  s.exposure = static_cast<float>(pp.exposure);
  s.bottomExposure = static_cast<float>(pp.bottomExposure);
  s.lightOff = static_cast<float>(pp.lightOffDelay);
  s.bottomLightOff = static_cast<float>(pp.bottomLightOffDelay);
  s.bottomLayerCount = static_cast<uint32_t>(pp.bottomLayers);
  s.resX = static_cast<uint32_t>(pr.xres);
  s.resY = static_cast<uint32_t>(pr.yres);
  s.layerCount = LC;
  s.largePreviewOffset = largeOff;
  s.smallPreviewOffset = smallOff;
  s.printTime = in.stats.printSeconds;
  s.projectorType = cc.projectorType;
  s.bottomLiftHeight = static_cast<float>(bottom.liftHeight);
  s.bottomLiftSpeed = static_cast<float>(bottom.liftSpeed);
  s.liftHeight = static_cast<float>(pp.liftHeight);
  s.liftSpeed = static_cast<float>(pp.liftSpeed);
  s.retractSpeed = static_cast<float>(pp.retractSpeed);
  s.milliliters = in.stats.volumeMm3 / 1000.f;
  s.grams = in.stats.grams;
  s.cost = in.stats.cost;
  s.unknown3 = cc.unknown3;
  s.lightPwm = static_cast<uint16_t>(pp.pwm);
  s.bottomLightPwm = static_cast<uint16_t>(pp.bottomPwm);
  s.xorKey = key;
  s.bottomLiftHeight2 = static_cast<float>(bottom.liftHeight2);
  s.bottomLiftSpeed2 = static_cast<float>(bottom.liftSpeed2);
  s.liftHeight2 = static_cast<float>(pp.liftHeight2);
  s.liftSpeed2 = static_cast<float>(pp.liftSpeed2);
  s.retractHeight2 = static_cast<float>(pp.liftHeight2 > 0 ? pp.liftHeight2 : 0);
  s.retractSpeed2 = static_cast<float>(pp.retractSpeed2);
  s.restAfterLift = static_cast<float>(pp.waitAfterLift);
  s.machineNameOffset = nameOff;
  s.machineNameSize = static_cast<uint32_t>(machine.size());
  s.antiAliasFlag = cc.antiAliasFlag;
  s.timestampMinutes = minutes;
  s.antiAliasLevel = cc.antiAliasLevel;
  s.restAfterRetract = static_cast<float>(cc.restAfterRetract);
  s.transition = static_cast<uint32_t>(pp.transitionLayers);
  s.bottomRetractSpeed = static_cast<float>(pp.bottomRetractSpeed);
  s.bottomRetractSpeed2 = static_cast<float>(pp.bottomRetractSpeed2);
  s.four1 = static_cast<float>(cc.four1);
  s.four2 = static_cast<float>(cc.four2);
  s.restAfterRetract2 = static_cast<float>(cc.restAfterRetract2);
  s.restBeforeLift = static_cast<float>(cc.restBeforeLift);
  s.unknown6 = cc.settingsUnknown6;
  s.unknown7 = maxData;
  s.unknown8 = cc.unknown8;
  s.lastLayerIndex = LC;
  s.pad3 = s.pad4 = s.pad5 = s.pad6 = cc.pad3to6;  // meaning unknown; differs between printer models
  s.pad7 = 1;
  s.disclaimerOffset = disclaimerOff;
  s.disclaimerSize = 320;
  s.resinAddress = resinOff;

  Out plain;
  visitSettings(s, [&](auto& v) { plain.put(v); });
  if (plain.b.size() != kSettingsSize) {
    err = "internal error: settings block has the wrong size";
    return false;
  }
  std::vector<uint8_t> encSettings(kSettingsSize);
  aesCbcEncrypt(kKey, kIv, plain.b.data(), kSettingsSize, encSettings.data());

  Out f;
  f.put<uint32_t>(kMagic);
  f.put<uint32_t>(static_cast<uint32_t>(kSettingsSize));
  f.put<uint32_t>(static_cast<uint32_t>(kHeaderSize));
  f.put<uint32_t>(0);
  f.put<uint32_t>(5);
  f.put<uint32_t>(32);
  f.put<uint32_t>(sigOff);
  f.put<uint32_t>(0);
  f.put<uint16_t>(1);
  f.put<uint16_t>(1);
  f.put<uint32_t>(0);
  f.put<uint32_t>(cc.headerUnknown7);
  f.put<uint32_t>(0);
  f.raw(encSettings.data(), encSettings.size());

  for (uint32_t off : {largeOff, smallOff}) {
    f.put<uint32_t>(static_cast<uint32_t>(cc.previewWidth));
    f.put<uint32_t>(static_cast<uint32_t>(cc.previewHeight));
    f.put<uint32_t>(off + 16);
    f.put<uint32_t>(static_cast<uint32_t>(preview.size()));
    f.raw(preview.data(), preview.size());
  }
  f.raw(machine.data(), machine.size());
  f.raw(kDisclaimer, 320);

  // Resin block: two zero words, (offset,size) of three strings, density, zero, then the strings.
  const uint32_t strBase = resinOff + 40;
  f.put<uint32_t>(0);
  f.put<uint32_t>(0);
  uint32_t so = strBase;
  for (const auto& str : strings) {
    f.put<uint32_t>(so);
    f.put<uint32_t>(static_cast<uint32_t>(str.size()));
    so += static_cast<uint32_t>(str.size());
  }
  f.put<float>(static_cast<float>(in.resin.density));
  f.put<uint32_t>(0);
  for (const auto& str : strings) f.raw(str.data(), str.size());

  for (uint32_t i = 0; i < LC; ++i) {
    f.put<uint32_t>(defOffsets[i]);
    f.put<uint32_t>(0);
    f.put<uint32_t>(static_cast<uint32_t>(kLayerDefSize));
    f.put<uint32_t>(0);
  }

  std::ofstream out(rs::fsPath(path + ".part"), std::ios::binary | std::ios::trunc);
  if (!out) {
    err = "cannot create file: " + path;
    return false;
  }
  // the file ends with the CRC-32 of everything before it: counted on as each piece goes out
  uint32_t crc = 0;
  auto write = [&](const std::vector<uint8_t>& b) {
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    crc = crc32(b.data(), b.size(), crc);
  };
  write(f.b);
  Out block;
  for (uint32_t i = 0; i < LC && out; ++i) {
    const CtbLayer& L = in.layers[i];
    const LayerParams& lp = L.params;
    std::vector<uint8_t> enc = L.rle;
    ctbCrypt(key, i, enc.data(), enc.size());
    block.b.clear();
    block.put<uint32_t>(static_cast<uint32_t>(kLayerDefSize));
    block.put<float>(static_cast<float>(L.z));
    block.put<float>(static_cast<float>(lp.exposure));
    block.put<float>(static_cast<float>(lp.lightOff));
    block.put<uint32_t>(defOffsets[i] + static_cast<uint32_t>(kLayerDefSize));
    block.put<uint32_t>(0);
    block.put<uint32_t>(static_cast<uint32_t>(enc.size()));
    block.put<uint32_t>(0);
    block.put<uint32_t>(0);
    block.put<uint32_t>(0);
    block.put<float>(static_cast<float>(lp.liftHeight));
    block.put<float>(static_cast<float>(lp.liftSpeed));
    block.put<float>(static_cast<float>(lp.liftHeight2));
    block.put<float>(static_cast<float>(lp.liftSpeed2));
    block.put<float>(static_cast<float>(lp.retractSpeed));
    block.put<float>(static_cast<float>(lp.retractHeight2));
    block.put<float>(static_cast<float>(lp.retractSpeed2));
    block.put<float>(static_cast<float>(lp.waitAfterLift));
    block.put<float>(0.f);
    block.put<float>(static_cast<float>(cc.restAfterRetract));
    block.put<float>(static_cast<float>(lp.pwm));
    block.put<uint32_t>(0);
    block.raw(enc.data(), enc.size());
    block.put<float>(L.areaMm2);
    block.put<uint32_t>(0);
    write(block.b);
  }

  // Signature: AES-CBC of SHA-256 over the 8-byte checksum value (zero in this format revision).
  const uint8_t zero8[8] = {};
  const auto digest = sha256(zero8, 8);
  std::vector<uint8_t> sig(32);
  aesCbcEncrypt(kKey, kIv, digest.data(), 32, sig.data());
  write(sig);
  Out tail;
  tail.put<uint32_t>(crc);
  write(tail.b);
  out.close();
  return rs::commitPart(path, static_cast<bool>(out), err);
}

// --------------------------------------------------------------------- reader

bool readCtbInfo(const std::string& path, CtbInfo& info, std::string& err) {
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (d.size() < kHeaderSize + kSettingsSize + 40 || u32at(d, 0) != kMagic) {
    err = "not a CTB v5 file";
    return false;
  }
  info = CtbInfo{};
  info.version = u32at(d, 16);
  if (info.version != 5 || u32at(d, 4) != kSettingsSize) {
    err = "unsupported CTB version " + std::to_string(info.version);
    return false;
  }
  const uint32_t settingsOff = u32at(d, 8), sigOff = u32at(d, 24);
  if (uint64_t(settingsOff) + kSettingsSize > d.size() || uint64_t(sigOff) + 36 > d.size()) {
    err = "truncated CTB file";
    return false;
  }
  std::vector<uint8_t> plain(kSettingsSize);
  aesCbcDecrypt(kKey, kIv, &d[settingsOff], kSettingsSize, plain.data());
  CtbSettings s;
  In rd{plain.data()};
  visitSettings(s, [&](auto& v) { rd.get(v); });

  info.xres = s.resX;
  info.yres = s.resY;
  info.layerCount = s.layerCount;
  info.bottomLayers = s.bottomLayerCount;
  info.transition = s.transition;
  info.xorKey = s.xorKey;
  info.printSeconds = s.printTime;
  info.layerHeight = s.layerHeight;
  info.exposure = s.exposure;
  info.bottomExposure = s.bottomExposure;
  info.displayW = s.displayWidth;
  info.displayH = s.displayHeight;
  info.machineZ = s.machineZ;
  info.milliliters = s.milliliters;
  info.grams = s.grams;
  info.liftHeight = s.liftHeight;
  info.liftSpeed = s.liftSpeed;
  info.retractSpeed = s.retractSpeed;
  info.bottomLiftHeight = s.bottomLiftHeight;
  info.bottomLiftSpeed = s.bottomLiftSpeed;
  info.lightOff = s.lightOff;
  // large preview: width, height, data offset, data size, then the 15-bit colour runs
  const size_t po = s.largePreviewOffset;
  if (uint64_t(po) + 16 <= d.size()) {
    const uint32_t pw = u32at(d, po), ph = u32at(d, po + 4), pd = u32at(d, po + 8), ps = u32at(d, po + 12);
    constexpr uint32_t kMaxPreviewSide = 4096;
    if (pw && ph && pw <= kMaxPreviewSide && ph <= kMaxPreviewSide && uint64_t(pd) + ps <= d.size() &&
        ctbDecodePreview(&d[pd], ps, static_cast<int>(pw), static_cast<int>(ph), info.previewRgb)) {
      info.previewW = static_cast<int>(pw);
      info.previewH = static_cast<int>(ph);
    } else {
      info.previewRgb.clear();
    }
  }
  if (uint64_t(s.machineNameOffset) + s.machineNameSize <= d.size())
    info.machineName.assign(reinterpret_cast<const char*>(&d[s.machineNameOffset]), s.machineNameSize);

  if (uint64_t(s.layerPointersOffset) + uint64_t(s.layerCount) * 16 > d.size() ||
      uint64_t(s.resX) * s.resY > (uint64_t(1) << 31)) {
    err = "layer table or image size does not fit the file";
    return false;
  }
  for (uint32_t i = 0; i < s.layerCount; ++i) {
    const size_t e = s.layerPointersOffset + static_cast<size_t>(i) * 16;
    CtbInfo::Layer L;
    L.defOffset = u32at(d, e);
    if (L.defOffset + kLayerDefSize > d.size()) {
      err = "layer table points outside the file";
      return false;
    }
    std::memcpy(&L.z, &d[L.defOffset + 4], 4);
    std::memcpy(&L.exposure, &d[L.defOffset + 8], 4);
    L.dataOffset = u32at(d, L.defOffset + 16);
    L.dataSize = u32at(d, L.defOffset + 24);
    if (static_cast<size_t>(L.dataOffset) + L.dataSize + 4 <= d.size())
      std::memcpy(&L.areaMm2, &d[static_cast<size_t>(L.dataOffset) + L.dataSize], 4);
    info.layers.push_back(L);
  }

  const uint8_t zero8[8] = {};
  const auto digest = sha256(zero8, 8);
  uint8_t want[32];
  aesCbcEncrypt(kKey, kIv, digest.data(), 32, want);
  info.signatureOk = s.checksum == 0 && std::memcmp(want, &d[sigOff], 32) == 0;
  info.crcOk = crc32(d.data(), d.size() - 4) == u32at(d, d.size() - 4);
  return true;
}

bool readCtbLayer(const std::string& path, const CtbInfo& info, uint32_t layer, std::vector<uint8_t>& levels,
                  std::string& err) {
  if (layer >= info.layerCount) {
    err = "layer index out of range";
    return false;
  }
  const CtbInfo::Layer& L = info.layers[layer];
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  f.seekg(0, std::ios::end);
  const uint64_t fileSize = static_cast<uint64_t>(f.tellg());
  if (uint64_t(L.dataOffset) + L.dataSize > fileSize) {
    err = "layer data outside the file";
    return false;
  }
  std::vector<uint8_t> data(L.dataSize);
  f.seekg(L.dataOffset);
  f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (static_cast<size_t>(f.gcount()) != data.size()) {
    err = "cannot read layer data";
    return false;
  }
  ctbCrypt(info.xorKey, layer, data.data(), data.size());
  levels.assign(static_cast<size_t>(info.xres) * info.yres, 0);
  return ctbRleDecode(data.data(), data.size(), levels.data(), levels.size(), &err);
}

}  // namespace rs
