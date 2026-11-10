#include "rs/lychee_project.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "fs_path.h"
#include "json.h"

// Layout (little endian), as found in projects saved by Lychee Slicer 3.1 (an Electron "asar" archive):
//   u32 4, u32 header size H, u32 H - 4, u32 length L of the table, then L bytes of JSON:
//     {"version": "3.1.0", "mangoFiles": {"<name>": {"size": n, "offset": "<decimal>", ...}, ...}}
//   the files follow at 8 + H, each at its offset
// files: preview.png, scene.bin (encrypted: placement, supports, settings), and one "<hash>.bin" per mesh:
//   u32 2, u32 12, u32 number of indices I, u32 number of coordinates C, u32 0,
//   I u32 vertex indices (three per triangle), C f32 coordinates (x, y, z per vertex)
namespace rs {

namespace {

uint32_t u32(const std::vector<uint8_t>& d, size_t at) {
  uint32_t v;
  std::memcpy(&v, d.data() + at, 4);
  return v;
}

bool fits(const std::vector<uint8_t>& d, uint64_t off, uint64_t n) { return off <= d.size() && n <= d.size() - off; }

// One mesh file at [off, off + size).
bool readMesh(const std::vector<uint8_t>& d, uint64_t off, uint64_t size, Mesh& out, std::string& err) {
  if (size < 20 || !fits(d, off, size)) {
    err = "mesh outside the file";
    return false;
  }
  const size_t at = static_cast<size_t>(off);
  const uint32_t version = u32(d, at), stride = u32(d, at + 4), ni = u32(d, at + 8), nf = u32(d, at + 12);
  if (version != 2 || stride != 12) {
    err = "unknown Lychee mesh version " + std::to_string(version) + "/" + std::to_string(stride);
    return false;
  }
  if (ni == 0 || ni % 3 != 0 || nf == 0 || nf % 3 != 0 || 20 + (uint64_t(ni) + nf) * 4 != size) {
    err = "damaged Lychee mesh";
    return false;
  }
  const size_t nv = nf / 3;
  const uint8_t* idx = d.data() + at + 20;
  const uint8_t* pos = idx + size_t(ni) * 4;
  std::vector<Vec3> verts(nv);
  for (size_t k = 0; k < nv; ++k) {
    float c[3];
    std::memcpy(c, pos + k * 12, 12);
    for (float x : c)
      if (!std::isfinite(x) || std::fabs(x) > 1e5f) {
        err = "damaged Lychee mesh: coordinates";
        return false;
      }
    verts[k] = {c[0], c[1], c[2]};
  }
  std::vector<Vec3> soup;
  soup.reserve(ni);
  for (size_t k = 0; k < ni; ++k) {
    uint32_t i;
    std::memcpy(&i, idx + k * 4, 4);
    if (i >= nv) {
      err = "damaged Lychee mesh: vertex index";
      return false;
    }
    soup.push_back(verts[i]);
  }
  out = Mesh::fromSoup(soup);
  if (out.empty()) {
    err = "Lychee mesh without triangles";
    return false;
  }
  return true;
}

}  // namespace

bool parseLycheeProject(const std::vector<uint8_t>& d, std::vector<LycheePart>& out, std::string& err) {
  out.clear();
  if (!fits(d, 0, 16) || u32(d, 0) != 4) {
    err = "not a Lychee project";
    return false;
  }
  const uint32_t header = u32(d, 4), length = u32(d, 12);
  if (header < 8 || !fits(d, 8, header) || length > header - 8) {
    err = "damaged Lychee project: table";
    return false;
  }
  Json table;
  if (!parseJson(std::string(reinterpret_cast<const char*>(d.data() + 16), length), table, err)) {
    err = "damaged Lychee project: " + err;
    return false;
  }
  const Json* files = table.find("mangoFiles");
  if (!files) files = table.find("files");
  if (!files || files->type != Json::Obj) {
    err = "not a Lychee project";
    return false;
  }
  const uint64_t base = 8 + uint64_t(header);
  for (const auto& [name, entry] : files->o) {
    if (name == "scene.bin" || name.size() < 4 || name.compare(name.size() - 4, 4, ".bin") != 0) continue;
    const Json* size = entry.find("size");
    const Json* offset = entry.find("offset");
    if (!size || size->type != Json::Num || !offset || (offset->type != Json::Str && offset->type != Json::Num)) {
      err = "damaged Lychee project: entry " + name;
      return false;
    }
    const double o = offset->type == Json::Num ? offset->n : std::strtod(offset->s.c_str(), nullptr);
    if (!(o >= 0) || !(size->n >= 0) || o > 1e15 || size->n > 1e15) {
      err = "damaged Lychee project: entry " + name;
      return false;
    }
    LycheePart part;
    part.file = name;
    if (!readMesh(d, base + static_cast<uint64_t>(o), static_cast<uint64_t>(size->n), part.mesh, err)) {
      err = name + ": " + err;
      return false;
    }
    out.push_back(std::move(part));
  }
  if (out.empty()) {
    err = "Lychee project without models";
    return false;
  }
  return true;
}

bool loadLycheeProject(const std::string& path, std::vector<LycheePart>& out, std::string& err) {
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
  return parseLycheeProject(data, out, err);
}

}  // namespace rs
