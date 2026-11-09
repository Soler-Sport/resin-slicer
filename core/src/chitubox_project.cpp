#include "rs/chitubox_project.h"

#include <cmath>
#include <cstring>
#include <fstream>

#include "fs_path.h"

// Layout (little endian), as found in project files saved by CHITUBOX Basic and Pro:
//   0     u32 magic 0xAB231243
//   4     u32 number of models
//   8     u32 offset of the first model record
//   0x1A4 u32 preview width, u32 height, u32 offset, u32 size (a 16-bit RLE picture, not read)
// model record, 680 bytes each, one after the other:
//   0     char[256] model file path, UTF-8, zero padded
//   256   f32 x, y, z of the model on the plate
//   268   u32 offset of its supports, 0xFFFFFFFF when it has none
//   272   u32 offset of its triangles, u32 their size in bytes (36 per triangle: three xyz f32, no normals)
//   280   u32 colour ARGB
// supports: u32 count, u32 offset of the records, ...; record, 72 bytes: u32 magic 0xEA342389, u32 kind,
//   8 f32 (ends and radii), u32 offset of its triangles, u32 their size in bytes, ...
namespace rs {

namespace {

constexpr uint32_t kMagic = 0xAB231243u;
constexpr uint32_t kSupportMagic = 0xEA342389u;
constexpr size_t kRecord = 680;
constexpr size_t kSupportRecord = 72;

struct Reader {
  const std::vector<uint8_t>& d;
  bool fits(uint64_t off, uint64_t n) const { return off <= d.size() && n <= d.size() - off; }
  uint32_t u32(size_t off) const {
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
  }
  float f32(size_t off) const {
    float v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
  }
};

// Triangles at [off, off + size) into `out`; false when they do not fit the file or hold no finite numbers.
bool readSoup(const Reader& r, uint32_t off, uint32_t size, Mesh& out) {
  if (size == 0 || size % 36 != 0 || !r.fits(off, size)) return false;
  std::vector<Vec3> soup;
  soup.reserve(size / 12);
  for (uint64_t p = off; p < uint64_t(off) + size; p += 12) {
    const Vec3 v{r.f32(p), r.f32(p + 4), r.f32(p + 8)};
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || std::fabs(v.x) > 1e5 ||
        std::fabs(v.y) > 1e5 || std::fabs(v.z) > 1e5)
      return false;
    soup.push_back(v);
  }
  out = Mesh::fromSoup(soup);
  return !out.empty();
}

std::string baseName(const char* p, size_t n) {
  std::string s(p, strnlen(p, n));
  const size_t slash = s.find_last_of("/\\");
  if (slash != std::string::npos) s = s.substr(slash + 1);
  const size_t dot = s.find_last_of('.');
  if (dot != std::string::npos && dot > 0) s = s.substr(0, dot);
  return s;
}

}  // namespace

bool parseChituboxProject(const std::vector<uint8_t>& data, std::vector<ChituboxPart>& out, std::string& err) {
  out.clear();
  const Reader r{data};
  if (!r.fits(0, 12) || r.u32(0) != kMagic) {
    err = "not a CHITUBOX project";
    return false;
  }
  const uint32_t count = r.u32(4), first = r.u32(8);
  if (count == 0 || count > 10000 || !r.fits(first, uint64_t(count) * kRecord)) {
    err = "damaged CHITUBOX project: model table out of the file";
    return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const size_t rec = first + size_t(i) * kRecord;
    ChituboxPart part;
    part.name = baseName(reinterpret_cast<const char*>(data.data() + rec), 256);
    if (part.name.empty()) part.name = "model " + std::to_string(i + 1);
    part.position = {r.f32(rec + 256), r.f32(rec + 260), r.f32(rec + 264)};
    if (!std::isfinite(part.position.x) || !std::isfinite(part.position.y) || !std::isfinite(part.position.z)) {
      err = "damaged CHITUBOX project: position of model " + std::to_string(i + 1);
      return false;
    }
    part.color = r.u32(rec + 280);
    if (!readSoup(r, r.u32(rec + 272), r.u32(rec + 276), part.mesh)) {
      err = "damaged CHITUBOX project: triangles of model " + std::to_string(i + 1);
      return false;
    }
    const uint32_t sup = r.u32(rec + 268);
    if (sup != 0xFFFFFFFFu && r.fits(sup, 8)) {
      const uint32_t n = r.u32(sup), table = r.u32(sup + 4);
      if (n > 0 && n < 1000000 && r.fits(table, uint64_t(n) * kSupportRecord)) {
        for (uint32_t k = 0; k < n; ++k) {
          const size_t s = table + size_t(k) * kSupportRecord;
          Mesh piece;
          if (r.u32(s) == kSupportMagic && readSoup(r, r.u32(s + 40), r.u32(s + 44), piece)) part.supports.append(piece);
        }
      }
    }
    out.push_back(std::move(part));
  }
  return true;
}

bool loadChituboxProject(const std::string& path, std::vector<ChituboxPart>& out, std::string& err) {
  std::ifstream f(fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  f.seekg(0, std::ios::end);
  const std::streamoff n = f.tellg();
  f.seekg(0, std::ios::beg);
  if (n < 0) {
    err = "cannot read file: " + path;
    return false;
  }
  std::vector<uint8_t> data(static_cast<size_t>(n));
  if (n > 0 && !f.read(reinterpret_cast<char*>(data.data()), n)) {
    err = "cannot read file: " + path;
    return false;
  }
  return parseChituboxProject(data, out, err);
}

}  // namespace rs
