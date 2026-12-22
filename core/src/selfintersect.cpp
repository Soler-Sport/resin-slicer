// Triangles of a mesh that cross other triangles of the same mesh (rs::findSelfIntersections).
#include "rs/meshtools.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "rs/parallel.h"

namespace rs {

namespace {

double orient(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) { return dot(cross(b - a, c - a), d - a); }

// Whether the segment p-q passes through the inside of the triangle a-b-c: its ends strictly on the two sides of the
// plane and the crossing strictly inside the three edges. A segment in the plane, or one that only touches an edge
// or a corner, does not count.
bool segmentCrosses(const Vec3& p, const Vec3& q, const Vec3& a, const Vec3& b, const Vec3& c, double eps) {
  const double dp = orient(a, b, c, p), dq = orient(a, b, c, q);
  if (!((dp > eps && dq < -eps) || (dp < -eps && dq > eps))) return false;
  const double u = orient(p, q, a, b), v = orient(p, q, b, c), w = orient(p, q, c, a);
  return (u > eps && v > eps && w > eps) || (u < -eps && v < -eps && w < -eps);
}

// Two triangles that are not in one plane cross when an edge of one passes through the other: the segment the two
// have in common ends on edges.
bool trianglesCross(const std::array<Vec3, 3>& s, const std::array<Vec3, 3>& t, double eps) {
  for (int k = 0; k < 3; ++k) {
    if (segmentCrosses(s[k], s[(k + 1) % 3], t[0], t[1], t[2], eps)) return true;
    if (segmentCrosses(t[k], t[(k + 1) % 3], s[0], s[1], s[2], eps)) return true;
  }
  return false;
}

}  // namespace

SelfIntersections findSelfIntersections(const Mesh& m, const std::atomic<bool>* cancel) {
  SelfIntersections out;
  const size_t nt = m.t.size();
  if (nt < 2 || m.v.empty()) return out;

  // Vertex ids with the vertices that coincide (to 1e-5 mm) made one, the triangles kept as they are: two triangles
  // that share an edge meet along it and are not a crossing, also in a mesh stored as a soup.
  std::vector<uint32_t> id(m.v.size());
  {
    auto q = [](double x) { return std::llround(x * 1e5); };
    std::vector<std::pair<std::array<long long, 3>, uint32_t>> keys(m.v.size());
    for (size_t i = 0; i < m.v.size(); ++i) keys[i] = {{q(m.v[i].x), q(m.v[i].y), q(m.v[i].z)}, static_cast<uint32_t>(i)};
    std::sort(keys.begin(), keys.end());
    uint32_t next = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
      if (i > 0 && keys[i].first != keys[i - 1].first) ++next;
      id[keys[i].second] = next;
    }
  }

  // the boxes of the triangles, and a grid of cells about the size of a triangle
  std::vector<Box> boxes(nt);
  std::vector<char> usable(nt, 0);
  Box all;
  double extent = 0;
  size_t counted = 0;
  for (size_t i = 0; i < nt; ++i) {
    const Tri& t = m.t[i];
    if (t.a >= m.v.size() || t.b >= m.v.size() || t.c >= m.v.size()) continue;
    if (id[t.a] == id[t.b] || id[t.b] == id[t.c] || id[t.a] == id[t.c]) continue;  // degenerate
    for (uint32_t v : {t.a, t.b, t.c}) boxes[i].add(m.v[v]);
    const Vec3 s = boxes[i].size();
    if (length(cross(m.v[t.b] - m.v[t.a], m.v[t.c] - m.v[t.a])) <= 0) continue;
    usable[i] = 1;
    all.add(boxes[i]);
    extent += std::max({s.x, s.y, s.z});
    ++counted;
  }
  if (counted < 2) return out;
  const Vec3 size = all.size();
  double cell = std::max(extent / static_cast<double>(counted), std::max({size.x, size.y, size.z}) / 1e6);
  if (!(cell > 0)) return out;
  constexpr long long kSide = 1 << 21;  // cells along an axis that fit in a key
  auto index = [&](double v, double lo) {
    return std::clamp(static_cast<long long>(std::floor((v - lo) / cell)), 0LL, kSide - 1);
  };
  // a few very large triangles over a fine grid would fill millions of cells: the grid is made coarser until the
  // entries are a small multiple of the triangles
  const size_t limit = 8 * counted + 1000000;
  for (;;) {
    size_t entries = 0;
    for (size_t i = 0; i < nt && entries <= limit; ++i) {
      if (!usable[i]) continue;
      const Box& b = boxes[i];
      entries += static_cast<size_t>((index(b.mx.x, all.mn.x) - index(b.mn.x, all.mn.x) + 1) *
                                     (index(b.mx.y, all.mn.y) - index(b.mn.y, all.mn.y) + 1) *
                                     (index(b.mx.z, all.mn.z) - index(b.mn.z, all.mn.z) + 1));
    }
    if (entries <= limit) break;
    cell *= 1.5;
  }
  auto key = [](long long x, long long y, long long z) {
    return static_cast<uint64_t>(x) | (static_cast<uint64_t>(y) << 21) | (static_cast<uint64_t>(z) << 42);
  };
  std::vector<std::pair<uint64_t, uint32_t>> entries;
  for (size_t i = 0; i < nt; ++i) {
    if (!usable[i]) continue;
    const Box& b = boxes[i];
    for (long long z = index(b.mn.z, all.mn.z); z <= index(b.mx.z, all.mn.z); ++z)
      for (long long y = index(b.mn.y, all.mn.y); y <= index(b.mx.y, all.mn.y); ++y)
        for (long long x = index(b.mn.x, all.mn.x); x <= index(b.mx.x, all.mn.x); ++x)
          entries.push_back({key(x, y, z), static_cast<uint32_t>(i)});
  }
  parallelSort(entries, [](const std::pair<uint64_t, uint32_t>& a, const std::pair<uint64_t, uint32_t>& b) { return a < b; });
  std::vector<size_t> starts;  // the cells with two triangles or more
  for (size_t i = 0; i < entries.size();) {
    size_t e = i;
    while (e < entries.size() && entries[e].first == entries[i].first) ++e;
    if (e - i > 1) starts.push_back(i);
    i = e;
  }

  std::mutex mu;
  std::vector<std::pair<uint32_t, uint32_t>> found;
  parallelFor(starts.size(), 64, [&](size_t begin, size_t end) {
    std::vector<std::pair<uint32_t, uint32_t>> local;
    for (size_t g = begin; g < end; ++g) {
      if (cancel && *cancel) return;
      const size_t s = starts[g];
      const uint64_t here = entries[s].first;
      size_t e = s;
      while (e < entries.size() && entries[e].first == here) ++e;
      for (size_t i = s; i < e; ++i)
        for (size_t j = i + 1; j < e; ++j) {
          const uint32_t a = entries[i].second, b = entries[j].second;
          const Box &ba = boxes[a], &bb = boxes[b];
          const Vec3 lo{std::max(ba.mn.x, bb.mn.x), std::max(ba.mn.y, bb.mn.y), std::max(ba.mn.z, bb.mn.z)};
          if (lo.x > std::min(ba.mx.x, bb.mx.x) || lo.y > std::min(ba.mx.y, bb.mx.y) || lo.z > std::min(ba.mx.z, bb.mx.z))
            continue;
          // the pair is looked at in one cell only: the one where the overlap of their boxes starts
          if (key(index(lo.x, all.mn.x), index(lo.y, all.mn.y), index(lo.z, all.mn.z)) != here) continue;
          const Tri &ta = m.t[a], &tb = m.t[b];
          const uint32_t ia[3] = {id[ta.a], id[ta.b], id[ta.c]}, ib[3] = {id[tb.a], id[tb.b], id[tb.c]};
          int shared = 0;
          for (uint32_t x : ia)
            for (uint32_t y : ib) shared += x == y;
          if (shared >= 2) continue;  // neighbours along an edge
          const std::array<Vec3, 3> pa{m.v[ta.a], m.v[ta.b], m.v[ta.c]}, pb{m.v[tb.a], m.v[tb.b], m.v[tb.c]};
          const Vec3 sa = ba.size(), sb = bb.size();
          const double scale = std::max({sa.x, sa.y, sa.z, sb.x, sb.y, sb.z});
          if (trianglesCross(pa, pb, 1e-10 * scale * scale * scale)) local.push_back({a, b});
        }
    }
    std::lock_guard<std::mutex> lock(mu);
    found.insert(found.end(), local.begin(), local.end());
  });
  if (cancel && *cancel) return {};
  out.pairs = found.size();
  out.triangles.reserve(found.size() * 2);
  for (const auto& p : found) {
    out.triangles.push_back(p.first);
    out.triangles.push_back(p.second);
  }
  std::sort(out.triangles.begin(), out.triangles.end());
  out.triangles.erase(std::unique(out.triangles.begin(), out.triangles.end()), out.triangles.end());
  return out;
}

}  // namespace rs
