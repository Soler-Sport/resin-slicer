#include "rs/meshcut.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <unordered_map>

namespace rs {

namespace {

constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();
constexpr size_t kNoRing = std::numeric_limits<size_t>::max();

uint64_t pairKey(uint32_t a, uint32_t b) { return (static_cast<uint64_t>(a) << 32) | b; }

struct Dsu {
  std::vector<uint32_t> p;
  explicit Dsu(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0u); }
  uint32_t find(uint32_t x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
  }
  void unite(uint32_t a, uint32_t b) { p[find(a)] = find(b); }
};

double cross2(const Vec2& a, const Vec2& b, const Vec2& c) {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool segmentsCross(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d) {
  const double d1 = cross2(a, b, c), d2 = cross2(a, b, d), d3 = cross2(c, d, a), d4 = cross2(c, d, b);
  return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
}

bool inside(const std::vector<Vec2>& poly, const Vec2& p) {
  bool in = false;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
    if ((poly[i].y > p.y) != (poly[j].y > p.y) &&
        p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)
      in = !in;
  return in;
}

double area(const std::vector<Vec2>& poly) {
  double a = 0;
  for (size_t i = 0; i < poly.size(); ++i) {
    const Vec2 &p = poly[i], &q = poly[(i + 1) % poly.size()];
    a += p.x * q.y - q.x * p.y;
  }
  return a * 0.5;
}

// Closes the open outlines of `tris` that lie in the plane. Returns the number of outlines.
int capHalf(const std::vector<Vec3>& v, const std::vector<char>& onPlane, const Vec3& n, std::vector<Tri>& tris) {
  std::unordered_map<uint64_t, int> directed;
  for (const Tri& t : tris) {
    directed[pairKey(t.a, t.b)]++;
    directed[pairKey(t.b, t.c)]++;
    directed[pairKey(t.c, t.a)]++;
  }
  std::unordered_map<uint32_t, std::vector<uint32_t>> next;  // along the run of the triangles
  for (const auto& kv : directed) {
    const uint32_t a = static_cast<uint32_t>(kv.first >> 32), b = static_cast<uint32_t>(kv.first & 0xFFFFFFFFu);
    if (directed.count(pairKey(b, a))) continue;
    if (onPlane[a] && onPlane[b]) next[a].push_back(b);
  }
  std::vector<uint32_t> starts;
  for (const auto& kv : next) starts.push_back(kv.first);
  std::sort(starts.begin(), starts.end());
  std::vector<std::vector<uint32_t>> loops;
  for (uint32_t s : starts) {
    while (!next[s].empty()) {
      std::vector<uint32_t> path{s};
      std::unordered_map<uint32_t, size_t> at{{s, 0}};
      uint32_t cur = s;
      for (;;) {
        auto& out = next[cur];
        if (out.empty()) break;
        const uint32_t to = out.back();
        out.pop_back();
        const auto seen = at.find(to);
        if (seen != at.end()) {
          const size_t from = seen->second;
          std::vector<uint32_t> loop(path.begin() + static_cast<std::ptrdiff_t>(from), path.end());
          for (size_t i = from + 1; i < path.size(); ++i) at.erase(path[i]);
          path.resize(from + 1);
          if (loop.size() >= 3) loops.push_back(std::move(loop));
        } else {
          at[to] = path.size();
          path.push_back(to);
        }
        cur = to;
      }
    }
  }
  if (loops.empty()) return 0;

  // the cap runs the other way along every outline
  for (auto& l : loops) std::reverse(l.begin(), l.end());
  const Vec3 ref = std::fabs(n.x) < 0.8 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  Vec3 u = cross(n, ref);
  u = u * (1.0 / length(u));
  const Vec3 w = cross(n, u);
  auto flat = [&](uint32_t id, double wsign) { return Vec2{dot(v[id], u), dot(v[id], w) * wsign}; };
  auto project = [&](const std::vector<uint32_t>& l, double wsign) {
    std::vector<Vec2> p;
    p.reserve(l.size());
    for (uint32_t id : l) p.push_back(flat(id, wsign));
    return p;
  };
  double total = 0;
  for (const auto& l : loops) total += area(project(l, 1));
  const double wsign = total >= 0 ? 1 : -1;  // the outlines of the solid run counter-clockwise, the holes the other way

  struct Ring {
    std::vector<uint32_t> ids;
    std::vector<Vec2> pts;
    double area;
  };
  std::vector<Ring> outers, holes;
  for (auto& l : loops) {
    Ring r{l, project(l, wsign), 0};
    r.area = area(r.pts);
    (r.area > 0 ? outers : holes).push_back(std::move(r));
  }
  std::vector<std::vector<size_t>> holesOf(outers.size());
  for (size_t h = 0; h < holes.size(); ++h) {
    size_t best = kNoRing;
    for (size_t o = 0; o < outers.size(); ++o)
      if (inside(outers[o].pts, holes[h].pts[0]) && (best == kNoRing || outers[o].area < outers[best].area)) best = o;
    if (best != kNoRing) holesOf[best].push_back(h);
  }

  for (size_t o = 0; o < outers.size(); ++o) {
    std::vector<uint32_t> poly = outers[o].ids;
    std::vector<size_t> todo = holesOf[o];
    auto maxX = [&](size_t h) {
      double m = -1e300;
      for (const Vec2& p : holes[h].pts) m = std::max(m, p.x);
      return m;
    };
    std::sort(todo.begin(), todo.end(), [&](size_t a, size_t b) { return maxX(a) > maxX(b); });
    auto pt = [&](uint32_t id) { return flat(id, wsign); };
    for (size_t k = 0; k < todo.size(); ++k) {
      const Ring& hole = holes[todo[k]];
      size_t mi = 0;
      for (size_t i = 1; i < hole.pts.size(); ++i)
        if (hole.pts[i].x > hole.pts[mi].x) mi = i;
      const Vec2 m = hole.pts[mi];
      std::vector<Vec2> pp;
      pp.reserve(poly.size());
      for (uint32_t id : poly) pp.push_back(pt(id));
      size_t bestI = kNoRing;
      double bestD = 1e300;
      for (size_t i = 0; i < poly.size(); ++i) {
        const Vec2 p = pp[i];
        const double dd = (p.x - m.x) * (p.x - m.x) + (p.y - m.y) * (p.y - m.y);
        if (dd >= bestD) continue;
        bool clear = true;
        auto blocked = [&](const std::vector<Vec2>& ring, size_t skipA, size_t skipB) {
          for (size_t e = 0; e < ring.size() && clear; ++e) {
            if (e == skipA || e == skipB) continue;
            if (segmentsCross(m, p, ring[e], ring[(e + 1) % ring.size()])) clear = false;
          }
        };
        blocked(pp, (i + pp.size() - 1) % pp.size(), i);
        blocked(hole.pts, (mi + hole.pts.size() - 1) % hole.pts.size(), mi);
        for (size_t j = k + 1; j < todo.size() && clear; ++j) blocked(holes[todo[j]].pts, kNoRing, kNoRing);
        if (clear) {
          bestD = dd;
          bestI = i;
        }
      }
      if (bestI == kNoRing) continue;  // no way through: this hole stays filled
      std::vector<uint32_t> merged(poly.begin(), poly.begin() + static_cast<std::ptrdiff_t>(bestI) + 1);
      for (size_t i = 0; i <= hole.ids.size(); ++i) merged.push_back(hole.ids[(mi + i) % hole.ids.size()]);
      merged.push_back(poly[bestI]);
      merged.insert(merged.end(), poly.begin() + static_cast<std::ptrdiff_t>(bestI) + 1, poly.end());
      poly = std::move(merged);
    }

    // ears of the counter-clockwise polygon; points that coincide with a corner (the bridges) do not count
    while (poly.size() > 3) {
      bool cut = false;
      const size_t cnt = poly.size();
      for (size_t i = 0; i < cnt && !cut; ++i) {
        const uint32_t ia = poly[(i + cnt - 1) % cnt], ib = poly[i], ic = poly[(i + 1) % cnt];
        const Vec2 a = pt(ia), b = pt(ib), c = pt(ic);
        if (cross2(a, b, c) <= 1e-12) continue;
        bool empty = true;
        for (size_t j = 0; j < cnt && empty; ++j) {
          const Vec2 p = pt(poly[j]);
          auto same = [&](const Vec2& q) { return p.x == q.x && p.y == q.y; };
          if (same(a) || same(b) || same(c)) continue;
          if (cross2(a, b, p) >= 0 && cross2(b, c, p) >= 0 && cross2(c, a, p) >= 0) empty = false;
        }
        if (!empty) continue;
        tris.push_back({ia, ib, ic});
        poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
        cut = true;
      }
      if (!cut) break;
    }
    if (poly.size() == 3) {
      tris.push_back({poly[0], poly[1], poly[2]});
    } else {  // the ears ran out (a degenerate outline): a fan keeps the part closed
      for (size_t i = 1; i + 1 < poly.size(); ++i) tris.push_back({poly[0], poly[i], poly[i + 1]});
    }
  }
  return static_cast<int>(outers.size());
}

Mesh compact(const std::vector<Vec3>& v, const std::vector<Tri>& tris) {
  Mesh out;
  std::vector<uint32_t> map(v.size(), kNone);
  auto take = [&](uint32_t id) {
    if (map[id] == kNone) {
      map[id] = static_cast<uint32_t>(out.v.size());
      out.v.push_back(v[id]);
    }
    return map[id];
  };
  for (const Tri& t : tris) {
    const uint32_t a = take(t.a), b = take(t.b), c = take(t.c);
    out.t.push_back({a, b, c});
  }
  return out;
}

}  // namespace

CutResult cutMesh(const Mesh& mesh, const Vec3& point, const Vec3& normal) {
  CutResult res;
  const double big = std::max({std::fabs(normal.x), std::fabs(normal.y), std::fabs(normal.z)});
  if (mesh.empty() || !(big > 0) || !std::isfinite(big)) {  // no direction (or NaN / inf): nothing to cut with
    res.above = mesh;
    return res;
  }
  const Vec3 n = normal * (1.0 / big) * (1.0 / length(normal * (1.0 / big)));
  const Box box = mesh.bounds();
  const double eps = 1e-9 * std::max(1.0, length(box.size()));

  std::vector<Vec3> v = mesh.v;
  std::vector<double> d(v.size());
  std::vector<char> onPlane(v.size(), 0);
  for (size_t i = 0; i < v.size(); ++i) {
    d[i] = dot(v[i] - point, n);
    if (std::fabs(d[i]) < eps) {
      d[i] = 0;
      onPlane[i] = 1;
    }
  }

  std::unordered_map<uint64_t, uint32_t> cutPoint;  // edge (lower id first) -> the vertex where it crosses
  auto crossing = [&](uint32_t a, uint32_t b) {
    const uint32_t lo = std::min(a, b), hi = std::max(a, b);
    const auto it = cutPoint.find(pairKey(lo, hi));
    if (it != cutPoint.end()) return it->second;
    const double t = d[lo] / (d[lo] - d[hi]);
    Vec3 p = v[lo] + (v[hi] - v[lo]) * t;
    p = p - n * dot(p - point, n);  // exactly in the plane, so the caps are flat
    const uint32_t id = static_cast<uint32_t>(v.size());
    v.push_back(p);
    d.push_back(0);
    onPlane.push_back(1);
    cutPoint[pairKey(lo, hi)] = id;
    return id;
  };

  std::vector<Tri> up, down;
  for (const Tri& t : mesh.t) {
    const uint32_t ids[3] = {t.a, t.b, t.c};
    if (d[t.a] == 0 && d[t.b] == 0 && d[t.c] == 0) continue;  // lies in the plane: the caps replace it
    for (int side = 1; side >= -1; side -= 2) {
      uint32_t poly[4];
      int cnt = 0;
      for (int k = 0; k < 3; ++k) {
        const uint32_t p = ids[k], q = ids[(k + 1) % 3];
        const double sp = d[p] * side, sq = d[q] * side;
        if (sp >= 0) poly[cnt++] = p;
        if ((sp > 0 && sq < 0) || (sp < 0 && sq > 0)) poly[cnt++] = crossing(p, q);
      }
      if (cnt < 3) continue;
      std::vector<Tri>& out = side > 0 ? up : down;
      for (int k = 1; k + 1 < cnt; ++k) out.push_back({poly[0], poly[k], poly[k + 1]});
    }
  }

  const int caps = capHalf(v, onPlane, n * -1.0, up);
  res.capLoops = std::max(caps, capHalf(v, onPlane, n, down));
  res.above = compact(v, up);
  res.below = compact(v, down);
  return res;
}

std::vector<Mesh> splitShells(const Mesh& input) {
  std::vector<Vec3> soup;
  soup.reserve(input.t.size() * 3);
  for (const Tri& t : input.t) {
    soup.push_back(input.v[t.a]);
    soup.push_back(input.v[t.b]);
    soup.push_back(input.v[t.c]);
  }
  const Mesh m = Mesh::fromSoup(soup);
  Dsu dsu(m.v.size());
  for (const Tri& t : m.t) {
    dsu.unite(t.a, t.b);
    dsu.unite(t.b, t.c);
  }
  std::unordered_map<uint32_t, std::vector<Tri>> groups;
  std::vector<uint32_t> order;
  for (const Tri& t : m.t) {
    const uint32_t root = dsu.find(t.a);
    if (!groups.count(root)) order.push_back(root);
    groups[root].push_back(t);
  }
  std::vector<Mesh> out;
  for (uint32_t root : order) out.push_back(compact(m.v, groups[root]));
  // a shell facing inwards is the cavity of a hollow part: it goes back into the smallest part around it
  for (size_t i = 0; i < out.size();) {
    if (out[i].volume() >= 0) {
      ++i;
      continue;
    }
    const Box inner = out[i].bounds();
    size_t host = out.size();
    for (size_t k = 0; k < out.size(); ++k) {
      if (k == i || out[k].volume() <= 0) continue;
      const Box b = out[k].bounds();
      const bool holds = b.mn.x <= inner.mn.x && b.mn.y <= inner.mn.y && b.mn.z <= inner.mn.z && b.mx.x >= inner.mx.x &&
                         b.mx.y >= inner.mx.y && b.mx.z >= inner.mx.z;
      if (holds && (host == out.size() || out[k].volume() < out[host].volume())) host = k;
    }
    if (host == out.size()) {
      ++i;  // nothing around it: it stays what it is
      continue;
    }
    out[host].append(out[i]);
    out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
  }
  std::stable_sort(out.begin(), out.end(), [](const Mesh& a, const Mesh& b) { return a.t.size() > b.t.size(); });
  return out;
}

}  // namespace rs
