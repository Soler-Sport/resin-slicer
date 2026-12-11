#include "rs/goo_reader.h"
#include "fs_path.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#include "rs/goo_writer.h"
#include "rs/md5.h"
#include "rs/vuf.h"

namespace rs {

namespace {

struct Cursor {
  const std::vector<uint8_t>& b;
  size_t pos = 0;
  bool bad = false;
  bool need(size_t n) {
    if (pos + n > b.size()) bad = true;
    return !bad;
  }
  uint32_t u8() { return need(1) ? b[pos++] : 0; }
  uint32_t u16() { uint32_t a = u8(); return a | (u8() << 8); }
  uint32_t u32() { uint32_t a = u16(); return a | (u16() << 16); }
  double f32() {
    uint32_t v = u32();
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  std::string str(size_t n) {
    if (!need(n)) return {};
    std::string s(reinterpret_cast<const char*>(&b[pos]), n);
    pos += n;
    size_t z = s.find('\0');
    return z == std::string::npos ? s : s.substr(0, z);
  }
  void skip(size_t n) { if (need(n)) pos += n; }
};

bool readAt(std::ifstream& f, uint64_t off, uint64_t n, std::vector<uint8_t>& out, uint64_t fileSize) {
  if (off > fileSize || n > fileSize - off) return false;
  out.resize(static_cast<size_t>(n));
  f.clear();
  f.seekg(static_cast<std::streamoff>(off));
  f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n));
  return static_cast<size_t>(f.gcount()) == n;
}

}  // namespace

bool readGooInfo(const std::string& path, GooInfo& info, std::string& err) {
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  f.seekg(0, std::ios::end);
  info = GooInfo{};
  info.fileSize = static_cast<uint64_t>(f.tellg());
  const size_t headBytes = static_cast<size_t>(std::min<uint64_t>(info.fileSize, 196000));
  std::vector<uint8_t> head;
  if (!readAt(f, 0, headBytes, head, info.fileSize)) {
    err = "cannot read header";
    return false;
  }
  Cursor c{head};
  info.version = c.str(4);
  if (info.version != "V5.1") {
    err = "unsupported Goo version: " + info.version;
    return false;
  }
  c.skip(8);
  info.software = c.str(32);
  info.softwareVersion = c.str(24);
  info.created = c.str(24);
  info.machineName = c.str(32);
  info.machineType = c.str(32);
  info.profileName = c.str(32);
  info.aa = static_cast<int>(c.u16());
  info.grey = static_cast<int>(c.u16());
  info.blur = static_cast<int>(c.u16());
  c.skip(kSmallPreview * kSmallPreview * 2 + 2);
  if (c.need(kBigPreview * kBigPreview * 2))
    info.bigPreview565.assign(head.begin() + static_cast<std::ptrdiff_t>(c.pos),
                              head.begin() + static_cast<std::ptrdiff_t>(c.pos + kBigPreview * kBigPreview * 2));
  c.skip(kBigPreview * kBigPreview * 2 + 2);
  info.layerCount = c.u32();
  info.xres = static_cast<int>(c.u16());
  info.yres = static_cast<int>(c.u16());
  info.mirrorX = c.u8() != 0;
  info.mirrorY = c.u8() != 0;
  info.dispW = c.f32();
  info.dispH = c.f32();
  info.dispZ = c.f32();
  info.layerHeight = c.f32();
  info.exposure = c.f32();
  info.delayWait = c.u8() != 0;
  info.lightOff = c.f32();
  c.skip(6 * 4);  // bottom + normal waits
  info.bottomExposure = c.f32();
  info.bottomLayers = c.u32();
  // eight (height, speed) pairs: lift bottom, lift normal, retract bottom, retract normal, then the second stages
  c.skip(2 * 4);
  info.liftHeight = c.f32();
  info.liftSpeed = c.f32();
  c.skip(2 * 4);
  info.retractHeight = c.f32();
  info.retractSpeed = c.f32();
  c.skip(8 * 4);
  c.skip(2 + 2 + 1);
  info.printSeconds = c.u32();
  info.volume = c.f32();
  info.grams = c.f32();
  info.cost = c.f32();
  c.skip(8 + 4 + 1);
  info.transition = static_cast<int>(c.u16());
  info.partitions = static_cast<int>(c.u8());
  info.ldtAddr = c.u32();
  info.idtAddr = c.u32();
  info.rdtAddr = c.u32();
  c.skip(1);
  info.pixelBitWidth = static_cast<int>(c.u8());
  if (c.bad || info.layerCount == 0 || info.partitions <= 0 || info.xres % info.partitions != 0) {
    err = "truncated or malformed header";
    return false;
  }

  const uint64_t LC = info.layerCount, P = static_cast<uint64_t>(info.partitions);
  std::vector<uint8_t> t;
  if (!readAt(f, info.ldtAddr, 1 + 8 * LC, t, info.fileSize) || t[0] != 0xA1) {
    err = "bad layer definition table";
    return false;
  }
  Cursor lc{t, 1};
  for (uint64_t i = 0; i < LC; ++i) {
    GooInfo::Entry e;
    e.offset = lc.u32();
    e.size = lc.u32();
    info.layerDefs.push_back(e);
  }
  if (!readAt(f, info.idtAddr, 1 + 8 * LC * P, t, info.fileSize) || t[0] != 0xA2) {
    err = "bad image table";
    return false;
  }
  Cursor ic{t, 1};
  for (uint64_t i = 0; i < LC * P; ++i) {
    GooInfo::Entry e;
    e.offset = ic.u32();
    e.size = ic.u32();
    info.images.push_back(e);
  }
  if (!readAt(f, info.rdtAddr, 5, t, info.fileSize) || t[0] != 0xA3) {
    err = "bad resin table";
    return false;
  }
  Cursor rc{t, 1};
  info.resinCount = rc.u32();
  if (info.resinCount) {
    if (!readAt(f, info.rdtAddr + 5, 8, t, info.fileSize)) {
      err = "bad resin entry";
      return false;
    }
    Cursor re{t};
    info.resin.offset = re.u32();
    info.resin.size = re.u32();
  }

  // Integrity trailer: last 32 bytes are the hex MD5 of everything before them.
  if (info.fileSize > 32) {
    Md5 md5;
    f.clear();
    f.seekg(0);
    std::vector<char> buf(1 << 20);
    uint64_t left = info.fileSize - 32;
    while (left) {
      size_t n = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
      f.read(buf.data(), static_cast<std::streamsize>(n));
      md5.update(buf.data(), n);
      left -= n;
    }
    char tail[32];
    f.read(tail, 32);
    info.md5Ok = std::string(tail, 32) == md5.hexDigest();
  }
  return true;
}

bool readGooLayerParams(const std::string& path, const GooInfo& info, uint32_t layer, double& z, LayerParams& lp,
                        std::string& err) {
  if (layer >= info.layerCount) {
    err = "layer index out of range";
    return false;
  }
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  std::vector<uint8_t> b;
  const GooInfo::Entry& e = info.layerDefs[layer];
  if (!f || e.size < 64 || !readAt(f, e.offset, e.size, b, info.fileSize)) {
    err = "cannot read layer definition";
    return false;
  }
  Cursor c{b};
  c.u16();
  c.f32();
  z = c.f32();
  lp.exposure = c.f32();
  lp.lightOff = c.f32();
  lp.waitAfterCure = c.f32();
  lp.waitAfterLift = c.f32();
  lp.waitBeforeCure = c.f32();
  lp.liftHeight = c.f32();
  lp.liftSpeed = c.f32();
  lp.liftHeight2 = c.f32();
  lp.liftSpeed2 = c.f32();
  lp.retractHeight = c.f32();
  lp.retractSpeed = c.f32();
  lp.retractHeight2 = c.f32();
  lp.retractSpeed2 = c.f32();
  lp.pwm = static_cast<int>(c.u16());
  return true;
}

bool readGooLayerBlocks(const std::string& path, const GooInfo& info, uint32_t layer,
                        std::vector<std::vector<uint8_t>>& blocks, std::string& err) {
  if (layer >= info.layerCount) {
    err = "layer index out of range";
    return false;
  }
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  blocks.clear();
  for (int p = 0; p < info.partitions; ++p) {
    const GooInfo::Entry& e = info.images[static_cast<size_t>(layer) * info.partitions + p];
    std::vector<uint8_t> b;
    if (!readAt(f, e.offset, e.size, b, info.fileSize)) {
      err = "cannot read layer image";
      return false;
    }
    blocks.push_back(std::move(b));
  }
  return true;
}

bool readGooLayer(const std::string& path, const GooInfo& info, uint32_t layer, std::vector<uint8_t>& levels,
                  std::string& err) {
  std::vector<std::vector<uint8_t>> blocks;
  if (!readGooLayerBlocks(path, info, layer, blocks, err)) return false;
  const int P = info.partitions;
  const int pw = info.xres / P;
  levels.assign(static_cast<size_t>(info.xres) * info.yres, 0);
  std::vector<uint8_t> part(static_cast<size_t>(pw) * info.yres);
  for (int p = 0; p < P; ++p) {
    if (!vufDecode(blocks[static_cast<size_t>(p)].data(), blocks[static_cast<size_t>(p)].size(), info.pixelBitWidth,
                   part.data(), part.size(), &err))
      return false;
    for (int y = 0; y < info.yres; ++y)
      std::memcpy(&levels[static_cast<size_t>(y) * info.xres + static_cast<size_t>(p) * pw],
                  &part[static_cast<size_t>(y) * pw], static_cast<size_t>(pw));
  }
  return true;
}

}  // namespace rs
