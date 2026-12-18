#include "rs/mesh_io.h"
#include "fs_path.h"
#include "read_number.h"
#include "rs/parallel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace rs {

namespace {

bool readFile(const std::string& path, std::vector<uint8_t>& data, std::string& err) {
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  f.seekg(0, std::ios::end);
  std::streamoff n = f.tellg();
  if (n < 0) {
    err = "cannot read file: " + path;
    return false;
  }
  f.seekg(0, std::ios::beg);
  data.resize(static_cast<size_t>(n));
  if (n > 0 && (!f.read(reinterpret_cast<char*>(data.data()), n) || f.gcount() != n)) {
    err = "cannot read file: " + path;
    return false;
  }
  return true;
}

std::string lowerExt(const std::string& path) {
  size_t dot = path.find_last_of('.');
  if (dot == std::string::npos) return {};
  std::string e = path.substr(dot + 1);
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return std::tolower(c); });
  return e;
}

float rdF32(const uint8_t* p) {
  float f;
  std::memcpy(&f, p, 4);
  return f;
}

uint32_t rdU32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

bool finish(std::vector<Vec3>& soup, Mesh& out, std::string& err) {
  out = Mesh::fromSoup(soup);
  if (out.empty()) {
    err = "model contains no triangles";
    return false;
  }
  return true;
}

}  // namespace

bool loadSTL(const std::string& path, Mesh& out, std::string& err) {
  std::vector<uint8_t> d;
  if (!readFile(path, d, err)) return false;
  std::vector<Vec3> soup;

  bool binary = false;
  if (d.size() >= 84) {
    uint64_t n = rdU32(d.data() + 80);
    binary = n > 0 && 84 + n * 50 <= d.size() && d.size() - (84 + n * 50) <= 1024;  // some exporters pad the end
    // fewer triangles than the header says, cut at a whole triangle, and no "solid" start: a binary file that was cut
    if (!binary && n > 0 && d.size() > 84 && (d.size() - 84) % 50 == 0 && std::memcmp(d.data(), "solid", 5) != 0) {
      err = "STL file is truncated: the header announces " + std::to_string(n) + " triangles, the file holds " +
            std::to_string((d.size() - 84) / 50);
      return false;
    }
  }
  if (binary) {
    uint32_t n = rdU32(d.data() + 80);
    soup.resize(static_cast<size_t>(n) * 3);
    parallelFor(n, 50000, [&](size_t lo, size_t hi) {
      for (size_t i = lo; i < hi; ++i)
        for (size_t k = 0; k < 3; ++k) {
          const uint8_t* q = d.data() + 84 + i * 50 + 12 + k * 12;
          soup[i * 3 + k] = {rdF32(q), rdF32(q + 4), rdF32(q + 8)};
        }
    });
    return finish(soup, out, err);
  }

  // ASCII: scan for "vertex x y z" records.
  std::string text(d.begin(), d.end());
  const char* s = text.c_str();
  const char* end = s + text.size();
  while (s < end) {
    const char* hit = static_cast<const char*>(std::memchr(s, 'v', static_cast<size_t>(end - s)));  // strstr is slower
    if (!hit) break;
    if (std::strncmp(hit, "vertex", 6) != 0) {
      s = hit + 1;
      continue;
    }
    Vec3 p;
    s = readNumber(readNumber(readNumber(hit + 6, end, p.x), end, p.y), end, p.z);
    soup.push_back(p);
  }
  if (soup.size() % 3 != 0) soup.resize(soup.size() - soup.size() % 3);
  return finish(soup, out, err);
}

bool loadOBJ(const std::string& path, Mesh& out, std::string& err) {
  std::vector<uint8_t> d;
  if (!readFile(path, d, err)) return false;
  std::vector<Vec3> verts;
  std::vector<Vec3> soup;
  std::vector<long> idx;
  const char* p = reinterpret_cast<const char*>(d.data());
  const char* const end = p + d.size();
  while (p < end) {
    const char* line = p;
    const char* eol = std::find(p, end, '\n');
    p = eol < end ? eol + 1 : end;
    if (eol - line < 2 || line[1] != ' ') continue;
    if (line[0] == 'v') {
      Vec3 v;
      readNumber(readNumber(readNumber(line + 2, eol, v.x), eol, v.y), eol, v.z);
      verts.push_back(v);
    } else if (line[0] == 'f') {
      idx.clear();
      auto space = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; };
      for (const char* q = std::find_if_not(line + 2, eol, space); q < eol; q = std::find_if_not(q, eol, space)) {
        long i = 0;
        readNumber(q, eol, i);  // the part before '/'
        if (i < 0) i = static_cast<long>(verts.size()) + i + 1;
        idx.push_back(i - 1);
        q = std::find_if(q, eol, space);
      }
      for (size_t k = 1; k + 1 < idx.size(); ++k) {
        long a = idx[0], b = idx[k], c = idx[k + 1];
        long n = static_cast<long>(verts.size());
        if (a < 0 || b < 0 || c < 0 || a >= n || b >= n || c >= n) continue;
        soup.push_back(verts[a]);
        soup.push_back(verts[b]);
        soup.push_back(verts[c]);
      }
    }
  }
  return finish(soup, out, err);
}

bool loadPLY(const std::string& path, Mesh& out, std::string& err) {
  std::vector<uint8_t> d;
  if (!readFile(path, d, err)) return false;
  auto lineAt = [&](size_t& pos, std::string& line) {
    if (pos >= d.size()) return false;
    size_t e = pos;
    while (e < d.size() && d[e] != '\n') ++e;
    line.assign(reinterpret_cast<const char*>(&d[pos]), e - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    pos = e + 1;
    return true;
  };
  size_t pos = 0;
  std::string line;
  if (!lineAt(pos, line) || line != "ply") {
    err = "not a PLY file";
    return false;
  }
  enum Fmt { Ascii, BinLE, BinBE } fmt = Ascii;
  struct Prop {
    std::string name, type, countType;
    bool list = false;
  };
  struct Elem {
    std::string name;
    size_t count = 0;
    std::vector<Prop> props;
  };
  std::vector<Elem> elems;
  while (lineAt(pos, line)) {
    std::istringstream ss(line);
    std::string kw;
    ss >> kw;
    if (kw == "format") {
      std::string f;
      ss >> f;
      fmt = f == "ascii" ? Ascii : (f == "binary_little_endian" ? BinLE : BinBE);
    } else if (kw == "element") {
      Elem e;
      ss >> e.name >> e.count;
      elems.push_back(e);
    } else if (kw == "property" && !elems.empty()) {
      Prop p;
      std::string t;
      ss >> t;
      if (t == "list") {
        p.list = true;
        ss >> p.countType >> p.type >> p.name;
      } else {
        p.type = t;
        ss >> p.name;
      }
      elems.back().props.push_back(p);
    } else if (kw == "end_header") {
      break;
    }
  }
  if (fmt == BinBE) {
    err = "big-endian PLY is not supported";
    return false;
  }
  auto typeSize = [](const std::string& t) -> size_t {
    if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
    if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
    if (t == "int" || t == "uint" || t == "float" || t == "int32" || t == "uint32" || t == "float32") return 4;
    if (t == "double" || t == "float64") return 8;
    return 0;
  };
  auto readNum = [&](const std::string& t, size_t& p) -> double {
    double v = 0;
    size_t n = typeSize(t);
    if (p + n > d.size()) {
      p = d.size() + 1;
      return 0;
    }
    const uint8_t* q = &d[p];
    if (t == "char" || t == "int8") v = static_cast<int8_t>(q[0]);
    else if (t == "uchar" || t == "uint8") v = q[0];
    else if (t == "short" || t == "int16") { int16_t x; std::memcpy(&x, q, 2); v = x; }
    else if (t == "ushort" || t == "uint16") { uint16_t x; std::memcpy(&x, q, 2); v = x; }
    else if (t == "int" || t == "int32") { int32_t x; std::memcpy(&x, q, 4); v = x; }
    else if (t == "uint" || t == "uint32") { uint32_t x; std::memcpy(&x, q, 4); v = x; }
    else if (t == "float" || t == "float32") { float x; std::memcpy(&x, q, 4); v = x; }
    else if (t == "double" || t == "float64") { double x; std::memcpy(&x, q, 8); v = x; }
    p += n;
    return v;
  };

  for (const Elem& e : elems)
    for (const Prop& p : e.props)
      if (typeSize(p.type) == 0 || (p.list && typeSize(p.countType) == 0)) {
        err = "unsupported PLY property type";
        return false;
      }
  for (const Elem& e : elems)
    if (e.count > d.size()) {  // more elements than the file has bytes: a broken header, and an endless loop if believed
      err = "broken PLY header";
      return false;
    }
  std::vector<Vec3> verts;
  std::vector<Vec3> soup;
  std::istringstream asc;
  if (fmt == Ascii) asc.str(std::string(reinterpret_cast<const char*>(d.data()) + pos, d.size() - pos));
  size_t bp = pos;
  for (const Elem& e : elems) {
    for (size_t i = 0; i < e.count; ++i) {
      Vec3 v;
      std::vector<long> face;
      for (const Prop& p : e.props) {
        if (p.list) {
          size_t n = 0;
          if (fmt == Ascii) {
            double c = 0;
            asc >> c;
            if (!asc || !(c >= 0) || c > 1e6) {
              err = "broken PLY list";
              return false;
            }
            n = static_cast<size_t>(c);
            for (size_t k = 0; k < n && asc; ++k) {
              double x = 0;
              asc >> x;
              if (e.name == "face" && (p.name == "vertex_indices" || p.name == "vertex_index"))
                face.push_back(static_cast<long>(x));
            }
          } else {
            const double c = readNum(p.countType, bp);
            if (!(c >= 0) || bp > d.size() || c > static_cast<double>(d.size() - bp)) {
              err = "broken PLY list";
              return false;
            }
            n = static_cast<size_t>(c);
            for (size_t k = 0; k < n; ++k) {
              double x = readNum(p.type, bp);
              if (e.name == "face" && (p.name == "vertex_indices" || p.name == "vertex_index"))
                face.push_back(static_cast<long>(x));
            }
          }
        } else {
          double x = 0;
          if (fmt == Ascii) asc >> x;
          else x = readNum(p.type, bp);
          if (e.name == "vertex") {
            if (p.name == "x") v.x = x;
            else if (p.name == "y") v.y = x;
            else if (p.name == "z") v.z = x;
          }
        }
      }
      if (bp > d.size() || (fmt == Ascii && !asc)) {
        err = "truncated PLY file";
        return false;
      }
      if (e.name == "vertex") verts.push_back(v);
      else if (e.name == "face") {
        for (size_t k = 1; k + 1 < face.size(); ++k) {
          long a = face[0], b = face[k], c = face[k + 1];
          long n = static_cast<long>(verts.size());
          if (a < 0 || b < 0 || c < 0 || a >= n || b >= n || c >= n) continue;
          soup.push_back(verts[a]);
          soup.push_back(verts[b]);
          soup.push_back(verts[c]);
        }
      }
    }
  }
  return finish(soup, out, err);
}

bool saveSTL(const std::string& path, const Mesh& mesh, std::string& err) {
  std::ofstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot create file: " + path;
    return false;
  }
  char header[80] = {};
  std::strncpy(header, "resin_slicer binary STL", sizeof(header) - 1);
  f.write(header, 80);
  uint32_t n = static_cast<uint32_t>(mesh.t.size());
  f.write(reinterpret_cast<const char*>(&n), 4);
  for (const Tri& tr : mesh.t) {
    const Vec3& a = mesh.v[tr.a];
    const Vec3& b = mesh.v[tr.b];
    const Vec3& c = mesh.v[tr.c];
    Vec3 nn = cross(b - a, c - a);
    double l = length(nn);
    if (l > 0) nn = nn * (1.0 / l);
    float rec[12] = {float(nn.x), float(nn.y), float(nn.z), float(a.x), float(a.y), float(a.z),
                     float(b.x),  float(b.y),  float(b.z),  float(c.x), float(c.y), float(c.z)};
    f.write(reinterpret_cast<const char*>(rec), 48);
    uint16_t attr = 0;
    f.write(reinterpret_cast<const char*>(&attr), 2);
  }
  if (!f) {
    err = "write failed: " + path;
    return false;
  }
  return true;
}

bool loadMesh(const std::string& path, Mesh& out, std::string& err) {
  std::string e = lowerExt(path);
  if (e == "stl") return loadSTL(path, out, err);
  if (e == "obj") return loadOBJ(path, out, err);
  if (e == "ply") return loadPLY(path, out, err);
  if (e == "3mf") return load3MF(path, out, err);
#ifdef RS_WITH_OCCT
  if (e == "step" || e == "stp") return loadSTEP(path, out, err);
#endif
  err = "unsupported model format: ." + e;
  return false;
}

}  // namespace rs
