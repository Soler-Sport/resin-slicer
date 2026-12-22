#include "rs/orient.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "rs/parallel.h"

namespace rs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSections = 64;  // cross-sections across the height, the largest of them counts
// A lowest point (a corner or a tip pointing down) needs a support of its own however steep the faces around it are:
// it counts as this much area to support, about what one support carries at the spacing of the presets.
constexpr double kPointArea = 4;
constexpr double kBetter = 0.02;  // a turn must cost this share less than the way the model stands

Vec3 unit(const Vec3& v) {
  const double l = length(v);
  return l > 0 ? v * (1.0 / l) : Vec3{0, 0, 1};
}

// Two unit vectors at right angles to `up` and to each other.
void frameOf(const Vec3& up, Vec3& e1, Vec3& e2) {
  const Vec3 a = std::fabs(up.x) < 0.9 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  e1 = unit(cross(a, up));
  e2 = cross(up, e1);
}

// The directions tried first: the way the model stands, the six axes, then points spread evenly over the sphere.
std::vector<Vec3> candidates(int n) {
  std::vector<Vec3> d = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
  const double golden = kPi * (3 - std::sqrt(5.0));
  for (int i = 0; i < n; ++i) {
    const double z = 1 - (i + 0.5) * 2.0 / n, r = std::sqrt(std::max(0.0, 1 - z * z)), a = golden * i;
    d.push_back({r * std::cos(a), r * std::sin(a), z});
  }
  return d;
}

}  // namespace

OrientScore orientScore(const Mesh& m, const Vec3& upIn, double overhangAngle) {
  OrientScore s;
  if (m.t.empty() || m.v.empty()) return s;
  const Vec3 up = unit(upIn);
  Vec3 e1, e2;
  frameOf(up, e1, e2);
  // the vertices in the frame of `up`: x, y across, z up
  std::vector<Vec3> p(m.v.size());
  double zmin = std::numeric_limits<double>::max(), zmax = -zmin;
  for (size_t i = 0; i < m.v.size(); ++i) {
    p[i] = {dot(m.v[i], e1), dot(m.v[i], e2), dot(m.v[i], up)};
    zmin = std::min(zmin, p[i].z);
    zmax = std::max(zmax, p[i].z);
  }
  s.height = zmax - zmin;
  // the lowest points: every neighbour higher
  const double tol = 1e-6 * std::max(1.0, zmax - zmin);
  std::vector<char> lowest(m.v.size(), 0), used(m.v.size(), 0);
  for (const Tri& t : m.t) {
    if (t.a >= p.size() || t.b >= p.size() || t.c >= p.size()) continue;
    const uint32_t v[3] = {t.a, t.b, t.c};
    for (int k = 0; k < 3; ++k) {
      if (!used[v[k]]) lowest[v[k]] = used[v[k]] = 1;
      for (int o = 1; o < 3; ++o)
        if (p[v[(k + o) % 3]].z <= p[v[k]].z + tol) lowest[v[k]] = 0;
    }
  }
  for (char l : lowest) s.supportArea += l ? kPointArea : 0;
  // the faces looking down steeper than overhangAngle, those a little less steep in part: a hard limit would make a
  // turn that tips a big face just under it look free
  const double deg = kPi / 180, from = std::sin(std::max(0.0, overhangAngle - 15) * deg),
               to = std::sin(std::min(89.0, overhangAngle + 5) * deg);
  const double dz = s.height / kSections;
  std::array<double, kSections> area{};
  for (const Tri& t : m.t) {
    if (t.a >= p.size() || t.b >= p.size() || t.c >= p.size()) continue;
    const Vec3 &a = p[t.a], &b = p[t.b], &c = p[t.c];
    const Vec3 an = cross(b - a, c - a) * 0.5;  // its area times its outward normal, in the frame
    const double len = length(an);
    if (len <= 0) continue;
    const double down = -an.z / len;  // the sine of its tilt from the vertical, when it looks down
    if (down > from) s.supportArea += -an.z * std::min(1.0, (down - from) / (to - from));
    if (!(dz > 0)) continue;
    // the planes through the triangle: its piece of the outline of each
    const double lo = std::min({a.z, b.z, c.z}), hi = std::max({a.z, b.z, c.z});
    const int k0 = std::max(0, static_cast<int>(std::ceil((lo - zmin) / dz - 0.5)));
    const int k1 = std::min(kSections - 1, static_cast<int>(std::floor((hi - zmin) / dz - 0.5)));
    const Vec3* v[3] = {&a, &b, &c};
    for (int k = k0; k <= k1; ++k) {
      const double z = zmin + (k + 0.5) * dz;
      Vec2 rise{}, fall{};
      int found = 0;
      for (int e = 0; e < 3; ++e) {
        const Vec3 &u = *v[e], &w = *v[(e + 1) % 3];
        const bool uBelow = u.z < z, wBelow = w.z < z;
        if (uBelow == wBelow) continue;
        const double f = (z - u.z) / (w.z - u.z);
        const Vec2 x{u.x + f * (w.x - u.x), u.y + f * (w.y - u.y)};
        (uBelow ? rise : fall) = x;
        ++found;
      }
      if (found == 2) area[static_cast<size_t>(k)] += (rise.x * fall.y - fall.x * rise.y) * 0.5;
    }
  }
  for (double a : area) s.maxSection = std::max(s.maxSection, std::fabs(a));
  return s;
}

Mat3 rotationBetween(const Vec3& fromIn, const Vec3& toIn) {
  const Vec3 from = unit(fromIn), to = unit(toIn);
  const double c = dot(from, to);
  Mat3 r;
  if (c > 1 - 1e-12) return r;
  if (c < -1 + 1e-12) {  // opposite: half a turn about an axis across `from`
    const Vec3 a = unit(cross(from, std::fabs(from.x) < 0.9 ? Vec3{1, 0, 0} : Vec3{0, 1, 0}));
    const double ax[3] = {a.x, a.y, a.z};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) r.m[i * 3 + j] = 2 * ax[i] * ax[j] - (i == j ? 1 : 0);
    return r;
  }
  // Rodrigues: I + [v]x + [v]x^2 / (1 + c), v = from x to
  const Vec3 v = cross(from, to);
  const double k[9] = {0, -v.z, v.y, v.z, 0, -v.x, -v.y, v.x, 0};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      double kk = 0;
      for (int l = 0; l < 3; ++l) kk += k[i * 3 + l] * k[l * 3 + j];
      r.m[i * 3 + j] = (i == j ? 1 : 0) + k[i * 3 + j] + kk / (1 + c);
    }
  return r;
}

OrientResult autoOrient(const Mesh& mesh, const OrientOptions& o, const std::atomic<bool>* cancel) {
  OrientResult res;
  if (mesh.t.empty()) return res;
  const std::vector<Vec3> dirs = candidates(std::max(1, o.directions));
  std::vector<OrientScore> sc(dirs.size());
  parallelFor(dirs.size(), 4, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      if (cancel && *cancel) return;
      sc[i] = orientScore(mesh, dirs[i], o.overhangAngle);
    }
  });
  res.before = res.after = sc[0];
  if (cancel && *cancel) return res;

  // each measure against what it typically is over all directions (the median), so that none of them counts more
  // only because it varies more
  auto median = [&](double OrientScore::*f) {
    std::vector<double> v;
    v.reserve(sc.size());
    for (const OrientScore& s : sc) v.push_back(s.*f);
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return std::max(v[v.size() / 2], 1e-9);
  };
  const double refS = median(&OrientScore::supportArea), refA = median(&OrientScore::maxSection),
               refH = median(&OrientScore::height);
  auto cost = [&](const OrientScore& s) {
    return o.weightSupports * s.supportArea / refS + o.weightSection * s.maxSection / refA +
           o.weightHeight * s.height / refH;
  };
  size_t best = 0;
  for (size_t i = 1; i < sc.size(); ++i)
    if (cost(sc[i]) < cost(sc[best])) best = i;
  Vec3 up = dirs[best];
  OrientScore at = sc[best];

  // then a walk from the best one in smaller and smaller steps, eight ways around it at each
  const double first = std::sqrt(4 * kPi / static_cast<double>(dirs.size()));
  for (double step : {first, first / 2, first / 4, first / 8})
    for (int moves = 0; moves < 6; ++moves) {
      if (cancel && *cancel) return res;
      Vec3 e1, e2;
      frameOf(up, e1, e2);
      std::array<Vec3, 8> next;
      std::array<OrientScore, 8> got;
      for (int k = 0; k < 8; ++k) {
        const double a = k * kPi / 4;
        next[static_cast<size_t>(k)] = unit(up * std::cos(step) + (e1 * std::cos(a) + e2 * std::sin(a)) * std::sin(step));
      }
      parallelFor(8, 1, [&](size_t begin, size_t end) {
        for (size_t k = begin; k < end; ++k) got[k] = orientScore(mesh, next[k], o.overhangAngle);
      });
      int pick = -1;
      for (int k = 0; k < 8; ++k)
        if (cost(got[static_cast<size_t>(k)]) < cost(pick < 0 ? at : got[static_cast<size_t>(pick)])) pick = k;
      if (pick < 0) break;
      up = next[static_cast<size_t>(pick)];
      at = got[static_cast<size_t>(pick)];
    }

  // a turn is only worth making when it is clearly better than the way the model stands
  if (cost(at) < cost(res.before) * (1 - kBetter)) {
    res.up = up;
    res.rotation = rotationBetween(up, {0, 0, 1});
    res.after = at;
    res.turned = true;
  }
  return res;
}

}  // namespace rs
