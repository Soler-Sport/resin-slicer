#include "rs/mesh.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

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

Box Mesh::bounds() const {
  Box b;
  for (const Vec3& p : v) b.add(p);
  return b;
}

double Mesh::volume() const {
  double s = 0;
  for (const Tri& tr : t) s += dot(v[tr.a], cross(v[tr.b], v[tr.c]));
  return s / 6.0;
}

double Mesh::surfaceArea() const {
  double s = 0;
  for (const Tri& tr : t) s += length(cross(v[tr.b] - v[tr.a], v[tr.c] - v[tr.a])) * 0.5;
  return s;
}

void Mesh::translate(const Vec3& d) {
  for (Vec3& p : v) p = p + d;
}

void Mesh::transform(const Mat3& m) {
  for (Vec3& p : v) p = m.apply(p);
  if (m.determinant() < 0) flipWinding();
}

void Mesh::flipWinding() {
  for (Tri& tr : t) std::swap(tr.b, tr.c);
}

void Mesh::append(const Mesh& o) {
  uint32_t base = static_cast<uint32_t>(v.size());
  v.insert(v.end(), o.v.begin(), o.v.end());
  t.reserve(t.size() + o.t.size());
  for (const Tri& tr : o.t) t.push_back({tr.a + base, tr.b + base, tr.c + base});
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

Mesh Mesh::fromSoup(const std::vector<Vec3>& soup, double weld) {
  Mesh m;
  m.v.reserve(soup.size() / 2);
  m.t.reserve(soup.size() / 3);
  const double inv = weld > 0 ? 1.0 / weld : 0.0;
  // Vertex ids by their rounded position in an open-addressing table of ids (linear probing): several times quicker
  // than a node-based map on millions of points, and a fraction of its memory. Ids go out in the order the points
  // come, as before.
  std::vector<QKey> keys;  // the rounded position of every vertex made so far
  keys.reserve(soup.size() / 2);
  size_t cap = 1024;
  while (cap < soup.size()) cap <<= 1;  // about one vertex per six points on a closed mesh: load stays low
  std::vector<uint32_t> slots(cap, kNoVertex);
  size_t mask = cap - 1;
  const QKeyHash hash;
  auto grow = [&] {
    cap <<= 1;
    mask = cap - 1;
    slots.assign(cap, kNoVertex);
    for (uint32_t id = 0; id < keys.size(); ++id) {
      size_t s = hash(keys[id]) & mask;
      while (slots[s] != kNoVertex) s = (s + 1) & mask;
      slots[s] = id;
    }
  };
  auto vertexId = [&](const Vec3& p) {
    const QKey k{static_cast<int64_t>(std::llround(p.x * inv)), static_cast<int64_t>(std::llround(p.y * inv)),
                 static_cast<int64_t>(std::llround(p.z * inv))};
    size_t s = hash(k) & mask;
    for (; slots[s] != kNoVertex; s = (s + 1) & mask)
      if (keys[slots[s]] == k) return slots[s];
    const uint32_t id = static_cast<uint32_t>(m.v.size());
    m.v.push_back(p);
    keys.push_back(k);
    slots[s] = id;
    if (keys.size() * 2 > cap) grow();
    return id;
  };
  auto sane = [](const Vec3& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::fabs(p.x) < 1e6 && std::fabs(p.y) < 1e6 &&
           std::fabs(p.z) < 1e6;
  };
  for (size_t i = 0; i + 2 < soup.size(); i += 3) {
    if (!sane(soup[i]) || !sane(soup[i + 1]) || !sane(soup[i + 2])) continue;  // NaN or absurd coordinates of a damaged file
    uint32_t a = vertexId(soup[i]), b = vertexId(soup[i + 1]), c = vertexId(soup[i + 2]);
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
