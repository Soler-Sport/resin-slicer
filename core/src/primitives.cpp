#include "rs/primitives.h"

#include <algorithm>
#include <cmath>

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
    case PrimitiveKind::Box:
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

}  // namespace rs
