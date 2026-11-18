#include "rs/goo_writer.h"
#include "fs_path.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>

#include "rs/md5.h"

namespace rs {

namespace {

constexpr size_t kLayerDefSize = 66;
constexpr size_t kResinDefSize = 142;

struct Buf {
  std::vector<uint8_t> b;
  void u8(uint32_t v) { b.push_back(static_cast<uint8_t>(v)); }
  void u16(uint32_t v) { u8(v & 0xFF); u8((v >> 8) & 0xFF); }
  void u32(uint32_t v) { u16(v & 0xFFFF); u16(v >> 16); }
  void f32(double d) {
    float f = static_cast<float>(d);
    uint32_t v;
    std::memcpy(&v, &f, 4);
    u32(v);
  }
  void str(const std::string& s, size_t n) {
    for (size_t i = 0; i < n; ++i) b.push_back(i < s.size() && i + 1 < n ? static_cast<uint8_t>(s[i]) : 0);
  }
  void raw(const uint8_t* p, size_t n) { b.insert(b.end(), p, p + n); }
  void crlf() { u8(0x0D); u8(0x0A); }
};

class HashedFile {
 public:
  bool open(const std::string& path) {
    f_.open(rs::fsPath(path), std::ios::binary | std::ios::trunc);
    return static_cast<bool>(f_);
  }
  void write(const void* p, size_t n) {
    f_.write(static_cast<const char*>(p), static_cast<std::streamsize>(n));
    md5_.update(p, n);
  }
  void write(const std::vector<uint8_t>& v) { write(v.data(), v.size()); }
  std::string finishMd5() { return md5_.hexDigest(); }
  void writeRaw(const std::string& s) { f_.write(s.data(), static_cast<std::streamsize>(s.size())); }
  bool ok() { return static_cast<bool>(f_); }
  void close() { f_.close(); }

 private:
  std::ofstream f_;
  Md5 md5_;
};

std::string nowString() {
  std::time_t t = std::time(nullptr);
  std::tm tmv{};
#ifdef _WIN32
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
  return buf;
}

void previewBlock(Buf& b, const std::vector<uint8_t>& src, int size) {
  const size_t n = static_cast<size_t>(size) * size * 2;
  if (src.size() == n) b.raw(src.data(), n);
  else b.b.insert(b.b.end(), n, 0);
}

Buf buildHeader(const GooWriteInput& in, uint32_t ldt, uint32_t idt, uint32_t rdt, uint32_t layerCount,
                const std::string& created) {
  const PrinterProfile& pr = in.printer;
  const PrintProfile& pp = in.print;
  const LayerParams bottom = layerParams(pp, 0);
  const LayerParams normal = layerParams(pp, pp.bottomLayers + pp.transitionLayers);
  Buf h;
  h.raw(reinterpret_cast<const uint8_t*>("V5.1"), 4);
  const uint8_t magic[8] = {0x07, 0x00, 0x00, 0x00, 0x44, 0x4C, 0x50, 0x00};
  h.raw(magic, 8);
  h.str(in.softwareName, 32);
  h.str(in.softwareVersion, 24);
  h.str(created, 24);
  h.str(pr.name, 32);
  h.str(pr.machineType, 32);
  h.str(pp.name, 32);
  const int aa = pp.antiAlias > 1 ? pp.antiAlias : 0;
  h.u16(aa);
  h.u16(0);
  h.u16(0);
  previewBlock(h, in.smallPreview565, kSmallPreview);
  h.crlf();
  previewBlock(h, in.bigPreview565, kBigPreview);
  h.crlf();
  h.u32(layerCount);
  h.u16(static_cast<uint32_t>(pr.xres));
  h.u16(static_cast<uint32_t>(pr.yres));
  h.u8(pr.mirrorX);
  h.u8(pr.mirrorY);
  h.f32(pr.sizeX);
  h.f32(pr.sizeY);
  h.f32(pr.sizeZ);
  h.f32(pp.layerHeight);
  h.f32(pp.exposure);
  h.u8(pp.delayIsWaitTime ? 1 : 0);
  h.f32(pp.lightOffDelay);
  h.f32(bottom.waitAfterCure);
  h.f32(bottom.waitAfterLift);
  h.f32(bottom.waitBeforeCure);
  h.f32(normal.waitAfterCure);
  h.f32(normal.waitAfterLift);
  h.f32(normal.waitBeforeCure);
  h.f32(pp.bottomExposure);
  h.u32(static_cast<uint32_t>(pp.bottomLayers));
  auto pair = [&](double a, double b) { h.f32(a); h.f32(b); };
  pair(bottom.liftHeight, bottom.liftSpeed);
  pair(normal.liftHeight, normal.liftSpeed);
  pair(bottom.retractHeight, bottom.retractSpeed);
  pair(normal.retractHeight, normal.retractSpeed);
  pair(bottom.liftHeight2, bottom.liftSpeed2);
  pair(normal.liftHeight2, normal.liftSpeed2);
  pair(bottom.retractHeight2, bottom.retractSpeed2);
  pair(normal.retractHeight2, normal.retractSpeed2);
  h.u16(static_cast<uint32_t>(bottom.pwm));
  h.u16(static_cast<uint32_t>(normal.pwm));
  h.u8(0);  // per-layer settings flag
  h.u32(in.stats.printSeconds);
  h.f32(in.stats.volumeMm3);
  h.f32(in.stats.grams);
  h.f32(in.stats.cost);
  h.str(in.resin.currency, 8);
  const uint32_t offsetPlaceholder = static_cast<uint32_t>(h.b.size() + 4 + 1 + 2 + 1 + 4 * 3 + 1 + 1);
  h.u32(offsetPlaceholder - 15);  // legacy "content offset" field: end of the v3-compatible prefix
  h.u8(1);                        // 256 gray levels
  h.u16(static_cast<uint32_t>(pp.transitionLayers));
  h.u8(static_cast<uint32_t>(pr.partitions));
  h.u32(ldt);
  h.u32(idt);
  h.u32(rdt);
  h.u8(0);  // support anti-aliasing
  h.u8(static_cast<uint32_t>(pr.pixelBitWidth));
  return h;
}

}  // namespace

bool writeGooV51(const std::string& path, const GooWriteInput& in, std::string& err) {
  const uint32_t LC = static_cast<uint32_t>(in.layers.size());
  const uint32_t P = static_cast<uint32_t>(in.printer.partitions);
  if (LC == 0) {
    err = "no layers to write";
    return false;
  }
  for (const GooLayer& l : in.layers)
    if (l.parts.size() != P) {
      err = "layer does not have the expected number of image sections";
      return false;
    }
  const std::string created = in.createdTime.empty() ? nowString() : in.createdTime;

  const uint32_t hdrSize = static_cast<uint32_t>(buildHeader(in, 0, 0, 0, LC, created).b.size());
  const uint32_t ldt = hdrSize;
  const uint32_t idt = ldt + 1 + 8 * LC;
  const uint32_t rdt = idt + 1 + 8 * LC * P;
  const uint32_t defsStart = rdt + 1 + 4 + 8;
  const uint32_t imagesStart = defsStart + static_cast<uint32_t>(kLayerDefSize) * LC;
  // every place in the file is a 32-bit number: a larger file would point the printer at the wrong bytes
  uint64_t imagesEnd = imagesStart;
  for (const GooLayer& l : in.layers)
    for (const auto& part : l.parts) imagesEnd += part.size();
  if (imagesEnd + kResinDefSize > UINT32_MAX) {
    err = "the slice file would be larger than 4 GB, more than the GOO format can address";
    return false;
  }

  HashedFile out;
  if (!out.open(path)) {
    err = "cannot create file: " + path;
    return false;
  }
  out.write(buildHeader(in, ldt, idt, rdt, LC, created).b);

  Buf t;
  t.u8(0xA1);
  for (uint32_t i = 0; i < LC; ++i) {
    t.u32(defsStart + static_cast<uint32_t>(kLayerDefSize) * i);
    t.u32(static_cast<uint32_t>(kLayerDefSize));
  }
  out.write(t.b);

  Buf ie;
  ie.u8(0xA2);
  uint64_t off = imagesStart;
  for (uint32_t i = 0; i < LC; ++i)
    for (uint32_t p = 0; p < P; ++p) {
      const uint32_t sz = static_cast<uint32_t>(in.layers[i].parts[p].size());
      ie.u32(static_cast<uint32_t>(off));
      ie.u32(sz);
      off += sz;
    }
  out.write(ie.b);
  const uint32_t resinOffset = static_cast<uint32_t>(off);

  Buf rt;
  rt.u8(0xA3);
  rt.u32(1);
  rt.u32(resinOffset);
  rt.u32(static_cast<uint32_t>(kResinDefSize));
  out.write(rt.b);

  for (uint32_t i = 0; i < LC; ++i) {
    const GooLayer& l = in.layers[i];
    const LayerParams& lp = l.params;
    Buf d;
    d.u16(0);       // pause
    d.f32(200.0);   // pause position
    d.f32(l.z);
    d.f32(lp.exposure);
    d.f32(lp.lightOff);
    d.f32(lp.waitAfterCure);
    d.f32(lp.waitAfterLift);
    d.f32(lp.waitBeforeCure);
    d.f32(lp.liftHeight);
    d.f32(lp.liftSpeed);
    d.f32(lp.liftHeight2);
    d.f32(lp.liftSpeed2);
    d.f32(lp.retractHeight);
    d.f32(lp.retractSpeed);
    d.f32(lp.retractHeight2);
    d.f32(lp.retractSpeed2);
    d.u16(static_cast<uint32_t>(lp.pwm));
    d.crlf();
    out.write(d.b);
  }
  for (uint32_t i = 0; i < LC; ++i)
    for (uint32_t p = 0; p < P; ++p) out.write(in.layers[i].parts[p]);

  Buf r;
  r.u8(0x66);
  r.str(in.resin.name, 64);
  r.str(in.resin.type, 64);
  r.raw(in.resin.color, 3);
  r.f32(in.resin.density);
  r.f32(in.resin.tackiness);
  r.crlf();
  out.write(r.b);

  out.writeRaw(out.finishMd5());
  if (!out.ok()) {
    err = "write failed: " + path;
    return false;
  }
  out.close();
  return true;
}

}  // namespace rs
