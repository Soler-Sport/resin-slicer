#include "rs/primitives.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSegments = 96;  // around the vertical axis
constexpr int kRings = 48;     // sphere latitude bands
constexpr int kTubeSegments = 48;

// Orients every triangle outwards: the builders below do not track winding, the sign of the volume does.
Mesh finish(Mesh m) {
  if (m.volume() < 0) m.flipWinding();
  const Box b = m.bounds();
  m.translate({-b.center().x, -b.center().y, -b.mn.z});
  return m;
}

// Prism or pyramid frustum with an elliptical / polygonal base: `top` is the scale of the top ring
// relative to the bottom one (1 = cylinder, 0 = cone).
Mesh extrude(double rx, double ry, double h, int n, double top, double phase) {
  Mesh m;
  for (int i = 0; i < n; ++i) {
    const double a = phase + 2 * kPi * i / n;
    m.v.push_back({rx * std::cos(a), ry * std::sin(a), 0});
  }
  const bool apex = top <= 0;
  if (!apex)
    for (int i = 0; i < n; ++i) {
      const double a = phase + 2 * kPi * i / n;
      m.v.push_back({top * rx * std::cos(a), top * ry * std::sin(a), h});
    }
  const uint32_t bottomCentre = static_cast<uint32_t>(m.v.size());
  m.v.push_back({0, 0, 0});
  const uint32_t topCentre = static_cast<uint32_t>(m.v.size());
  m.v.push_back({0, 0, h});
  const auto N = static_cast<uint32_t>(n);
  for (uint32_t i = 0; i < N; ++i) {
    const uint32_t j = (i + 1) % N;
    m.t.push_back({bottomCentre, j, i});
    if (apex) {
      m.t.push_back({i, j, topCentre});
    } else {
      m.t.push_back({i, j, N + j});
      m.t.push_back({i, N + j, N + i});
      m.t.push_back({topCentre, N + i, N + j});
    }
  }
  return m;
}

Mesh ellipsoid(double rx, double ry, double rz, int seg, int rings) {
  Mesh m;
  m.v.push_back({0, 0, rz});  // north pole
  for (int i = 1; i < rings; ++i) {
    const double th = kPi * i / rings;
    for (int j = 0; j < seg; ++j) {
      const double a = 2 * kPi * j / seg;
      m.v.push_back({rx * std::sin(th) * std::cos(a), ry * std::sin(th) * std::sin(a), rz * std::cos(th)});
    }
  }
  m.v.push_back({0, 0, -rz});  // south pole
  const auto S = static_cast<uint32_t>(seg);
  const uint32_t south = static_cast<uint32_t>(m.v.size() - 1);
  auto ring = [&](int i, uint32_t j) { return static_cast<uint32_t>(1 + (i - 1) * seg) + j % S; };
  for (uint32_t j = 0; j < S; ++j) {
    m.t.push_back({0, ring(1, j), ring(1, j + 1)});
    m.t.push_back({south, ring(rings - 1, j + 1), ring(rings - 1, j)});
  }
  for (int i = 1; i < rings - 1; ++i)
    for (uint32_t j = 0; j < S; ++j) {
      m.t.push_back({ring(i, j), ring(i + 1, j), ring(i + 1, j + 1)});
      m.t.push_back({ring(i, j), ring(i + 1, j + 1), ring(i, j + 1)});
    }
  return m;
}

Mesh torus(double major, double minor, int seg, int tube) {
  Mesh m;
  for (int i = 0; i < seg; ++i) {
    const double a = 2 * kPi * i / seg;
    for (int j = 0; j < tube; ++j) {
      const double b = 2 * kPi * j / tube;
      const double r = major + minor * std::cos(b);
      m.v.push_back({r * std::cos(a), r * std::sin(a), minor * std::sin(b)});
    }
  }
  const auto S = static_cast<uint32_t>(seg), T = static_cast<uint32_t>(tube);
  for (uint32_t i = 0; i < S; ++i)
    for (uint32_t j = 0; j < T; ++j) {
      const uint32_t i1 = (i + 1) % S, j1 = (j + 1) % T;
      const uint32_t a = i * T + j, b = i1 * T + j, c = i1 * T + j1, d = i * T + j1;
      m.t.push_back({a, b, c});
      m.t.push_back({a, c, d});
    }
  return m;
}

}  // namespace

Mesh makePrimitive(PrimitiveKind kind, double sx, double sy, double sz) {
  sx = std::max(sx, 0.01);
  sy = std::max(sy, 0.01);
  sz = std::max(sz, 0.01);
  switch (kind) {
    case PrimitiveKind::Cube:
      return finish(Mesh::makeBox(sx, sy, sz));
    case PrimitiveKind::Cylinder:
      return finish(extrude(sx / 2, sy / 2, sz, kSegments, 1.0, 0.0));
    case PrimitiveKind::Cone:
      return finish(extrude(sx / 2, sy / 2, sz, kSegments, 0.0, 0.0));
    case PrimitiveKind::Pyramid:  // a 4-sided cone whose corners sit at (+-sx/2, +-sy/2)
      return finish(extrude(sx / std::sqrt(2.0), sy / std::sqrt(2.0), sz, 4, 0.0, kPi / 4));
    case PrimitiveKind::Sphere:
      return finish(ellipsoid(sx / 2, sy / 2, sz / 2, kSegments, kRings));
    case PrimitiveKind::Torus: {
      const double tube = std::min(sz, sx * 0.9);
      return finish(torus((sx - tube) / 2, tube / 2, kSegments, kTubeSegments));
    }
  }
  return {};
}

// ------------------------------------------------------------------ extruded outlines

namespace {

double orient(const Vec2& a, const Vec2& b, const Vec2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }
bool same(const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; }

double signedArea(const Outline& r) {
  double a = 0;
  for (size_t i = 0; i < r.size(); ++i) {
    const Vec2 &p = r[i], &q = r[(i + 1) % r.size()];
    a += p.x * q.y - q.x * p.y;
  }
  return a / 2;
}

// Even-odd: whether the point lies inside the outline.
bool inside(const Outline& r, const Vec2& p) {
  bool in = false;
  for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
    if ((r[i].y > p.y) != (r[j].y > p.y) && p.x < (r[j].x - r[i].x) * (p.y - r[i].y) / (r[j].y - r[i].y) + r[i].x) in = !in;
  return in;
}

// Whether segments a-b and c-d cross at a point that is an end of neither.
bool crosses(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d) {
  if (same(a, c) || same(a, d) || same(b, c) || same(b, d)) return false;
  const double d1 = orient(a, b, c), d2 = orient(a, b, d), d3 = orient(c, d, a), d4 = orient(c, d, b);
  return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0)) && d1 != 0 && d2 != 0 && d3 != 0 && d4 != 0;
}

// Ear clipping of one counter-clockwise polygon (a bridged outer outline with its holes may repeat points).
void clipEars(const std::vector<Vec2>& P, std::vector<uint32_t>& out) {
  std::vector<uint32_t> idx(P.size());
  for (size_t i = 0; i < idx.size(); ++i) idx[i] = static_cast<uint32_t>(i);
  size_t i = 0;
  while (idx.size() > 3) {
    const size_t m = idx.size();
    bool clipped = false;
    size_t worst = 0;
    double worstCross = 1e300;
    for (size_t tries = 0; tries < m && !clipped; ++tries, i = (i + 1) % m) {
      const uint32_t a = idx[(i + m - 1) % m], b = idx[i], c = idx[(i + 1) % m];
      const double cr = orient(P[a], P[b], P[c]);
      if (std::fabs(cr) < worstCross) {
        worstCross = std::fabs(cr);
        worst = i;
      }
      if (cr <= 1e-12) continue;  // a reflex or flat corner is no ear
      bool free = true;
      for (size_t k = 0; k < m && free; ++k) {
        const uint32_t v = idx[k];
        if (v == a || v == b || v == c || same(P[v], P[a]) || same(P[v], P[b]) || same(P[v], P[c])) continue;
        if (orient(P[a], P[b], P[v]) >= 0 && orient(P[b], P[c], P[v]) >= 0 && orient(P[c], P[a], P[v]) >= 0) free = false;
      }
      if (!free) continue;
      out.insert(out.end(), {a, b, c});
      idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(i));
      clipped = true;
      break;
    }
    if (!clipped) idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(worst));  // a sliver: drop its corner, go on
    if (i >= idx.size()) i = 0;
  }
  if (idx.size() == 3 && orient(P[idx[0]], P[idx[1]], P[idx[2]]) > 1e-12) out.insert(out.end(), {idx[0], idx[1], idx[2]});
}

// The outer outline (counter-clockwise) joined with its holes (clockwise) by bridges into one polygon.
std::vector<Vec2> bridged(const Outline& outer, std::vector<Outline> holes) {
  std::vector<Vec2> poly = outer;
  auto rightmost = [](const Outline& h) {
    size_t m = 0;
    for (size_t i = 1; i < h.size(); ++i)
      if (h[i].x > h[m].x) m = i;
    return m;
  };
  std::sort(holes.begin(), holes.end(), [&](const Outline& a, const Outline& b) { return a[rightmost(a)].x > b[rightmost(b)].x; });
  for (size_t hi = 0; hi < holes.size(); ++hi) {
    const Outline& h = holes[hi];
    const size_t m = rightmost(h);
    const Vec2 M = h[m];
    std::vector<size_t> order(poly.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto d2 = [&](size_t i) { return (poly[i].x - M.x) * (poly[i].x - M.x) + (poly[i].y - M.y) * (poly[i].y - M.y); };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d2(a) < d2(b); });
    size_t pick = order.empty() ? 0 : order[0];
    for (size_t cand : order) {
      const Vec2 P = poly[cand], mid{(P.x + M.x) / 2, (P.y + M.y) / 2};
      // the bridge must lie in the material: inside the outer outline, outside this and the holes still to join
      bool ok = inside(outer, mid) && !inside(h, mid);
      for (size_t k = hi + 1; k < holes.size() && ok; ++k) ok = !inside(holes[k], mid);
      for (size_t i = 0; i < poly.size() && ok; ++i)
        if (crosses(P, M, poly[i], poly[(i + 1) % poly.size()])) ok = false;
      for (size_t i = 0; i < h.size() && ok; ++i)
        if (crosses(P, M, h[i], h[(i + 1) % h.size()])) ok = false;
      for (size_t k = hi + 1; k < holes.size() && ok; ++k)
        for (size_t i = 0; i < holes[k].size() && ok; ++i)
          if (crosses(P, M, holes[k][i], holes[k][(i + 1) % holes[k].size()])) ok = false;
      if (ok) {
        pick = cand;
        break;
      }
    }
    std::vector<Vec2> next(poly.begin(), poly.begin() + static_cast<std::ptrdiff_t>(pick) + 1);
    for (size_t k = 0; k <= h.size(); ++k) next.push_back(h[(m + k) % h.size()]);
    next.push_back(poly[pick]);
    next.insert(next.end(), poly.begin() + static_cast<std::ptrdiff_t>(pick) + 1, poly.end());
    poly = std::move(next);
  }
  return poly;
}

}  // namespace

Mesh extrudeOutlines(const std::vector<Outline>& input, double height) {
  if (!(height > 0)) return {};
  // clean outlines: no repeated points, three at least, some area
  std::vector<Outline> rings;
  for (const Outline& in : input) {
    Outline r;
    for (const Vec2& p : in)
      if (std::isfinite(p.x) && std::isfinite(p.y) && (r.empty() || !same(r.back(), p))) r.push_back(p);
    while (r.size() > 1 && same(r.front(), r.back())) r.pop_back();
    if (r.size() >= 3 && std::fabs(signedArea(r)) > 1e-9) rings.push_back(std::move(r));
  }
  if (rings.empty()) return {};
  // nesting by even-odd: how many other outlines hold a point of this one; a part at even depth, a hole at odd
  std::vector<int> depth(rings.size(), 0), parent(rings.size(), -1);
  for (size_t i = 0; i < rings.size(); ++i)
    for (size_t j = 0; j < rings.size(); ++j)
      if (i != j && std::fabs(signedArea(rings[j])) > std::fabs(signedArea(rings[i])) && inside(rings[j], rings[i][0])) {
        ++depth[i];
        if (parent[i] < 0 || std::fabs(signedArea(rings[j])) < std::fabs(signedArea(rings[static_cast<size_t>(parent[i])])))
          parent[i] = static_cast<int>(j);
      }
  for (size_t i = 0; i < rings.size(); ++i) {
    const bool part = depth[i] % 2 == 0;
    if ((signedArea(rings[i]) > 0) != part) std::reverse(rings[i].begin(), rings[i].end());  // parts ccw, holes cw
  }

  std::vector<Vec3> soup;
  auto tri = [&](const Vec3& a, const Vec3& b, const Vec3& c) { soup.insert(soup.end(), {a, b, c}); };
  for (size_t i = 0; i < rings.size(); ++i) {
    const Outline& r = rings[i];
    for (size_t k = 0; k < r.size(); ++k) {  // the wall: outward is to the right of a ccw part, and of a cw hole
      const Vec2 &a = r[k], &b = r[(k + 1) % r.size()];
      tri({a.x, a.y, 0}, {b.x, b.y, 0}, {b.x, b.y, height});
      tri({a.x, a.y, 0}, {b.x, b.y, height}, {a.x, a.y, height});
    }
    if (depth[i] % 2) continue;
    std::vector<Outline> holes;
    for (size_t j = 0; j < rings.size(); ++j)
      if (parent[j] == static_cast<int>(i) && depth[j] % 2) holes.push_back(rings[j]);
    const std::vector<Vec2> poly = bridged(r, holes);
    std::vector<uint32_t> t;
    clipEars(poly, t);
    for (size_t k = 0; k + 2 < t.size(); k += 3) {
      const Vec2 &a = poly[t[k]], &b = poly[t[k + 1]], &c = poly[t[k + 2]];
      tri({a.x, a.y, height}, {b.x, b.y, height}, {c.x, c.y, height});
      tri({a.x, a.y, 0}, {c.x, c.y, 0}, {b.x, b.y, 0});
    }
  }
  return finish(Mesh::fromSoup(soup));
}

}  // namespace rs
