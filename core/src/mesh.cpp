#include "rs/mesh.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "rs/parallel.h"

namespace rs {

void Box::add(const Vec3& p) {
  mn.x = std::min(mn.x, p.x);
  mn.y = std::min(mn.y, p.y);
  mn.z = std::min(mn.z, p.z);
  mx.x = std::max(mx.x, p.x);
  mx.y = std::max(mx.y, p.y);
  mx.z = std::max(mx.z, p.z);
}

void Box::add(const Box& o) {
  if (!o.valid()) return;
  add(o.mn);
  add(o.mx);
}

Vec3 Mat3::apply(const Vec3& p) const {
  return {m[0] * p.x + m[1] * p.y + m[2] * p.z, m[3] * p.x + m[4] * p.y + m[5] * p.z,
          m[6] * p.x + m[7] * p.y + m[8] * p.z};
}

Mat3 Mat3::operator*(const Mat3& o) const {
  Mat3 r;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      double s = 0;
      for (int k = 0; k < 3; ++k) s += m[i * 3 + k] * o.m[k * 3 + j];
      r.m[i * 3 + j] = s;
    }
  return r;
}

static constexpr double kPi = 3.14159265358979323846;

Mat3 Mat3::rotationX(double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  Mat3 r;
  r.m[4] = c; r.m[5] = -s; r.m[7] = s; r.m[8] = c;
  return r;
}

Mat3 Mat3::rotationY(double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  Mat3 r;
  r.m[0] = c; r.m[2] = s; r.m[6] = -s; r.m[8] = c;
  return r;
}

Mat3 Mat3::rotationZ(double deg) {
  double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
  Mat3 r;
  r.m[0] = c; r.m[1] = -s; r.m[3] = s; r.m[4] = c;
  return r;
}

Mat3 Mat3::rotationXYZ(double rx, double ry, double rz) {
  return rotationZ(rz) * rotationY(ry) * rotationX(rx);
}

double Mat3::determinant() const {
  return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
         m[2] * (m[3] * m[7] - m[4] * m[6]);
}

Vec3 placePoint(const Placement& p, const Vec3& v) {
  return Mat3::rotationXYZ(p.rotationDeg.x, p.rotationDeg.y, p.rotationDeg.z)
             .apply({v.x * p.scale.x, v.y * p.scale.y, v.z * p.scale.z}) +
         p.position;
}

Vec3 unplacePoint(const Placement& p, const Vec3& w) {
  const Mat3 r = Mat3::rotationXYZ(p.rotationDeg.x, p.rotationDeg.y, p.rotationDeg.z);
  const Vec3 d = w - p.position;
  // a rotation turns back by its transpose
  const Vec3 q{r.m[0] * d.x + r.m[3] * d.y + r.m[6] * d.z, r.m[1] * d.x + r.m[4] * d.y + r.m[7] * d.z,
               r.m[2] * d.x + r.m[5] * d.y + r.m[8] * d.z};
  return {q.x / p.scale.x, q.y / p.scale.y, q.z / p.scale.z};
}

namespace {
// Work on all cores in blocks of a fixed size: per-block results combined in block order, so a sum comes out the
// same whatever the number of threads.
constexpr size_t kBlock = size_t{1} << 16;
template <typename R, typename F, typename Join>
R byBlocks(size_t n, R init, F block, Join join) {
  const size_t blocks = (n + kBlock - 1) / kBlock;
  std::vector<R> part(blocks, init);
  parallelFor(blocks, 1, [&](size_t lo, size_t hi) {
    for (size_t b = lo; b < hi; ++b) part[b] = block(b * kBlock, std::min(n, (b + 1) * kBlock));
  });
  R r = init;
  for (const R& p : part) r = join(r, p);
  return r;
}
}  // namespace

Box Mesh::bounds() const {
  return byBlocks(v.size(), Box{}, [&](size_t lo, size_t hi) {
    Box b;
    for (size_t i = lo; i < hi; ++i) b.add(v[i]);
    return b;
  }, [](Box a, const Box& b) { a.add(b); return a; });
}

double Mesh::volume() const {
  const double s = byBlocks(t.size(), 0.0, [&](size_t lo, size_t hi) {
    double s = 0;
    for (size_t i = lo; i < hi; ++i) s += dot(v[t[i].a], cross(v[t[i].b], v[t[i].c]));
    return s;
  }, std::plus<double>());
  return s / 6.0;
}

double Mesh::surfaceArea() const {
  return byBlocks(t.size(), 0.0, [&](size_t lo, size_t hi) {
    double s = 0;
    for (size_t i = lo; i < hi; ++i) s += length(cross(v[t[i].b] - v[t[i].a], v[t[i].c] - v[t[i].a])) * 0.5;
    return s;
  }, std::plus<double>());
}

void Mesh::translate(const Vec3& d) {
  parallelFor(v.size(), kBlock, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) v[i] = v[i] + d;
  });
}

void Mesh::transform(const Mat3& m) {
  parallelFor(v.size(), kBlock, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) v[i] = m.apply(v[i]);
  });
  if (m.determinant() < 0) flipWinding();
}

void Mesh::flipWinding() {
  parallelFor(t.size(), kBlock, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) std::swap(t[i].b, t[i].c);
  });
}

void Mesh::append(const Mesh& o) {
  uint32_t base = static_cast<uint32_t>(v.size());
  v.insert(v.end(), o.v.begin(), o.v.end());
  const size_t t0 = t.size();
  t.resize(t0 + o.t.size());
  parallelFor(o.t.size(), kBlock, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) t[t0 + i] = {o.t[i].a + base, o.t[i].b + base, o.t[i].c + base};
  });
}

Mesh Mesh::placed(const Placement& p) const {
  Mat3 s;
  s.m[0] = p.scale.x; s.m[4] = p.scale.y; s.m[8] = p.scale.z;
  Mat3 m = Mat3::rotationXYZ(p.rotationDeg.x, p.rotationDeg.y, p.rotationDeg.z) * s;
  Mesh r = *this;
  r.transform(m);
  r.translate(p.position);
  return r;
}

namespace {
struct QKey {
  int64_t x, y, z;
  bool operator==(const QKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct QKeyHash {
  size_t operator()(const QKey& k) const {
    uint64_t h = static_cast<uint64_t>(k.x) * 0x9E3779B185EBCA87ull;
    h ^= static_cast<uint64_t>(k.y) * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
    h ^= static_cast<uint64_t>(k.z) * 0x165667B19E3779F9ull + (h << 6) + (h >> 2);
    return static_cast<size_t>(h ^ (h >> 29));  // the high bits reach the low ones the table uses
  }
};
constexpr uint32_t kNoVertex = 0xFFFFFFFFu;
}  // namespace

// Points with the same rounded position become one vertex. On all cores: the points are split into groups by the
// top bits of their hash, and every group is welded alone with its own open-addressing table (linear probing).
// Vertex ids go out in the order the points first come, so the result does not depend on the number of threads.
Mesh Mesh::fromSoup(const std::vector<Vec3>& soup, double weld) {
  Mesh m;
  const size_t nt = soup.size() / 3, n = nt * 3;
  const double inv = weld > 0 ? 1.0 / weld : 0.0;
  auto keyOf = [inv](const Vec3& p) {
    return QKey{static_cast<int64_t>(std::llround(p.x * inv)), static_cast<int64_t>(std::llround(p.y * inv)),
                static_cast<int64_t>(std::llround(p.z * inv))};
  };
  auto sane = [](const Vec3& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::fabs(p.x) < 1e6 && std::fabs(p.y) < 1e6 &&
           std::fabs(p.z) < 1e6;
  };
  const QKeyHash hash;
  std::vector<uint8_t> ok(nt);  // NaN or absurd coordinates of a damaged file: the triangle is left out
  std::vector<uint64_t> h(n);
  parallelFor(nt, 50000, [&](size_t lo, size_t hi) {
    for (size_t t = lo; t < hi; ++t) {
      ok[t] = sane(soup[3 * t]) && sane(soup[3 * t + 1]) && sane(soup[3 * t + 2]);
      if (ok[t])
        for (size_t i = 3 * t; i < 3 * t + 3; ++i) h[i] = hash(keyOf(soup[i]));
    }
  });
  constexpr int kBits = 8;
  constexpr size_t kGroups = size_t{1} << kBits;
  auto group = [&](size_t i) { return static_cast<size_t>(h[i] >> (64 - kBits)); };
  std::vector<uint32_t> start(kGroups + 1, 0);
  for (size_t t = 0; t < nt; ++t)
    if (ok[t])
      for (size_t i = 3 * t; i < 3 * t + 3; ++i) ++start[group(i) + 1];
  for (size_t g = 0; g < kGroups; ++g) start[g + 1] += start[g];
  std::vector<uint32_t> members(start.back()), fill(start.begin(), start.end() - 1);
  for (size_t t = 0; t < nt; ++t)
    if (ok[t])
      for (size_t i = 3 * t; i < 3 * t + 3; ++i) members[fill[group(i)]++] = static_cast<uint32_t>(i);  // rising order
  std::vector<uint32_t> rep(n, kNoVertex);  // the first point at the same place
  parallelFor(kGroups, 1, [&](size_t lo, size_t hi) {
    std::vector<uint32_t> slots;
    for (size_t g = lo; g < hi; ++g) {
      const size_t count = start[g + 1] - start[g];
      size_t cap = 16;
      while (cap < count * 2) cap <<= 1;  // half full at most, even when no two points meet
      const size_t mask = cap - 1;
      slots.assign(cap, kNoVertex);
      for (size_t j = start[g]; j < start[g + 1]; ++j) {
        const uint32_t i = members[j];
        const QKey k = keyOf(soup[i]);
        size_t s = h[i] & mask;
        for (; slots[s] != kNoVertex; s = (s + 1) & mask)
          if (h[slots[s]] == h[i] && keyOf(soup[slots[s]]) == k) break;
        if (slots[s] == kNoVertex) slots[s] = i;
        rep[i] = slots[s];
      }
    }
  });
  std::vector<uint32_t>().swap(members);
  std::vector<uint64_t>().swap(h);
  std::vector<uint32_t> id(n);
  m.v.reserve(n / 5);
  for (size_t i = 0; i < n; ++i)
    if (rep[i] == i) {
      id[i] = static_cast<uint32_t>(m.v.size());
      m.v.push_back(soup[i]);
    }
  m.t.reserve(nt);
  for (size_t t = 0; t < nt; ++t) {
    if (!ok[t]) continue;
    const uint32_t a = id[rep[3 * t]], b = id[rep[3 * t + 1]], c = id[rep[3 * t + 2]];
    if (a == b || b == c || a == c) continue;
    m.t.push_back({a, b, c});
  }
  return m;
}

Mesh Mesh::makeBox(double sx, double sy, double sz) {
  double x = sx / 2, y = sy / 2;
  Mesh m;
  m.v = {{-x, -y, 0}, {x, -y, 0}, {x, y, 0}, {-x, y, 0}, {-x, -y, sz}, {x, -y, sz}, {x, y, sz}, {-x, y, sz}};
  m.t = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
         {1, 2, 6}, {1, 6, 5}, {2, 3, 7}, {2, 7, 6}, {3, 0, 4}, {3, 4, 7}};
  return m;
}

}  // namespace rs
