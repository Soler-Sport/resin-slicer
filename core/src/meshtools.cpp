#include "rs/meshtools.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <unordered_map>
#include <utility>

#include "rs/parallel.h"

namespace rs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kNoIndex = std::numeric_limits<uint32_t>::max();
constexpr size_t kTrianglesAlone = 20000;  // fewer triangles than this are not worth starting threads

Mesh welded(const Mesh& m) {
  std::vector<Vec3> soup(m.t.size() * 3);
  parallelFor(m.t.size(), kTrianglesAlone, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      soup[i * 3] = m.v[m.t[i].a];
      soup[i * 3 + 1] = m.v[m.t[i].b];
      soup[i * 3 + 2] = m.v[m.t[i].c];
    }
  });
  return Mesh::fromSoup(soup);
}

struct Dsu {
  std::vector<uint32_t> p;
  explicit Dsu(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0u); }
  uint32_t find(uint32_t x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
  }
  void unite(uint32_t a, uint32_t b) { p[find(a)] = find(b); }
};

struct EdgeUse {
  uint32_t fwd = 0, rev = 0;  // triangles running along it from the lower vertex id, and the other way
  uint32_t tri[2] = {0, 0};   // the first two of them
  uint32_t count() const { return fwd + rev; }
};

// Every edge once, ordered by its vertices.
using EdgeMap = std::vector<std::pair<uint64_t, EdgeUse>>;

EdgeMap edgesOf(const Mesh& m) {
  // all three sides of all triangles, put under the lower vertex of their edge and sorted there by the other one
  // (then the triangle): the edges come out ordered by their key, on all cores and without one big sort
  struct Side {
    uint32_t hi, tri, forward;
    bool operator<(const Side& o) const { return hi != o.hi ? hi < o.hi : tri != o.tri ? tri < o.tri : forward < o.forward; }
  };
  const size_t nv = m.v.size(), nt = m.t.size();
  auto sideOf = [&](size_t i, int k, uint32_t& lo, Side& s) {
    const Tri& t = m.t[i];
    const uint32_t vs[3] = {t.a, t.b, t.c};
    const uint32_t a = vs[k], b = vs[(k + 1) % 3];
    lo = std::min(a, b);
    s = {std::max(a, b), static_cast<uint32_t>(i), a < b ? 1u : 0u};
  };
  std::unique_ptr<std::atomic<uint32_t>[]> fill(new std::atomic<uint32_t>[nv + 1]);
  for (size_t v = 0; v <= nv; ++v) fill[v] = 0;
  parallelFor(nt, kTrianglesAlone, [&](size_t begin, size_t end) {
    uint32_t lo;
    Side s;
    for (size_t i = begin; i < end; ++i)
      for (int k = 0; k < 3; ++k) {
        sideOf(i, k, lo, s);
        fill[lo + 1].fetch_add(1, std::memory_order_relaxed);
      }
  });
  std::vector<uint32_t> start(nv + 1, 0);
  for (size_t v = 0; v < nv; ++v) {
    start[v + 1] = start[v] + fill[v + 1].load(std::memory_order_relaxed);
    fill[v] = start[v];
  }
  std::vector<Side> sides(nt * 3);
  parallelFor(nt, kTrianglesAlone, [&](size_t begin, size_t end) {
    uint32_t lo;
    Side s;
    for (size_t i = begin; i < end; ++i)
      for (int k = 0; k < 3; ++k) {
        sideOf(i, k, lo, s);
        sides[fill[lo].fetch_add(1, std::memory_order_relaxed)] = s;
      }
  });
  // per vertex: sort its sides, then count its edges; then every block writes its edges at its own place
  std::vector<uint32_t> edgesAt(nv + 1, 0);
  parallelFor(nv, 20000, [&](size_t begin, size_t end) {
    for (size_t v = begin; v < end; ++v) {
      std::sort(sides.begin() + start[v], sides.begin() + start[v + 1]);
      uint32_t n = 0;
      for (uint32_t k = start[v]; k < start[v + 1]; ++k) n += (k == start[v] || sides[k].hi != sides[k - 1].hi) ? 1 : 0;
      edgesAt[v + 1] = n;
    }
  });
  for (size_t v = 0; v < nv; ++v) edgesAt[v + 1] += edgesAt[v];
  EdgeMap edges(edgesAt[nv]);
  parallelFor(nv, 20000, [&](size_t begin, size_t end) {
    for (size_t v = begin; v < end; ++v) {
      size_t o = edgesAt[v];
      for (uint32_t k = start[v]; k < start[v + 1]; ++k) {
        const Side& s = sides[k];
        if (k == start[v] || s.hi != sides[k - 1].hi) edges[o++] = {(static_cast<uint64_t>(v) << 32) | s.hi, EdgeUse{}};
        EdgeUse& e = edges[o - 1].second;
        if (e.count() < 2) e.tri[e.count()] = s.tri;
        (s.forward ? e.fwd : e.rev)++;
      }
    }
  });
  return edges;
}

// Closed loops of open edges, each listed in the direction its triangles run along it.
std::vector<std::vector<uint32_t>> boundaryLoops(const EdgeMap& edges) {
  std::unordered_map<uint32_t, std::vector<uint32_t>> out;  // vertex -> where its open edges lead
  for (const auto& [key, e] : edges) {
    if (e.count() != 1) continue;
    const uint32_t lo = static_cast<uint32_t>(key >> 32), hi = static_cast<uint32_t>(key & 0xFFFFFFFFu);
    if (e.fwd) out[lo].push_back(hi);
    else out[hi].push_back(lo);
  }
  std::vector<uint32_t> starts;
  starts.reserve(out.size());
  for (const auto& kv : out) starts.push_back(kv.first);
  std::sort(starts.begin(), starts.end());  // the same mesh always gives the same result

  std::vector<std::vector<uint32_t>> loops;
  std::unordered_map<uint32_t, size_t> onPath;
  for (uint32_t s : starts) {
    while (!out[s].empty()) {
      std::vector<uint32_t> path{s};
      onPath.clear();
      onPath[s] = 0;
      uint32_t cur = s;
      for (;;) {
        std::vector<uint32_t>& next = out[cur];
        if (next.empty()) break;  // the walk has run out of open edges
        const uint32_t to = next.back();
        next.pop_back();
        const auto seen = onPath.find(to);
        if (seen != onPath.end()) {  // a loop closed: take it off the path, the rest may go on
          const size_t from = seen->second;
          std::vector<uint32_t> loop(path.begin() + static_cast<std::ptrdiff_t>(from), path.end());
          for (size_t i = from + 1; i < path.size(); ++i) onPath.erase(path[i]);
          path.resize(from + 1);
          if (loop.size() >= 3) loops.push_back(std::move(loop));
        } else {
          onPath[to] = path.size();
          path.push_back(to);
        }
        cur = to;
      }
    }
  }
  return loops;
}

// Closes a loop whose triangles run along it, so the new ones run the other way. A flat, simple loop is cut into
// ears; anything else gets a fan around a new middle vertex.
void fillLoop(Mesh& m, const std::vector<uint32_t>& loop) {
  Vec3 normal;
  for (size_t i = 0; i < loop.size(); ++i) normal = normal + cross(m.v[loop[i]], m.v[loop[(i + 1) % loop.size()]]);
  const double nl = length(normal);
  std::vector<uint32_t> poly = loop;
  if (nl > 1e-12 && poly.size() <= 4000) {
    normal = normal * (1.0 / nl);
    const Vec3 ref = std::fabs(normal.x) < 0.8 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
    Vec3 u = cross(normal, ref);
    u = u * (1.0 / length(u));
    const Vec3 w = cross(normal, u);
    auto flat = [&](uint32_t id) { return Vec2{dot(m.v[id], u), dot(m.v[id], w)}; };
    auto cross2 = [](const Vec2& a, const Vec2& b, const Vec2& c) {
      return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    while (poly.size() > 3) {
      bool cut = false;
      const size_t n = poly.size();
      for (size_t i = 0; i < n; ++i) {
        const uint32_t ia = poly[(i + n - 1) % n], ib = poly[i], ic = poly[(i + 1) % n];
        const Vec2 a = flat(ia), b = flat(ib), c = flat(ic);
        if (cross2(a, b, c) <= 1e-12) continue;
        bool empty = true;
        for (size_t j = 0; j < n && empty; ++j) {
          const uint32_t id = poly[j];
          if (id == ia || id == ib || id == ic) continue;
          const Vec2 p = flat(id);
          if (cross2(a, b, p) >= 0 && cross2(b, c, p) >= 0 && cross2(c, a, p) >= 0) empty = false;
        }
        if (!empty) continue;
        m.t.push_back({ia, ic, ib});
        poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
        cut = true;
        break;
      }
      if (!cut) break;
    }
  }
  if (poly.size() == 3) {
    m.t.push_back({poly[0], poly[2], poly[1]});
    return;
  }
  Vec3 mid;
  for (uint32_t id : poly) mid = mid + m.v[id];
  mid = mid * (1.0 / static_cast<double>(poly.size()));
  const uint32_t c = static_cast<uint32_t>(m.v.size());
  m.v.push_back(mid);
  for (size_t i = 0; i < poly.size(); ++i) m.t.push_back({poly[(i + 1) % poly.size()], poly[i], c});
}

// Where the vertical line through (x, y) crosses a triangle. Two triangles sharing an edge never both claim, or
// both miss, a line through that edge: the edge is always evaluated in the same vertex order and a tie goes to one
// side of it. sign is +1 when the line enters the solid going up, -1 when it leaves.
bool columnHit(const Vec3& a, const Vec3& b, const Vec3& c, double x, double y, double& z, int& sign) {
  auto side = [&](const Vec3& p, const Vec3& q) {
    const bool swapped = q.x < p.x || (q.x == p.x && q.y < p.y);
    const Vec3& s = swapped ? q : p;
    const Vec3& e = swapped ? p : q;
    const bool left = (e.x - s.x) * (y - s.y) - (e.y - s.y) * (x - s.x) >= 0;
    return swapped ? !left : left;
  };
  const bool s1 = side(a, b), s2 = side(b, c), s3 = side(c, a);
  if (s1 != s2 || s2 != s3) return false;
  const double det = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
  if (det == 0) return false;  // standing on edge in this view
  const double u = ((x - a.x) * (c.y - a.y) - (y - a.y) * (c.x - a.x)) / det;
  const double w = ((b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)) / det;
  z = a.z + u * (b.z - a.z) + w * (c.z - a.z);
  sign = det > 0 ? -1 : 1;
  return true;
}

// Closest point on a triangle (Ericson, Real-Time Collision Detection): the squared distance to it.
double pointTriangle2(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  const Vec3 ab = b - a, ac = c - a, ap = p - a;
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  auto len2 = [](const Vec3& v) { return dot(v, v); };
  if (d1 <= 0 && d2 <= 0) return len2(ap);
  const Vec3 bp = p - b;
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return len2(bp);
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) return len2(ap - ab * (d1 / (d1 - d3)));
  const Vec3 cp = p - c;
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return len2(cp);
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) return len2(ap - ac * (d2 / (d2 - d6)));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return len2(bp - (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6))));
  const double den = 1.0 / (va + vb + vc);
  return len2(ap - ab * (vb * den) - ac * (vc * den));
}

// The connected parts of a mesh: the part (a triangle number) of every triangle.
struct Parts {
  Dsu dsu;
  std::vector<uint32_t> roots;  // one triangle of each part, rising
  std::vector<double> volume;   // of each part, at its root
  std::unordered_map<uint32_t, std::vector<uint32_t>> vertices;  // up to 32 of each part, spread over it
  Parts(const Mesh& m, const EdgeMap& edges) : dsu(m.t.size()), volume(m.t.size(), 0.0) {
    for (const auto& kv : edges)
      if (kv.second.count() >= 2) dsu.unite(kv.second.tri[0], kv.second.tri[1]);
    std::vector<uint32_t> sizes(m.t.size(), 0), seen(m.t.size(), 0);
    for (uint32_t i = 0; i < m.t.size(); ++i) {
      const Tri& t = m.t[i];
      const uint32_t root = dsu.find(i);
      volume[root] += dot(m.v[t.a], cross(m.v[t.b], m.v[t.c])) / 6.0;
      if (sizes[root]++ == 0) roots.push_back(root);
    }
    std::sort(roots.begin(), roots.end());
    for (uint32_t i = 0; i < m.t.size(); ++i) {
      const uint32_t root = dsu.find(i);
      const uint32_t step = std::max(1u, sizes[root] / 32u);
      if (seen[root]++ % step == 0) vertices[root].push_back(m.t[i].a);
    }
  }
};

constexpr int kMostPartsToTest = 256;  // telling what lies inside what walks all triangles for each part

// The winding number of the other parts around a point of a part: not zero means the point is inside one of them.
int windingOfOthers(const Mesh& m, Parts& parts, uint32_t root, const Vec3& p) {
  int wind = 0;
  for (uint32_t i = 0; i < m.t.size(); ++i) {
    if (parts.dsu.find(i) == root) continue;
    const Tri& t = m.t[i];
    double z;
    int sign;
    if (columnHit(m.v[t.a], m.v[t.b], m.v[t.c], p.x, p.y, z, sign) && z > p.z) wind -= sign;
  }
  return wind;
}

// Faces outwards and has all its tested points inside other parts.
bool isExcess(const Mesh& m, Parts& parts, uint32_t root) {
  if (parts.volume[root] <= 0) return false;
  for (uint32_t v : parts.vertices[root])
    if (windingOfOthers(m, parts, root, m.v[v]) == 0) return false;
  return true;
}

// A triangle with its vertices in rising order, and its place in the mesh.
struct SortedTri {
  std::array<uint32_t, 3> ids;
  uint32_t index;
  bool operator<(const SortedTri& o) const { return ids != o.ids ? ids < o.ids : index < o.index; }
};

std::vector<SortedTri> sortedTriangles(const Mesh& m) {
  std::vector<SortedTri> all(m.t.size());
  parallelFor(m.t.size(), kTrianglesAlone, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      const Tri& t = m.t[i];
      all[i].ids = {t.a, t.b, t.c};
      std::sort(all[i].ids.begin(), all[i].ids.end());
      all[i].index = static_cast<uint32_t>(i);
    }
  });
  parallelSort(all, [](const SortedTri& a, const SortedTri& b) { return a < b; });
  return all;
}

// After triangles were only turned round: which way each of them runs along its edges again, the same as
// edgesOf would now give. False when an edge has more than two triangles (only two are kept): then build anew.
bool redirect(EdgeMap& edges, const Mesh& m) {
  std::atomic<bool> ok{true};
  parallelFor(edges.size(), kTrianglesAlone, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      EdgeUse& e = edges[i].second;
      if (e.count() > 2) {
        ok = false;
        return;
      }
      const uint32_t lo = static_cast<uint32_t>(edges[i].first >> 32), hi = static_cast<uint32_t>(edges[i].first & 0xFFFFFFFFu);
      const uint32_t n = e.count();
      e.fwd = e.rev = 0;
      for (uint32_t k = 0; k < n; ++k) {
        const Tri& t = m.t[e.tri[k]];
        const bool along = (t.a == lo && t.b == hi) || (t.b == lo && t.c == hi) || (t.c == lo && t.a == hi);
        (along ? e.fwd : e.rev)++;
      }
    }
  });
  return ok;
}

// The check of a mesh already welded, whose edges are given.
MeshCheck checkWelded(const Mesh& m, const EdgeMap& edges) {
  MeshCheck c;
  c.triangles = static_cast<int>(m.t.size());
  const std::vector<SortedTri> sorted = sortedTriangles(m);
  for (size_t i = 1; i < sorted.size(); ++i) c.duplicates += sorted[i].ids == sorted[i - 1].ids ? 1 : 0;
  Dsu parts(m.t.size());
  for (const auto& kv : edges) {
    const EdgeUse& e = kv.second;
    if (e.count() == 1) ++c.openEdges;
    else if (e.count() > 2) ++c.badEdges;
    else if (e.fwd != 1) ++c.flippedEdges;
    if (e.count() >= 2) parts.unite(e.tri[0], e.tri[1]);
  }
  c.holes = static_cast<int>(boundaryLoops(edges).size());
  for (uint32_t i = 0; i < m.t.size(); ++i) c.shells += parts.find(i) == i ? 1 : 0;
  if (c.shells > 1 && c.shells <= kMostPartsToTest) {
    Parts info(m, edges);
    for (uint32_t root : info.roots) c.excessShells += isExcess(m, info, root) ? 1 : 0;
  }
  return c;
}

}  // namespace

MeshCheck checkMesh(const Mesh& input) {
  const Mesh m = welded(input);
  return checkWelded(m, edgesOf(m));
}

Mesh repairMesh(const Mesh& input, RepairReport* report, const RepairOptions& o) {
  RepairReport rep;
  Mesh m = welded(input);  // welded once: the check before works on the same mesh
  // The edges are built again only when triangles came or went; turning triangles round only changes the way
  // they run along them.
  EdgeMap edges = edgesOf(m);
  bool edgesValid = true;
  auto currentEdges = [&]() -> const EdgeMap& {
    if (!edgesValid) edges = edgesOf(m);
    edgesValid = true;
    return edges;
  };
  rep.before = checkWelded(m, edges);

  // repeated triangles: one is enough, and a pair facing each other is a skin without any thickness
  auto removeDuplicates = [&] {
    const std::vector<SortedTri> sorted = sortedTriangles(m);
    std::vector<char> keep(m.t.size(), 0);
    for (size_t g = 0; g < sorted.size();) {
      int even = 0, odd = 0;  // the two ways round
      uint32_t firstEven = 0, firstOdd = 0;
      size_t e = g;
      for (; e < sorted.size() && sorted[e].ids == sorted[g].ids; ++e) {
        const Tri& t = m.t[sorted[e].index];
        const std::array<uint32_t, 3>& k = sorted[e].ids;
        // the vertex after the lowest id tells which way round it runs
        const uint32_t second = t.a == k[0] ? t.b : t.b == k[0] ? t.c : t.a;
        if (second == k[1]) {
          if (even++ == 0) firstEven = sorted[e].index;
        } else if (odd++ == 0) {
          firstOdd = sorted[e].index;
        }
      }
      if (even > odd) keep[firstEven] = 1;
      else if (odd > even) keep[firstOdd] = 1;
      g = e;
    }
    std::vector<Tri> kept;
    kept.reserve(m.t.size());
    for (uint32_t i = 0; i < m.t.size(); ++i)
      if (keep[i]) kept.push_back(m.t[i]);
    const int removed = static_cast<int>(m.t.size() - kept.size());
    rep.duplicatesRemoved += removed;
    if (removed > 0) edgesValid = false;
    m.t = std::move(kept);
  };
  removeDuplicates();

  // the cracks: every vertex of an open edge is welded onto the lowest of the open-edge vertices within `stitch`
  // of it (chains of them merge); triangles that lose an edge so go, and so do the repeats stitching made
  if (o.stitch > 0) {
    std::vector<uint32_t> loose;
    for (const auto& [key, e] : currentEdges())
      if (e.count() == 1) {
        loose.push_back(static_cast<uint32_t>(key >> 32));
        loose.push_back(static_cast<uint32_t>(key & 0xFFFFFFFFu));
      }
    std::sort(loose.begin(), loose.end());
    loose.erase(std::unique(loose.begin(), loose.end()), loose.end());
    // the open-edge vertices by the cube of side `stitch` they lie in
    const double cell = o.stitch;
    auto keyOf = [cell](const Vec3& p, int dx, int dy, int dz) {
      const auto c = [cell](double x, int d) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(x / cell)) + d + (1 << 20)) & 0x1FFFFF; };
      return (c(p.x, dx) << 42) | (c(p.y, dy) << 21) | c(p.z, dz);
    };
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
    for (uint32_t v : loose) cells[keyOf(m.v[v], 0, 0, 0)].push_back(v);
    Dsu groups(m.v.size());
    const double reach2 = o.stitch * o.stitch;
    for (uint32_t v : loose)
      for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dz = -1; dz <= 1; ++dz) {
            const auto it = cells.find(keyOf(m.v[v], dx, dy, dz));
            if (it == cells.end()) continue;
            for (uint32_t w : it->second) {
              if (w <= v) continue;
              const Vec3 d = m.v[w] - m.v[v];
              if (dot(d, d) <= reach2 && groups.find(v) != groups.find(w)) {
                // the lower id stays: the result does not depend on the order of the cells
                const uint32_t a = groups.find(v), b = groups.find(w);
                groups.p[std::max(a, b)] = std::min(a, b);
              }
            }
          }
    int moved = 0;
    for (uint32_t v : loose) moved += groups.find(v) != v ? 1 : 0;
    if (moved > 0) {
      std::vector<Tri> kept;
      kept.reserve(m.t.size());
      for (Tri t : m.t) {
        t = {groups.find(t.a), groups.find(t.b), groups.find(t.c)};
        if (t.a != t.b && t.b != t.c && t.c != t.a) kept.push_back(t);
      }
      m.t = std::move(kept);
      rep.verticesStitched = moved;
      edgesValid = false;
      removeDuplicates();
    }
  }

  const bool orient = o.orient || o.closeHoles;

  // every part faces one way: a neighbour must run along the shared edge in the other direction
  if (orient) {
    currentEdges();
    std::vector<std::array<uint32_t, 3>> next(m.t.size(), {kNoIndex, kNoIndex, kNoIndex});
    auto link = [&next](uint32_t from, uint32_t to) {
      for (uint32_t& n : next[from])
        if (n == kNoIndex) {
          n = to;
          return;
        }
    };
    for (const auto& kv : edges)
      if (kv.second.count() == 2) {
        link(kv.second.tri[0], kv.second.tri[1]);
        link(kv.second.tri[1], kv.second.tri[0]);
      }
    auto runsAlong = [](const Tri& t, uint32_t a, uint32_t b) {
      return (t.a == a && t.b == b) || (t.b == a && t.c == b) || (t.c == a && t.a == b);
    };
    auto sharedEdge = [](const Tri& p, const Tri& q, uint32_t& a, uint32_t& b) {
      const uint32_t vs[3] = {p.a, p.b, p.c};
      for (int k = 0; k < 3; ++k) {
        const uint32_t x = vs[k], y = vs[(k + 1) % 3];
        if ((q.a == x || q.b == x || q.c == x) && (q.a == y || q.b == y || q.c == y)) {
          a = x;
          b = y;
          return true;
        }
      }
      return false;
    };
    std::vector<char> visited(m.t.size(), 0);
    std::vector<uint32_t> stack;
    bool anyFlipped = false;
    for (uint32_t s = 0; s < m.t.size(); ++s) {
      if (visited[s]) continue;
      visited[s] = 1;
      stack.assign(1, s);
      int flipped = 0, partSize = 0;
      while (!stack.empty()) {
        const uint32_t cur = stack.back();
        stack.pop_back();
        ++partSize;
        for (uint32_t other : next[cur]) {
          if (other == kNoIndex || visited[other]) continue;
          visited[other] = 1;
          uint32_t a = 0, b = 0;
          if (sharedEdge(m.t[cur], m.t[other], a, b) && runsAlong(m.t[other], a, b)) {
            std::swap(m.t[other].b, m.t[other].c);
            ++flipped;
          }
          stack.push_back(other);
        }
      }
      // when most of a part had to turn, the seed was the odd one out
      rep.facesFlipped += std::min(flipped, partSize - flipped);
      anyFlipped = anyFlipped || flipped > 0;
    }
    if (anyFlipped) edgesValid = redirect(edges, m);
  }

  // close the holes
  if (o.closeHoles) {
    for (const std::vector<uint32_t>& loop : boundaryLoops(currentEdges())) {
      fillLoop(m, loop);
      ++rep.holesFilled;
    }
    if (rep.holesFilled > 0) edgesValid = false;
  }

  // a part inside out as a whole is turned, unless it lies inside another part: that is a cavity
  if (orient) {
    Parts parts(m, currentEdges());
    int asked = 0;
    for (uint32_t root : parts.roots) {
      if (parts.volume[root] >= 0 || ++asked > kMostPartsToTest) continue;
      const Tri& seed = m.t[root];
      if (windingOfOthers(m, parts, root, (m.v[seed.a] + m.v[seed.b] + m.v[seed.c]) * (1.0 / 3.0)) != 0) continue;
      for (uint32_t i = 0; i < m.t.size(); ++i)
        if (parts.dsu.find(i) == root) std::swap(m.t[i].b, m.t[i].c);
      ++rep.shellsTurned;
    }
    if (rep.shellsTurned > 0) edgesValid = redirect(edges, m);
  }

  // the dust: parts so small that they cannot be anything the model is meant to have
  if (o.minPartSize > 0) {
    Parts parts(m, currentEdges());
    if (parts.roots.size() > 1) {
      std::unordered_map<uint32_t, Box> boxes;
      for (uint32_t i = 0; i < m.t.size(); ++i) {
        Box& b = boxes[parts.dsu.find(i)];
        b.add(m.v[m.t[i].a]);
        b.add(m.v[m.t[i].b]);
        b.add(m.v[m.t[i].c]);
      }
      // the largest part stays, however small: a whole model is never dust
      uint32_t largest = parts.roots.front();
      for (uint32_t root : parts.roots)
        if (length(boxes[root].size()) > length(boxes[largest].size())) largest = root;
      std::vector<char> drop(m.t.size(), 0);
      for (uint32_t root : parts.roots)
        if (root != largest && length(boxes[root].size()) < o.minPartSize) {
          drop[root] = 1;
          ++rep.partsRemoved;
        }
      if (rep.partsRemoved > 0) {
        std::vector<Tri> kept;
        kept.reserve(m.t.size());
        for (uint32_t i = 0; i < m.t.size(); ++i)
          if (!drop[parts.dsu.find(i)]) kept.push_back(m.t[i]);
        // only the vertices still used, in their order
        std::vector<uint32_t> remap(m.v.size(), kNoIndex);
        std::vector<Vec3> used;
        for (Tri& t : kept)
          for (uint32_t* idx : {&t.a, &t.b, &t.c}) {
            if (remap[*idx] == kNoIndex) {
              remap[*idx] = static_cast<uint32_t>(used.size());
              used.push_back(m.v[*idx]);
            }
            *idx = remap[*idx];
          }
        m.v = std::move(used);
        m.t = std::move(kept);
        edgesValid = false;
      }
    }
  }

  // what lies wholly inside another part goes, and with it the vertices only it used
  if (o.removeExcess) {
    Parts parts(m, currentEdges());
    if (parts.roots.size() > 1 && parts.roots.size() <= static_cast<size_t>(kMostPartsToTest)) {
      std::vector<char> drop(m.t.size(), 0);
      for (uint32_t root : parts.roots) {
        drop[root] = isExcess(m, parts, root);
        rep.shellsRemoved += drop[root] ? 1 : 0;
      }
      if (rep.shellsRemoved > 0) {
        Mesh kept;
        std::vector<uint32_t> remap(m.v.size(), kNoIndex);
        for (uint32_t i = 0; i < m.t.size(); ++i) {
          if (drop[parts.dsu.find(i)]) continue;
          Tri r = m.t[i];
          for (uint32_t* idx : {&r.a, &r.b, &r.c}) {
            if (remap[*idx] == kNoIndex) {
              remap[*idx] = static_cast<uint32_t>(kept.v.size());
              kept.v.push_back(m.v[*idx]);
            }
            *idx = remap[*idx];
          }
          kept.t.push_back(r);
        }
        m = std::move(kept);
        edgesValid = false;
      }
    }
  }

  rep.after = checkWelded(m, currentEdges());  // m is still welded: the check is of the mesh handed back, not a new weld of it
  if (report) *report = rep;
  return m;
}

namespace {

// The lattice of an infill: how deep a point lies in its rods (negative: how far out of them), in mm. It repeats
// every `cell` across and every `cellZ` up from `origin`, the middle of the model, so that it sits the same way in
// the model wherever that is. `post` and `brace` are the radii of the upright posts and of the other rods.
struct Lattice {
  InfillKind kind = InfillKind::None;
  double cell = 8, cellZ = 8, post = 0.6, brace = 0.6;
  Vec3 origin;
  double depth(const Vec3& p) const {
    auto fold = [](double v, double period) { return std::fabs(v - period * std::round(v / period)); };
    const double L = cell, Lz = cellZ;
    const double x = p.x - origin.x, y = p.y - origin.y, z = p.z - origin.z;
    const double fx = fold(x, L), fy = fold(y, L);
    const double posts = post - std::hypot(fx, fy);  // the upright posts
    double d = kFarOut;
    if (kind == InfillKind::Cubic) {
      const double fz = fold(z, Lz);
      d = std::min(std::hypot(fy, fz), std::hypot(fz, fx));
    } else if (kind == InfillKind::Braced) {
      // the braces: in the upright planes through the posts, both ways, from every node (a post at a level, every
      // `cell` across and `cellZ` up) to the next one up on the neighbouring post; the lowest point of each is on a
      // post, so no layer of them starts in the air. The lines s*Lz - z*L = k*L*Lz, s along the plane, measured
      // across: by the length of (L, Lz).
      const double period = L * Lz, across = std::hypot(L, Lz);
      auto line = [&](double u) { return fold(u, period) / across; };
      d = std::min({std::hypot(fy, line(x * Lz - z * L)), std::hypot(fy, line(x * Lz + z * L)),
                    std::hypot(fx, line(y * Lz - z * L)), std::hypot(fx, line(y * Lz + z * L))});
    }
    return std::max(posts, brace - d);
  }
  static constexpr double kFarOut = 1e30;
};

struct PresetRods {
  double cell, cellZ, post, brace;
};
// light: few thin rods; medium: as the infill always was; strong: dense and thick
constexpr PresetRods kPresets[3] = {{10, 10, 1.0, 0.8}, {8, 8, 1.2, 1.2}, {6, 6, 1.6, 1.4}};

// The surface where `field` crosses zero over a grid of nx * ny * nz points `h` apart from `org` (x fastest, then
// y, then z), facing the side where it is positive. `progress` gets 0 to 100 over the layers. Empty on cancel.
template <class Cancelled, class Progress>
Mesh isoSurface(const std::vector<float>& field, int nx, int ny, int nz, const Vec3& org, double h, int workers,
                const Cancelled& cancelled, const Progress& progress) {
  const size_t row = static_cast<size_t>(nx), plane = row * static_cast<size_t>(ny);
  const size_t total = plane * static_cast<size_t>(nz);
  auto at = [row, plane](int i, int j, int k) {
    return static_cast<size_t>(i) + row * static_cast<size_t>(j) + plane * static_cast<size_t>(k);
  };
  auto point = [&](int i, int j, int k) { return Vec3{org.x + i * h, org.y + j * h, org.z + k * h}; };

  // marching tetrahedra: six per cell, around its main diagonal. Neighbouring cells split their common face the
  // same way, so the surface closes without any table of cases. A vertex is named by the grid edge it lies on: each
  // grid layer is worked out on its own, and the names join them afterwards.
  static const int kTets[6][4] = {{0, 1, 3, 7}, {0, 3, 2, 7}, {0, 2, 6, 7}, {0, 6, 4, 7}, {0, 4, 5, 7}, {0, 5, 1, 7}};
  struct NamedVertex {
    uint64_t name;
    Vec3 p;
  };
  struct NamedTri {
    uint64_t a, b, c;
  };
  struct LayerSurface {
    std::vector<NamedVertex> vertices;
    std::vector<NamedTri> tris;
  };
  std::vector<LayerSurface> surface(static_cast<size_t>(std::max(0, nz - 1)));
  std::atomic<int> layersDone{0};
  parallelFor(surface.size(), workers > 1 ? 4 : surface.size() + 1, [&](size_t layerBegin, size_t layerEnd) {
    for (size_t layer = layerBegin; layer < layerEnd; ++layer) {
      if (cancelled()) return;
      const int k = static_cast<int>(layer);
      LayerSurface& out = surface[layer];
      for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
          size_t ids[8];
          float f[8];
          int pos = 0;
          for (int c = 0; c < 8; ++c) {
            ids[c] = at(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1));
            f[c] = field[ids[c]];
            pos += f[c] > 0 ? 1 : 0;
          }
          if (pos == 0 || pos == 8) continue;
          Vec3 pts[8];
          for (int c = 0; c < 8; ++c) pts[c] = point(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1));
          auto vertex = [&](int a, int b) {
            // always from the lower corner, so that the cell on the other side computes the same numbers
            const int from = ids[a] < ids[b] ? a : b, to = from == a ? b : a;
            const uint64_t name = static_cast<uint64_t>(ids[from]) * static_cast<uint64_t>(total) + ids[to];
            const double s = f[from] / static_cast<double>(f[from] - f[to]);
            out.vertices.push_back({name, pts[from] + (pts[to] - pts[from]) * s});
            return name;
          };
          for (const auto& tet : kTets) {
            int in[4], outside[4], ni = 0, no = 0;
            for (int c : tet) {
              if (f[c] > 0) in[ni++] = c;
              else outside[no++] = c;
            }
            if (ni == 0 || no == 0) continue;
            // the side the surface must face: the positive one. The direction comes from the midpoints of the
            // edges, which never collapse the way the crossings can.
            Vec3 ci, co;
            for (int q = 0; q < ni; ++q) ci = ci + pts[in[q]];
            for (int q = 0; q < no; ++q) co = co + pts[outside[q]];
            const Vec3 towards = ci * (1.0 / ni) - co * (1.0 / no);
            using Ends = std::pair<int, int>;
            auto mid = [&](const Ends& e) { return (pts[e.first] + pts[e.second]) * 0.5; };
            auto emit = [&](Ends e0, Ends e1, Ends e2) {
              if (dot(cross(mid(e1) - mid(e0), mid(e2) - mid(e0)), towards) < 0) std::swap(e1, e2);
              const uint64_t v0 = vertex(e0.first, e0.second), v1 = vertex(e1.first, e1.second), v2 = vertex(e2.first, e2.second);
              out.tris.push_back({v0, v1, v2});
            };
            if (ni == 1) {
              emit({in[0], outside[0]}, {in[0], outside[1]}, {in[0], outside[2]});
            } else if (ni == 3) {
              emit({outside[0], in[0]}, {outside[0], in[1]}, {outside[0], in[2]});
            } else {
              emit({in[0], outside[0]}, {in[0], outside[1]}, {in[1], outside[1]});
              emit({in[0], outside[0]}, {in[1], outside[1]}, {in[1], outside[0]});
            }
          }
        }
      progress(100 * ++layersDone / std::max(1, nz - 1));
    }
  });
  if (cancelled()) return {};

  // one vertex per name, in the order of the names: the mesh does not depend on the number of threads
  Mesh shell;
  {
    size_t namedCount = 0, triCount = 0;
    for (const LayerSurface& s : surface) {
      namedCount += s.vertices.size();
      triCount += s.tris.size();
    }
    std::vector<NamedVertex> named;
    named.reserve(namedCount);
    std::vector<NamedTri> tris;
    tris.reserve(triCount);
    for (LayerSurface& s : surface) {
      named.insert(named.end(), s.vertices.begin(), s.vertices.end());
      tris.insert(tris.end(), s.tris.begin(), s.tris.end());
      s = LayerSurface{};
    }
    parallelSort(named, [](const NamedVertex& a, const NamedVertex& b) { return a.name < b.name; });
    named.erase(std::unique(named.begin(), named.end(), [](const NamedVertex& a, const NamedVertex& b) { return a.name == b.name; }),
                named.end());
    shell.v.resize(named.size());
    for (size_t i = 0; i < named.size(); ++i) shell.v[i] = named[i].p;
    shell.t.resize(tris.size());
    auto indexOf = [&named](uint64_t name) {
      return static_cast<uint32_t>(std::lower_bound(named.begin(), named.end(), name, [](const NamedVertex& v, uint64_t n) { return v.name < n; }) -
                                   named.begin());
    };
    parallelFor(tris.size(), kTrianglesAlone, [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; ++i) shell.t[i] = {indexOf(tris[i].a), indexOf(tris[i].b), indexOf(tris[i].c)};
    });
  }
  return shell;
}

}  // namespace

void applyInfillPreset(HollowOptions& o, InfillPreset preset) {
  const int i = static_cast<int>(preset);
  if (i < 0 || i > 2) return;
  o.infillCell = kPresets[i].cell;
  o.infillCellZ = kPresets[i].cellZ;
  o.infillThickness = kPresets[i].post;
  o.infillBraceThickness = kPresets[i].brace;
}

InfillPreset infillPresetOf(const HollowOptions& o) {
  auto same = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
  const double cellZ = o.infillCellZ > 0 ? o.infillCellZ : o.infillCell;
  const double brace = o.infillBraceThickness > 0 ? o.infillBraceThickness : o.infillThickness;
  for (int i = 0; i < 3; ++i)
    if (same(o.infillCell, kPresets[i].cell) && same(cellZ, kPresets[i].cellZ) &&
        same(o.infillThickness, kPresets[i].post) && same(brace, kPresets[i].brace))
      return static_cast<InfillPreset>(i);
  return InfillPreset::Custom;
}

Mesh hollowShell(const Mesh& solid, const HollowOptions& o, HollowReport* report, HollowControl* ctl) {
  if (solid.empty() || o.wall <= 0) return {};
  auto cancelled = [ctl] { return ctl && ctl->cancel; };
  auto progress = [ctl](int pct) {
    if (ctl) ctl->percent = pct;
  };

  // the grid: two free cells around the model; the small shift keeps its points off flat, axis-parallel faces
  const Box box = solid.bounds();
  const Vec3 sz = box.size();
  double h = o.voxel > 0 ? o.voxel : o.wall / 3.0;
  // the rods of an infill want three cells across them
  Lattice lattice;
  if (o.infill != InfillKind::None && o.infillCell > 0 && o.infillThickness > 0) {
    lattice.kind = o.infill;
    lattice.cell = o.infillCell;
    lattice.cellZ = o.infillCellZ > 0 ? o.infillCellZ : o.infillCell;
    // braces lower than 45 degrees would hang in the air
    if (lattice.kind == InfillKind::Braced) lattice.cellZ = std::max(lattice.cellZ, lattice.cell);
    lattice.post = std::min(o.infillThickness, 0.45 * lattice.cell) / 2;
    const double brace = o.infillBraceThickness > 0 ? o.infillBraceThickness : o.infillThickness;
    lattice.brace = lattice.kind == InfillKind::Posts
                        ? lattice.post
                        : std::min(brace, 0.45 * std::min(lattice.cell, lattice.cellZ)) / 2;
    lattice.origin = box.mn + sz * 0.5;
    h = std::min(h, std::min(lattice.post, lattice.brace) * 2 / 3);
  }
  const bool withLattice = lattice.kind != InfillKind::None;
  const double cells = (sz.x / h + 5) * (sz.y / h + 5) * (sz.z / h + 5);
  if (cells > static_cast<double>(o.maxCells)) h *= std::cbrt(cells / static_cast<double>(o.maxCells)) * 1.02;
  // on a grid made coarser for the size, thin rods would come apart into bits floating in the cavity
  if (withLattice) {
    lattice.post = std::max(lattice.post, 1.25 * h);
    lattice.brace = std::max(lattice.brace, 1.25 * h);
  }
  const int nx = static_cast<int>(std::ceil(sz.x / h)) + 5, ny = static_cast<int>(std::ceil(sz.y / h)) + 5,
            nz = static_cast<int>(std::ceil(sz.z / h)) + 5;
  const Vec3 org{box.mn.x - 2 * h + 0.137 * h, box.mn.y - 2 * h + 0.211 * h, box.mn.z - 2 * h + 0.173 * h};
  const size_t row = static_cast<size_t>(nx), plane = row * static_cast<size_t>(ny);
  const size_t total = plane * static_cast<size_t>(nz);
  auto at = [row, plane](int i, int j, int k) {
    return static_cast<size_t>(i) + row * static_cast<size_t>(j) + plane * static_cast<size_t>(k);
  };
  auto point = [&](int i, int j, int k) { return Vec3{org.x + i * h, org.y + j * h, org.z + k * h}; };

  // Every worker owns a band of rows of the grid and writes only there, so they never need to wait for each other.
  const int workers = total < 200000 ? 1 : std::clamp(maxThreads(), 1, std::max(1, ny / 2));
  auto firstRow = [ny, workers](int w) { return static_cast<int>(static_cast<long long>(ny) * w / workers); };
  std::vector<int> ownerOfRow(static_cast<size_t>(ny));
  for (int w = 0; w < workers; ++w)
    for (int j = firstRow(w); j < firstRow(w + 1); ++j) ownerOfRow[static_cast<size_t>(j)] = w;
  auto ownerOf = [&](size_t id) { return ownerOfRow[(id % plane) / row]; };

  // inside: walk up every grid column, counting the surfaces crossed
  std::vector<int16_t> inside(total, 0);
  runWorkers(workers, [&](int w) {
    const int ja = firstRow(w), jb = firstRow(w + 1);
    for (size_t ti = 0; ti < solid.t.size(); ++ti) {
      if ((ti & 0xFFF) == 0) {
        if (cancelled()) return;
        if (w == 0) progress(static_cast<int>(20.0 * static_cast<double>(ti) / static_cast<double>(solid.t.size())));
      }
      const Tri& t = solid.t[ti];
      const Vec3 &a = solid.v[t.a], &b = solid.v[t.b], &c = solid.v[t.c];
      const int j0 = std::max(ja, static_cast<int>(std::floor((std::min({a.y, b.y, c.y}) - org.y) / h)));
      const int j1 = std::min(jb - 1, static_cast<int>(std::ceil((std::max({a.y, b.y, c.y}) - org.y) / h)));
      if (j0 > j1) continue;
      const int i0 = std::max(0, static_cast<int>(std::floor((std::min({a.x, b.x, c.x}) - org.x) / h)));
      const int i1 = std::min(nx - 1, static_cast<int>(std::ceil((std::max({a.x, b.x, c.x}) - org.x) / h)));
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          double z;
          int sign;
          const Vec3 p = point(i, j, 0);
          if (!columnHit(a, b, c, p.x, p.y, z, sign)) continue;
          const int k = std::max(0, static_cast<int>(std::ceil((z - org.z) / h)));
          if (k < nz) inside[at(i, j, k)] = static_cast<int16_t>(inside[at(i, j, k)] + sign);
        }
    }
    for (int j = ja; j < jb; ++j)
      for (int i = 0; i < nx; ++i) {
        int sum = 0;
        for (int k = 0; k < nz; ++k) {
          sum += inside[at(i, j, k)];
          inside[at(i, j, k)] = sum != 0 ? 1 : 0;
        }
      }
  });
  if (cancelled()) return {};

  // the exact distance to the surface, up to just past the wall: the grid points next to the surface get it from
  // the triangles there, then every point passes its nearest triangle on to its neighbours
  const float kFar = std::numeric_limits<float>::max();
  std::vector<float> dist(total, kFar);
  std::vector<uint32_t> nearest(total, kNoIndex);
  std::vector<std::vector<uint32_t>> fronts(static_cast<size_t>(workers)), nextFronts(static_cast<size_t>(workers));
  const double limit = o.wall + 1.5 * h;
  auto distTo = [&](size_t id, uint32_t ti) {
    const int k = static_cast<int>(id / plane);
    const size_t rest = id - static_cast<size_t>(k) * plane;
    const Vec3 p = point(static_cast<int>(rest % row), static_cast<int>(rest / row), k);
    const Tri& t = solid.t[ti];
    return std::sqrt(pointTriangle2(p, solid.v[t.a], solid.v[t.b], solid.v[t.c]));
  };
  const int dims[3] = {nx, ny, nz};
  const double origin[3] = {org.x, org.y, org.z};
  runWorkers(workers, [&](int worker) {
    const int ja = firstRow(worker), jb = firstRow(worker + 1);
    std::vector<uint32_t>& front = fronts[static_cast<size_t>(worker)];
    for (uint32_t ti = 0; ti < solid.t.size(); ++ti) {
      if ((ti & 0xFFF) == 0) {
        if (cancelled()) return;
        if (worker == 0) progress(20 + static_cast<int>(30.0 * ti / static_cast<double>(solid.t.size())));
      }
      const Tri& t = solid.t[ti];
      const Vec3 &a = solid.v[t.a], &b = solid.v[t.b], &c = solid.v[t.c];
      const double pa[3] = {a.x, a.y, a.z}, pb[3] = {b.x, b.y, b.z}, pc[3] = {c.x, c.y, c.z};
      // only the grid points within 2h of the triangle along each axis: anything further is skipped below anyway
      auto lowCell = [&](int ax) {
        return std::max(0, static_cast<int>(std::ceil((std::min({pa[ax], pb[ax], pc[ax]}) - origin[ax]) / h - 2 - 1e-6)));
      };
      auto highCell = [&](int ax) {
        return std::min(dims[ax] - 1, static_cast<int>(std::floor((std::max({pa[ax], pb[ax], pc[ax]}) - origin[ax]) / h + 2 + 1e-6)));
      };
      if (highCell(1) < ja || lowCell(1) >= jb) continue;  // none of its grid points are in this band
      const Vec3 n = cross(b - a, c - a);
      if (length(n) <= 0) continue;
      // walk the two axes the triangle spreads over most; along the third it stays within a few cells of its plane
      const double anx = std::fabs(n.x), any = std::fabs(n.y), anz = std::fabs(n.z);
      const int axis = anx >= any && anx >= anz ? 0 : any >= anz ? 1 : 2;
      const int ua = axis == 0 ? 1 : 0, va = axis == 2 ? 1 : 2;
      const double nv[3] = {n.x, n.y, n.z};
      const int u0 = lowCell(ua), u1 = highCell(ua), v0 = lowCell(va), v1 = highCell(va), w0 = lowCell(axis), w1 = highCell(axis);
      for (int v = v0; v <= v1; ++v)
        for (int u = u0; u <= u1; ++u) {
          const double pu = origin[ua] + u * h, pv = origin[va] + v * h;
          const double wc = pa[axis] - (nv[ua] * (pu - pa[ua]) + nv[va] * (pv - pa[va])) / nv[axis];
          const int cw = static_cast<int>(std::lround((wc - origin[axis]) / h));
          for (int w = std::max(w0, cw - 3); w <= std::min(w1, cw + 3); ++w) {
            int ijk[3];
            ijk[ua] = u;
            ijk[va] = v;
            ijk[axis] = w;
            if (ijk[1] < ja || ijk[1] >= jb) continue;
            const size_t id = at(ijk[0], ijk[1], ijk[2]);
            if (!inside[id]) continue;
            const double d = distTo(id, ti);
            const float stored = static_cast<float>(d);
            if (d > 2.0 * h || stored >= dist[id]) continue;
            if (nearest[id] == kNoIndex) front.push_back(static_cast<uint32_t>(id));
            dist[id] = stored;
            nearest[id] = ti;
          }
        }
    }
  });
  if (cancelled()) return {};
  // One step of the walk per round, in two halves whatever the number of workers: every point of the fronts offers
  // its triangle to its neighbours (each offer goes to the owner of the neighbour's band), and only when all have
  // made their offers are they taken. A round then works from what the last one left, and its outcome does not
  // depend on how the grid is split between the workers.
  struct Offer {
    uint32_t to, tri;
  };
  std::vector<std::vector<std::vector<Offer>>> outbox(static_cast<size_t>(workers),
                                                      std::vector<std::vector<Offer>>(static_cast<size_t>(workers)));
  const std::ptrdiff_t steps[6] = {1, -1, static_cast<std::ptrdiff_t>(row), -static_cast<std::ptrdiff_t>(row),
                                   static_cast<std::ptrdiff_t>(plane), -static_cast<std::ptrdiff_t>(plane)};
  auto take = [&](int worker, size_t to, uint32_t ti) {
    if (nearest[to] == ti) return;
    const double d = distTo(to, ti);
    // compared as stored: otherwise two triangles at the same distance could take a point from each other for ever;
    // between two as near, the lower triangle wins, whichever offer comes first
    const float stored = static_cast<float>(d);
    if (stored > dist[to] || (stored == dist[to] && ti >= nearest[to]) || d > limit) return;
    dist[to] = stored;
    nearest[to] = ti;
    nextFronts[static_cast<size_t>(worker)].push_back(static_cast<uint32_t>(to));
  };
  auto anyFront = [&fronts] {
    return std::any_of(fronts.begin(), fronts.end(), [](const std::vector<uint32_t>& f) { return !f.empty(); });
  };
  int rounds = 0;
  while (anyFront()) {
    if (cancelled()) return {};
    progress(std::min(70, 50 + ++rounds));
    runWorkers(workers, [&](int w) {
      nextFronts[static_cast<size_t>(w)].clear();
      for (uint32_t id : fronts[static_cast<size_t>(w)]) {
        const uint32_t ti = nearest[id];
        for (std::ptrdiff_t st : steps) {
          const size_t to = static_cast<size_t>(static_cast<std::ptrdiff_t>(id) + st);
          if (to >= total || !inside[to]) continue;  // the free cells around stop every walk
          outbox[static_cast<size_t>(w)][static_cast<size_t>(ownerOf(to))].push_back({static_cast<uint32_t>(to), ti});
        }
      }
    });
    runWorkers(workers, [&](int w) {
      for (int from = 0; from < workers; ++from) {
        std::vector<Offer>& box = outbox[static_cast<size_t>(from)][static_cast<size_t>(w)];
        for (const Offer& offer : box) take(w, offer.to, offer.tri);
        box.clear();
      }
    });
    fronts.swap(nextFronts);
  }
  std::vector<uint32_t>().swap(nearest);

  // The field the surface follows, kept in `dist` from here on. The wall ends where the distance equals its
  // thickness: positive inside the cavity. An infill takes its rods out of the cavity, and `inside` is 2 where it
  // did. Never exactly zero, so that every crossing lies strictly inside its edge.
  auto pointAt = [&](size_t id) {
    const int k = static_cast<int>(id / plane);
    const size_t rest = id - static_cast<size_t>(k) * plane;
    return point(static_cast<int>(rest % row), static_cast<int>(rest / row), k);
  };
  parallelFor(total, size_t{1} << 16, [&](size_t begin, size_t end) {
    const float eps = static_cast<float>(1e-4 * h);
    for (size_t id = begin; id < end; ++id) {
      if (!inside[id]) {
        dist[id] = static_cast<float>(-o.wall);
        continue;
      }
      float f = dist[id] == kFar ? static_cast<float>(limit - o.wall) : static_cast<float>(dist[id] - o.wall);
      if (std::fabs(f) < eps) f = eps;
      if (withLattice && f > 0) {
        const float g = static_cast<float>(-lattice.depth(pointAt(id)));
        if (g < f) f = std::fabs(g) < eps ? eps : g;
        if (f < 0) inside[id] = 2;
      }
      dist[id] = f;
    }
  });
  if (cancelled()) return {};

  // Where a cavity narrows, the rods may cut a bit of it off from the rest. The resin would stay there, so such a
  // bit is made solid: every cavity keeps one open space, its largest, and drains as it did without the infill.
  int pockets = 0;
  if (withLattice) {
    std::vector<uint8_t> seen(total, 0);  // 1: of a cavity, looked at; 2: of an open space, looked at; 4: made solid
    auto cavity = [&](size_t id) { return dist[id] > 0 || inside[id] == 2; };
    auto open = [&](size_t id) { return dist[id] > 0; };
    struct Piece {
      size_t seed, size;
    };
    std::vector<Piece> pieces;
    std::vector<size_t> outer, inner;
    for (size_t s = 0; s < total; ++s) {
      if ((seen[s] & 1) || !cavity(s)) continue;
      if (cancelled()) return {};
      pieces.clear();
      seen[s] |= 1;
      outer.assign(1, s);
      while (!outer.empty()) {
        const size_t id = outer.back();
        outer.pop_back();
        if (open(id) && !(seen[id] & 2)) {
          size_t size = 0;
          seen[id] |= 2;
          inner.assign(1, id);
          while (!inner.empty()) {
            const size_t q = inner.back();
            inner.pop_back();
            ++size;
            for (std::ptrdiff_t st : steps) {
              const size_t to = static_cast<size_t>(static_cast<std::ptrdiff_t>(q) + st);
              if (to < total && !(seen[to] & 2) && open(to)) {
                seen[to] |= 2;
                inner.push_back(to);
              }
            }
          }
          pieces.push_back({id, size});
        }
        for (std::ptrdiff_t st : steps) {
          const size_t to = static_cast<size_t>(static_cast<std::ptrdiff_t>(id) + st);
          if (to < total && !(seen[to] & 1) && cavity(to)) {
            seen[to] |= 1;
            outer.push_back(to);
          }
        }
      }
      if (pieces.size() < 2) continue;
      size_t keep = 0;
      for (size_t pi = 1; pi < pieces.size(); ++pi)
        if (pieces[pi].size > pieces[keep].size) keep = pi;
      for (size_t pi = 0; pi < pieces.size(); ++pi) {
        if (pi == keep) continue;
        pockets += pieces[pi].size >= 8 ? 1 : 0;  // a few points only would be dropped as a tiny pocket anyway
        seen[pieces[pi].seed] |= 4;
        inner.assign(1, pieces[pi].seed);
        while (!inner.empty()) {
          const size_t q = inner.back();
          inner.pop_back();
          for (std::ptrdiff_t st : steps) {
            const size_t to = static_cast<size_t>(static_cast<std::ptrdiff_t>(q) + st);
            if (to < total && !(seen[to] & 4) && open(to)) {
              seen[to] |= 4;
              inner.push_back(to);
            }
          }
          dist[q] = static_cast<float>(-0.5 * h);
        }
      }
    }
  }

  Mesh shell = isoSurface(dist, nx, ny, nz, org, h, workers, cancelled, [&](int pct) { progress(70 + pct / 4); });
  if (cancelled()) return {};
  std::vector<int16_t>().swap(inside);
  std::vector<float>().swap(dist);
  progress(96);

  // tiny pockets are not worth a cavity: they could not be drained, and they only cost triangles
  HollowReport rep;
  rep.voxel = h;
  rep.infillThickness = withLattice ? 2 * lattice.post : 0;
  rep.infillBraceThickness = withLattice && lattice.kind != InfillKind::Posts ? 2 * lattice.brace : 0;
  rep.infillPockets = pockets;
  Mesh packed;
  if (!shell.t.empty()) {
    Dsu parts(shell.v.size());
    for (const Tri& t : shell.t) {
      parts.unite(t.a, t.b);
      parts.unite(t.b, t.c);
    }
    std::unordered_map<uint32_t, double> volume;
    for (const Tri& t : shell.t) volume[parts.find(t.a)] += dot(shell.v[t.a], cross(shell.v[t.b], shell.v[t.c])) / 6.0;
    const double smallest = 8 * h * h * h;
    for (const auto& kv : volume)
      if (std::fabs(kv.second) >= smallest) {
        ++rep.cavities;
        rep.cavityVolume += std::fabs(kv.second);
      }
    std::vector<uint32_t> remap(shell.v.size(), kNoIndex);
    packed.t.reserve(shell.t.size());
    for (const Tri& t : shell.t) {
      if (std::fabs(volume[parts.find(t.a)]) < smallest) continue;
      Tri r = t;
      for (uint32_t* idx : {&r.a, &r.b, &r.c}) {
        if (remap[*idx] == kNoIndex) {
          remap[*idx] = static_cast<uint32_t>(packed.v.size());
          packed.v.push_back(shell.v[*idx]);
        }
        *idx = remap[*idx];
      }
      packed.t.push_back(r);
    }
  }
  if (report) *report = rep;
  progress(100);
  return packed;
}

Mesh wrapMesh(const Mesh& mesh, const WrapOptions& o, WrapReport* report, HollowControl* ctl) {
  if (mesh.empty()) return {};
  // holes wider than the gap would let the outside in: they are closed first, as the basic repair does
  RepairReport repaired;
  Mesh closedFirst;
  if (o.closeHoles) {
    RepairOptions ro;
    ro.orient = ro.closeHoles = true;
    closedFirst = repairMesh(mesh, &repaired, ro);
  }
  const Mesh& input = o.closeHoles ? closedFirst : mesh;
  if (input.empty()) return {};
  auto cancelled = [ctl] { return ctl && ctl->cancel; };
  auto progress = [ctl](int pct) {
    if (ctl) ctl->percent = pct;
  };

  // The grid, with room around the model for the outside to be one piece. The band the outside may not cross is
  // `reach` deep on either side of the surface: gaps up to twice that are closed over. It is at least a cell, so
  // that no step of a walk on the grid can jump across a closed surface.
  const Box box = input.bounds();
  const Vec3 sz = box.size();
  const double asked = std::max(0.05, o.gap / 2);
  double h = o.voxel > 0 ? o.voxel : asked / 2;
  double reach = std::max(asked, h);
  int pad = 0;
  for (int pass = 0; pass < 4; ++pass) {
    pad = static_cast<int>(std::ceil(reach / h)) + 3;
    const double cells = (sz.x / h + 2 * pad + 1) * (sz.y / h + 2 * pad + 1) * (sz.z / h + 2 * pad + 1);
    if (cells <= static_cast<double>(o.maxCells)) break;
    h *= std::cbrt(cells / static_cast<double>(o.maxCells)) * 1.02;
    reach = std::max(asked, h);
  }
  pad = static_cast<int>(std::ceil(reach / h)) + 3;
  const int nx = static_cast<int>(std::ceil(sz.x / h)) + 2 * pad + 1, ny = static_cast<int>(std::ceil(sz.y / h)) + 2 * pad + 1,
            nz = static_cast<int>(std::ceil(sz.z / h)) + 2 * pad + 1;
  // the small shift keeps the grid points off flat, axis-parallel faces
  const Vec3 org{box.mn.x - pad * h + 0.137 * h, box.mn.y - pad * h + 0.211 * h, box.mn.z - pad * h + 0.173 * h};
  const size_t row = static_cast<size_t>(nx), plane = row * static_cast<size_t>(ny);
  const size_t total = plane * static_cast<size_t>(nz);
  auto at = [row, plane](int i, int j, int k) {
    return static_cast<size_t>(i) + row * static_cast<size_t>(j) + plane * static_cast<size_t>(k);
  };
  auto pointAt = [&](size_t id) {
    const int k = static_cast<int>(id / plane);
    const size_t rest = id - static_cast<size_t>(k) * plane;
    return Vec3{org.x + static_cast<double>(rest % row) * h, org.y + static_cast<double>(rest / row) * h, org.z + k * h};
  };
  const std::ptrdiff_t steps[6] = {1, -1, static_cast<std::ptrdiff_t>(row), -static_cast<std::ptrdiff_t>(row),
                                   static_cast<std::ptrdiff_t>(plane), -static_cast<std::ptrdiff_t>(plane)};
  auto neighbour = [&](size_t id, std::ptrdiff_t st, size_t& to) {
    to = static_cast<size_t>(static_cast<std::ptrdiff_t>(id) + st);
    return to < total;  // past the first or the last row it wraps to the other side: both are free cells
  };

  // The distance to the nearest triangle, both sides alike, up to just past the band: the grid points next to the
  // triangles get it from them, then every point passes its nearest triangle on to its neighbours.
  const float kFar = std::numeric_limits<float>::max();
  const double limit = reach + 1.5 * h;
  std::vector<float> dist(total, kFar);
  std::vector<uint32_t> nearest(total, kNoIndex);
  std::vector<uint32_t> front, next;
  auto distTo = [&](size_t id, uint32_t ti) {
    const Tri& t = input.t[ti];
    return std::sqrt(pointTriangle2(pointAt(id), input.v[t.a], input.v[t.b], input.v[t.c]));
  };
  const int dims[3] = {nx, ny, nz};
  const double origin[3] = {org.x, org.y, org.z};
  for (uint32_t ti = 0; ti < input.t.size(); ++ti) {
    if ((ti & 0xFFF) == 0) {
      if (cancelled()) return {};
      progress(static_cast<int>(25.0 * ti / static_cast<double>(input.t.size())));
    }
    const Tri& t = input.t[ti];
    const Vec3 &a = input.v[t.a], &b = input.v[t.b], &c = input.v[t.c];
    const Vec3 n = cross(b - a, c - a);
    if (!(length(n) > 0)) continue;  // no area: nothing to wrap
    const double pa[3] = {a.x, a.y, a.z}, pb[3] = {b.x, b.y, b.z}, pc[3] = {c.x, c.y, c.z};
    auto lowCell = [&](int ax) {
      return std::max(0, static_cast<int>(std::ceil((std::min({pa[ax], pb[ax], pc[ax]}) - origin[ax]) / h - 2 - 1e-6)));
    };
    auto highCell = [&](int ax) {
      return std::min(dims[ax] - 1, static_cast<int>(std::floor((std::max({pa[ax], pb[ax], pc[ax]}) - origin[ax]) / h + 2 + 1e-6)));
    };
    // walk the two axes the triangle spreads over most; along the third it stays within a few cells of its plane
    const double anx = std::fabs(n.x), any = std::fabs(n.y), anz = std::fabs(n.z);
    const int axis = anx >= any && anx >= anz ? 0 : any >= anz ? 1 : 2;
    const int ua = axis == 0 ? 1 : 0, va = axis == 2 ? 1 : 2;
    const double nv[3] = {n.x, n.y, n.z};
    const int u0 = lowCell(ua), u1 = highCell(ua), v0 = lowCell(va), v1 = highCell(va), w0 = lowCell(axis), w1 = highCell(axis);
    for (int v = v0; v <= v1; ++v)
      for (int u = u0; u <= u1; ++u) {
        const double pu = origin[ua] + u * h, pv = origin[va] + v * h;
        const double wc = pa[axis] - (nv[ua] * (pu - pa[ua]) + nv[va] * (pv - pa[va])) / nv[axis];
        const int cw = static_cast<int>(std::lround((wc - origin[axis]) / h));
        for (int w = std::max(w0, cw - 3); w <= std::min(w1, cw + 3); ++w) {
          int ijk[3];
          ijk[ua] = u;
          ijk[va] = v;
          ijk[axis] = w;
          const size_t id = at(ijk[0], ijk[1], ijk[2]);
          const double d = distTo(id, ti);
          const float stored = static_cast<float>(d);
          if (d > 2.0 * h || stored >= dist[id]) continue;
          if (nearest[id] == kNoIndex) front.push_back(static_cast<uint32_t>(id));
          dist[id] = stored;
          nearest[id] = ti;
        }
      }
  }
  int rounds = 0;
  while (!front.empty()) {
    if (cancelled()) return {};
    progress(std::min(45, 25 + ++rounds));
    next.clear();
    for (uint32_t id : front) {
      const uint32_t ti = nearest[id];
      for (std::ptrdiff_t st : steps) {
        size_t to;
        if (!neighbour(id, st, to) || nearest[to] == ti) continue;
        const double d = distTo(to, ti);
        // compared as stored, the lower triangle winning a tie: two triangles cannot take a point from each other
        const float stored = static_cast<float>(d);
        if (stored > dist[to] || (stored == dist[to] && ti >= nearest[to]) || d > limit) continue;
        dist[to] = stored;
        nearest[to] = ti;
        next.push_back(static_cast<uint32_t>(to));
      }
    }
    front.swap(next);
  }

  // The outside: the free cells around, and every point that can be reached from them without coming nearer to
  // the mesh than `reach`. Gaps narrower than the band stop it, and so does any surface, closed or not.
  std::vector<uint8_t> outside(total, 0);
  {
    std::vector<size_t> stack{0};
    outside[0] = 1;
    while (!stack.empty()) {
      const size_t id = stack.back();
      stack.pop_back();
      for (std::ptrdiff_t st : steps) {
        size_t to;
        if (!neighbour(id, st, to) || outside[to] || dist[to] < reach) continue;
        outside[to] = 1;
        stack.push_back(to);
      }
    }
  }
  if (cancelled()) return {};
  progress(55);

  // The outside comes back towards the mesh by the depth of the band: a point within `reach` of it is outside too
  // (a point of the grid: half a cell more, as the outside points stand up to a cell beyond the band). Into a gap it
  // comes only as deep as it is wide, so the gap stays closed.
  const double back = reach + 0.5 * h;
  std::vector<float> fromOutside(total, kFar);
  front.clear();
  std::fill(nearest.begin(), nearest.end(), kNoIndex);  // from here on: the outside point a point is nearest to
  for (size_t id = 0; id < total; ++id) {
    if (!outside[id]) continue;
    for (std::ptrdiff_t st : steps) {
      size_t to;
      if (neighbour(id, st, to) && !outside[to]) {
        fromOutside[id] = 0;
        nearest[id] = static_cast<uint32_t>(id);
        front.push_back(static_cast<uint32_t>(id));
        break;
      }
    }
  }
  rounds = 0;
  while (!front.empty()) {
    if (cancelled()) return {};
    progress(std::min(70, 55 + ++rounds));
    next.clear();
    for (uint32_t id : front) {
      const uint32_t from = nearest[id];
      const Vec3 p = pointAt(from);
      for (std::ptrdiff_t st : steps) {
        size_t to;
        if (!neighbour(id, st, to) || outside[to] || nearest[to] == from) continue;
        const double d = length(pointAt(to) - p);
        const float stored = static_cast<float>(d);
        if (stored > fromOutside[to] || (stored == fromOutside[to] && from >= nearest[to]) || d > back) continue;
        fromOutside[to] = stored;
        nearest[to] = from;
        next.push_back(static_cast<uint32_t>(to));
      }
    }
    front.swap(next);
  }
  std::vector<uint32_t>().swap(nearest);

  // The field the surface follows: the distance to the mesh, positive outside and negative within, so that where
  // the mesh is whole the surface lies on it. Never exactly zero, so that every crossing lies strictly inside its edge.
  parallelFor(total, size_t{1} << 16, [&](size_t begin, size_t end) {
    const float eps = static_cast<float>(1e-4 * h);
    for (size_t id = begin; id < end; ++id) {
      float f = dist[id] == kFar ? static_cast<float>(limit) : dist[id];
      if (f < eps) f = eps;
      dist[id] = outside[id] || fromOutside[id] <= back ? f : -f;
    }
  });
  std::vector<uint8_t>().swap(outside);
  std::vector<float>().swap(fromOutside);
  if (cancelled()) return {};

  const int workers = total < 200000 ? 1 : std::max(1, maxThreads());
  Mesh shell = isoSurface(dist, nx, ny, nz, org, h, workers, cancelled, [&](int pct) { progress(70 + pct / 4); });
  if (cancelled()) return {};
  std::vector<float>().swap(dist);
  progress(96);

  // crumbs of a cell or two are not worth keeping: they are where the mesh only touched the band
  Mesh packed;
  if (!shell.t.empty()) {
    Dsu parts(shell.v.size());
    for (const Tri& t : shell.t) {
      parts.unite(t.a, t.b);
      parts.unite(t.b, t.c);
    }
    std::unordered_map<uint32_t, double> volume;
    for (const Tri& t : shell.t) volume[parts.find(t.a)] += dot(shell.v[t.a], cross(shell.v[t.b], shell.v[t.c])) / 6.0;
    const double smallest = 8 * h * h * h;
    std::vector<uint32_t> remap(shell.v.size(), kNoIndex);
    packed.t.reserve(shell.t.size());
    for (const Tri& t : shell.t) {
      if (std::fabs(volume[parts.find(t.a)]) < smallest) continue;
      Tri r = t;
      for (uint32_t* idx : {&r.a, &r.b, &r.c}) {
        if (remap[*idx] == kNoIndex) {
          remap[*idx] = static_cast<uint32_t>(packed.v.size());
          packed.v.push_back(shell.v[*idx]);
        }
        *idx = remap[*idx];
      }
      packed.t.push_back(r);
    }
  }
  if (report) {
    report->voxel = h;
    report->gap = 2 * reach;
    report->holesFilled = repaired.holesFilled;
  }
  progress(100);
  return packed;
}

Mesh holeCutter(const DrainHole& hole) {
  constexpr uint32_t kSides = 32;
  const double al = length(hole.axis);
  const Vec3 axis = al > 0 ? hole.axis * (1.0 / al) : Vec3{0, 0, 1};
  const Vec3 ref = std::fabs(axis.x) < 0.8 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  Vec3 u = cross(axis, ref);
  u = u * (1.0 / length(u));
  const Vec3 v = cross(axis, u);
  // the outside end sits past the bulge a curved surface can have under the circle
  const Vec3 start = hole.center - axis * std::max(0.5, hole.radius);
  const Vec3 end = hole.center + axis * hole.depth;
  Mesh m;
  for (const Vec3& c : {start, end})
    for (uint32_t i = 0; i < kSides; ++i) {
      const double a = 2 * kPi * i / kSides;
      m.v.push_back(c + u * (hole.radius * std::cos(a)) + v * (hole.radius * std::sin(a)));
    }
  m.v.push_back(start);
  m.v.push_back(end);
  const uint32_t cs = 2 * kSides, ce = cs + 1;
  for (uint32_t i = 0; i < kSides; ++i) {
    const uint32_t j = (i + 1) % kSides;
    // u x v = axis: the rising angle runs counter-clockwise seen from the far end of the axis
    m.t.push_back({i, j, j + kSides});
    m.t.push_back({i, j + kSides, i + kSides});
    m.t.push_back({cs, j, i});
    m.t.push_back({ce, i + kSides, j + kSides});
  }
  return m;
}

}  // namespace rs
