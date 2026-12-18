#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

#include "inflate.h"
#include "fs_path.h"
#include "read_number.h"
#include "rs/mesh_io.h"

namespace rs {

namespace {

uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }

struct ZipEntry {
  std::string name;
  uint16_t method;
  uint32_t csize, usize, localOffset;
};

bool listZip(const std::vector<uint8_t>& d, std::vector<ZipEntry>& out) {
  if (d.size() < 22) return false;
  size_t eocd = std::string::npos;
  for (size_t i = d.size() - 22 + 1; i-- > 0;) {
    if (u32(&d[i]) == 0x06054b50) {
      eocd = i;
      break;
    }
    if (d.size() - i > 22 + 65535) break;
  }
  if (eocd == std::string::npos) return false;
  uint16_t count = u16(&d[eocd + 10]);
  size_t pos = u32(&d[eocd + 16]);
  for (uint16_t i = 0; i < count; ++i) {
    if (pos + 46 > d.size() || u32(&d[pos]) != 0x02014b50) return false;
    ZipEntry e;
    e.method = u16(&d[pos + 10]);
    e.csize = u32(&d[pos + 20]);
    e.usize = u32(&d[pos + 24]);
    uint16_t nl = u16(&d[pos + 28]), xl = u16(&d[pos + 30]), cl = u16(&d[pos + 32]);
    e.localOffset = u32(&d[pos + 42]);
    if (pos + 46 + nl > d.size()) return false;
    e.name.assign(reinterpret_cast<const char*>(&d[pos + 46]), nl);
    out.push_back(e);
    pos += 46 + nl + xl + cl;
  }
  return true;
}

bool extract(const std::vector<uint8_t>& d, const ZipEntry& e, std::string& out) {
  size_t lo = e.localOffset;
  if (lo + 30 > d.size() || u32(&d[lo]) != 0x04034b50) return false;
  size_t start = lo + 30 + u16(&d[lo + 26]) + u16(&d[lo + 28]);
  if (start + e.csize > d.size()) return false;
  if (e.method == 0) {
    out.assign(reinterpret_cast<const char*>(&d[start]), e.csize);
    return true;
  }
  if (e.method != 8 || e.usize == 0 || e.usize > (1u << 30)) return false;  // a model part of over 1 GB is not a model
  std::vector<uint8_t> buf;
  if (!inflateRaw(&d[start], e.csize, buf, e.usize) || buf.size() != e.usize) return false;
  out.assign(reinterpret_cast<const char*>(buf.data()), buf.size());
  return true;
}

// --- tiny XML tag scanner: enough for the 3MF core model part ---
struct Tag {
  std::string name;
  bool closing = false;
  std::vector<std::pair<std::string, std::string>> attr;  // a few: looked through faster than a map is built

  const std::string* find(const char* key) const {
    for (const auto& a : attr)
      if (a.first == key) return &a.second;
    return nullptr;
  }
  template <typename T>
  T number(const char* key) const {
    T v = 0;
    if (const std::string* s = find(key)) readNumber(s->data(), s->data() + s->size(), v);
    return v;
  }
};

bool nextTag(const std::string& x, size_t& pos, Tag& t) {
  for (;;) {
    size_t lt = x.find('<', pos);
    if (lt == std::string::npos || lt + 1 >= x.size()) return false;
    size_t gt = x.find('>', lt);
    if (gt == std::string::npos) return false;
    pos = gt + 1;
    if (x[lt + 1] == '?' || x[lt + 1] == '!') continue;  // declaration / comment
    t.closing = false;
    t.attr.clear();
    size_t i = lt + 1;
    if (x[i] == '/') {
      t.closing = true;
      ++i;
    }
    size_t ns = i;
    while (i < gt && !std::isspace(static_cast<unsigned char>(x[i])) && x[i] != '/' && x[i] != '>') ++i;
    t.name.assign(x, ns, i - ns);
    size_t colon = t.name.find(':');
    if (colon != std::string::npos) t.name = t.name.substr(colon + 1);
    while (i < gt) {
      while (i < gt && (std::isspace(static_cast<unsigned char>(x[i])) || x[i] == '/')) ++i;
      size_t ks = i;
      while (i < gt && x[i] != '=' && !std::isspace(static_cast<unsigned char>(x[i]))) ++i;
      std::string key = x.substr(ks, i - ks);
      while (i < gt && (x[i] == '=' || std::isspace(static_cast<unsigned char>(x[i])))) ++i;
      if (i >= gt || (x[i] != '"' && x[i] != '\'')) break;
      char q = x[i++];
      size_t vs = i;
      while (i < gt && x[i] != q) ++i;
      t.attr.emplace_back(std::move(key), x.substr(vs, i - vs));
      ++i;
    }
    return true;
  }
}

struct Xf {
  double m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};  // row-vector convention, last row = translation
  Vec3 apply(const Vec3& p) const {
    return {p.x * m[0] + p.y * m[3] + p.z * m[6] + m[9], p.x * m[1] + p.y * m[4] + p.z * m[7] + m[10],
            p.x * m[2] + p.y * m[5] + p.z * m[8] + m[11]};
  }
  static Xf parse(const std::string& s) {
    Xf x;
    std::istringstream ss(s);
    for (int i = 0; i < 12 && (ss >> x.m[i]); ++i) {
    }
    return x;
  }
  Xf then(const Xf& o) const {  // apply *this first, then o
    Xf r;
    for (int i = 0; i < 12; ++i) r.m[i] = 0;
    for (int row = 0; row < 3; ++row)
      for (int col = 0; col < 3; ++col)
        for (int k = 0; k < 3; ++k) r.m[row * 3 + col] += m[row * 3 + k] * o.m[k * 3 + col];
    Vec3 t = o.apply({m[9], m[10], m[11]});
    r.m[9] = t.x; r.m[10] = t.y; r.m[11] = t.z;
    return r;
  }
};

// An object is named by its model part and its id: in a 3MF of the production extension (Bambu Studio, Orca) the
// meshes sit in parts of their own (3D/Objects/*.model) and the main part points at them with p:path.
using ObjKey = std::pair<std::string, int>;

struct Obj {
  std::vector<Vec3> verts;
  std::vector<std::array<uint32_t, 3>> tris;
  struct Comp {
    ObjKey key;
    Xf xf;
  };
  std::vector<Comp> comps;
};

// Triangles an object brings with its components (as far as `emit` goes), counted without building them: objects
// that use each other many times over could otherwise ask for billions of triangles from a few kilobytes.
double triangleCount(const std::map<ObjKey, Obj>& objs, const ObjKey& key, int depth, std::map<std::pair<ObjKey, int>, double>& memo) {
  auto it = objs.find(key);
  if (it == objs.end() || depth > 8) return 0;
  const auto mk = std::make_pair(key, depth);
  if (const auto m = memo.find(mk); m != memo.end()) return m->second;
  double n = static_cast<double>(it->second.tris.size());
  for (const auto& c : it->second.comps) n += triangleCount(objs, c.key, depth + 1, memo);
  memo[mk] = n;
  return n;
}
constexpr double kMaxTriangles = 50e6;

void emit(const std::map<ObjKey, Obj>& objs, const ObjKey& key, const Xf& xf, std::vector<Vec3>& soup, int depth) {
  auto it = objs.find(key);
  if (it == objs.end() || depth > 8) return;
  const Obj& o = it->second;
  for (const auto& t : o.tris) {
    if (t[0] >= o.verts.size() || t[1] >= o.verts.size() || t[2] >= o.verts.size()) continue;
    for (int k = 0; k < 3; ++k) soup.push_back(xf.apply(o.verts[t[k]]));
  }
  for (const auto& c : o.comps) emit(objs, c.key, c.xf.then(xf), soup, depth + 1);
}

// The objects of one model part (named "/<entry>"), and its build items.
void parseModel(const std::string& xml, const std::string& part, std::map<ObjKey, Obj>& objs,
                std::vector<std::pair<ObjKey, Xf>>& items) {
  double unit = 1.0;
  Obj* cur = nullptr;
  bool inBuild = false;
  Tag t;
  size_t pos = 0;
  // a reference to an object: in this part, or in the one its path names
  auto ref = [&](Tag& tag) {
    std::string path = part;
    for (const auto& [k, v] : tag.attr)
      if (k == "path" || (k.size() > 5 && k.compare(k.size() - 5, 5, ":path") == 0)) path = v.empty() || v[0] == '/' ? v : "/" + v;
    return ObjKey{path, tag.number<int>("objectid")};
  };
  auto transform = [&](Tag& tag) {
    Xf x;
    if (const std::string* s = tag.find("transform")) x = Xf::parse(*s);
    x.m[9] *= unit; x.m[10] *= unit; x.m[11] *= unit;
    return x;
  };
  while (nextTag(xml, pos, t)) {
    if (t.closing) {
      if (t.name == "object") cur = nullptr;
      if (t.name == "build") inBuild = false;
      continue;
    }
    if (t.name == "model") {
      const std::string* given = t.find("unit");
      const std::string u = given ? *given : "millimeter";
      if (u == "micron") unit = 0.001;
      else if (u == "centimeter") unit = 10;
      else if (u == "meter") unit = 1000;
      else if (u == "inch") unit = 25.4;
      else if (u == "foot") unit = 304.8;
    } else if (t.name == "object") {
      const int id = t.number<int>("id");
      cur = id >= 0 ? &objs[{part, id}] : nullptr;
    } else if (t.name == "vertex" && cur) {
      cur->verts.push_back({t.number<double>("x") * unit, t.number<double>("y") * unit, t.number<double>("z") * unit});
    } else if (t.name == "triangle" && cur) {
      cur->tris.push_back({t.number<uint32_t>("v1"), t.number<uint32_t>("v2"), t.number<uint32_t>("v3")});
    } else if (t.name == "component" && cur) {
      cur->comps.push_back({ref(t), transform(t)});
    } else if (t.name == "build") {
      inBuild = true;
    } else if (t.name == "item" && inBuild) {
      items.push_back({ref(t), transform(t)});
    }
  }
}

}  // namespace

bool load3MF(const std::string& path, Mesh& out, std::string& err) {
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  std::vector<ZipEntry> entries;
  if (!listZip(d, entries)) {
    err = "not a valid 3MF (zip) archive";
    return false;
  }
  std::map<ObjKey, Obj> objs;
  std::vector<std::pair<ObjKey, Xf>> items;  // the build: of the main part, the one that has one
  bool any = false;
  for (const ZipEntry& e : entries) {
    if (e.name.size() <= 6 || e.name.compare(e.name.size() - 6, 6, ".model") != 0) continue;
    std::string xml;
    if (!extract(d, e, xml)) {
      err = "cannot decompress " + e.name;
      return false;
    }
    any = true;
    parseModel(xml, "/" + e.name, objs, items);
  }
  if (!any) {
    err = "3MF contains no model part";
    return false;
  }

  double total = 0;
  std::map<std::pair<ObjKey, int>, double> memo;
  if (items.empty()) {
    for (const auto& kv : objs) total += triangleCount(objs, kv.first, 0, memo);
  } else {
    for (const auto& it : items) total += triangleCount(objs, it.first, 0, memo);
  }
  if (total > kMaxTriangles) {
    err = "3MF asks for too many triangles";
    return false;
  }
  std::vector<Vec3> soup;
  if (items.empty()) {
    for (const auto& kv : objs) emit(objs, kv.first, Xf{}, soup, 0);
  } else {
    for (const auto& it : items) emit(objs, it.first, it.second, soup, 0);
  }
  out = Mesh::fromSoup(soup);
  if (out.empty()) {
    err = "3MF contains no triangles";
    return false;
  }
  return true;
}

}  // namespace rs
