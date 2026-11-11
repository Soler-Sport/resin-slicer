#include "rs/boolean.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rs {

namespace {

// One scale for everything (mm): vertices closer to a plane than kEps are "in" it, vertices closer than kWeld are one
// vertex, a vertex closer than kOnEdge to an edge sits on it. They must not differ by orders of magnitude, or the
// slivers a split leaves are merged by one rule and kept apart by another, which cracks the surface.
constexpr double kEps = 5e-7;
constexpr double kWeld = 1e-7;
constexpr double kOnEdge = 1e-6;

// The caller's cancel flag of the boolean running on this thread, looked at between the steps of the long walks.
thread_local const std::atomic<bool>* g_cancel = nullptr;
bool cancelled() { return g_cancel && g_cancel->load(std::memory_order_relaxed); }

struct Plane {
  Vec3 n{0, 0, 1};
  double w = 0;
  void flip() {
    n = n * -1.0;
    w = -w;
  }
};

struct Poly {
  std::vector<Vec3> v;
  Plane plane;
  void flip() {
    std::reverse(v.begin(), v.end());
    plane.flip();
  }
};

bool makePoly(const Vec3& a, const Vec3& b, const Vec3& c, Poly& out) {
  Vec3 n = cross(b - a, c - a);
  const double l = length(n);
  if (l < 1e-14) return false;
  n = n * (1.0 / l);
  out.v = {a, b, c};
  out.plane = {n, dot(n, a)};
  return true;
}

enum : int { kCoplanar = 0, kFront = 1, kBack = 2, kSpanning = 3 };

// Which side of `pl` the polygon lies on (kCoplanar, kFront, kBack or kSpanning).
int classify(const Plane& pl, const Poly& p, std::vector<int>* types = nullptr) {
  int type = kCoplanar;
  if (types) types->clear();
  for (const Vec3& x : p.v) {
    const double t = dot(pl.n, x) - pl.w;
    const int ty = t < -kEps ? kBack : t > kEps ? kFront : kCoplanar;
    type |= ty;
    if (types) types->push_back(ty);
  }
  return type;
}

// Splits `p` by `pl`; coplanar polygons go to `cf` when they face the way of the plane, else to `cb`.
void splitPoly(const Plane& pl, Poly&& p, std::vector<Poly>& cf, std::vector<Poly>& cb, std::vector<Poly>& f,
               std::vector<Poly>& b) {
  thread_local std::vector<int> types;
  const int type = classify(pl, p, &types);
  switch (type) {
    case kCoplanar:
      (dot(pl.n, p.plane.n) > 0 ? cf : cb).push_back(std::move(p));
      break;
    case kFront:
      f.push_back(std::move(p));
      break;
    case kBack:
      b.push_back(std::move(p));
      break;
    default: {
      Poly pf, pb;
      pf.plane = pb.plane = p.plane;
      for (size_t i = 0; i < p.v.size(); ++i) {
        const size_t j = (i + 1) % p.v.size();
        const int ti = types[i], tj = types[j];
        const Vec3 &vi = p.v[i], &vj = p.v[j];
        if (ti != kBack) pf.v.push_back(vi);
        if (ti != kFront) pb.v.push_back(vi);
        if ((ti | tj) == kSpanning) {
          const double t = (pl.w - dot(pl.n, vi)) / dot(pl.n, vj - vi);
          const Vec3 m = vi + (vj - vi) * t;
          pf.v.push_back(m);
          pb.v.push_back(m);
        }
      }
      if (pf.v.size() >= 3) f.push_back(std::move(pf));
      if (pb.v.size() >= 3) b.push_back(std::move(pb));
    }
  }
}

// A convex surface makes a BSP tree that is one long chain (every other face lies behind each face), as deep as the
// mesh has faces. So nothing here recurses: the walks keep their own stacks.
struct Node {
  bool hasPlane = false;
  Plane plane;
  std::unique_ptr<Node> front, back;
  std::vector<Poly> polys;

  Node() = default;
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  Node(Node&&) = default;
  Node& operator=(Node&&) = default;
  ~Node() {  // the default would recurse down the chain
    std::vector<std::unique_ptr<Node>> pending;
    if (front) pending.push_back(std::move(front));
    if (back) pending.push_back(std::move(back));
    while (!pending.empty()) {
      std::unique_ptr<Node> n = std::move(pending.back());
      pending.pop_back();
      if (n->front) pending.push_back(std::move(n->front));
      if (n->back) pending.push_back(std::move(n->back));
    }
  }

  void invert() {
    std::vector<Node*> stack{this};
    while (!stack.empty()) {
      Node* n = stack.back();
      stack.pop_back();
      for (Poly& p : n->polys) p.flip();
      if (n->hasPlane) n->plane.flip();
      std::swap(n->front, n->back);
      if (n->front) stack.push_back(n->front.get());
      if (n->back) stack.push_back(n->back.get());
    }
  }

  // The parts of `in` that lie outside the solid this tree describes. Each polygon goes down the tree on its own
  // (a chain of thousands of nodes is walked without allocating); only a split makes new polygons.
  std::vector<Poly> clip(std::vector<Poly> in) const {
    std::vector<Poly> out;
    std::vector<std::pair<const Node*, Poly>> stack;
    std::vector<Poly> f, b;
    for (Poly& start : in) {
      if (cancelled()) break;
      stack.emplace_back(this, std::move(start));
      while (!stack.empty()) {
        const Node* n = stack.back().first;
        Poly p = std::move(stack.back().second);
        stack.pop_back();
        for (;;) {
          if (!n->hasPlane) {
            out.push_back(std::move(p));
            break;
          }
          const int type = classify(n->plane, p);
          const bool toFront = type == kFront || (type == kCoplanar && dot(n->plane.n, p.plane.n) > 0);
          if (type == kSpanning) {
            f.clear();
            b.clear();
            splitPoly(n->plane, std::move(p), f, b, f, b);
            for (Poly& q : f) {
              if (n->front) stack.emplace_back(n->front.get(), std::move(q));
              else out.push_back(std::move(q));
            }
            if (n->back)
              for (Poly& q : b) stack.emplace_back(n->back.get(), std::move(q));
            break;
          }
          const Node* next = toFront ? n->front.get() : n->back.get();
          if (!next) {
            if (toFront) out.push_back(std::move(p));  // outside; a missing back child is solid and drops it
            break;
          }
          n = next;
        }
      }
    }
    return out;
  }

  void clipTo(const Node& other) {
    std::vector<Node*> stack{this};
    while (!stack.empty()) {
      if (cancelled()) return;
      Node* n = stack.back();
      stack.pop_back();
      n->polys = other.clip(std::move(n->polys));
      if (n->front) stack.push_back(n->front.get());
      if (n->back) stack.push_back(n->back.get());
    }
  }

  void all(std::vector<Poly>& out) const {
    std::vector<const Node*> stack{this};
    while (!stack.empty()) {
      const Node* n = stack.back();
      stack.pop_back();
      out.insert(out.end(), n->polys.begin(), n->polys.end());
      if (n->front) stack.push_back(n->front.get());
      if (n->back) stack.push_back(n->back.get());
    }
  }

  // The splitting plane is the best of a few candidates: few splits, even halves.
  static Plane choose(const std::vector<Poly>& in) {
    const size_t cand = std::min<size_t>(in.size(), 6);
    Plane best = in[0].plane;
    double bestScore = 1e300;
    for (size_t c = 0; c < cand; ++c) {
      const Plane& pl = in[c * in.size() / cand].plane;
      long long fr = 0, bk = 0, sp = 0;
      const size_t step = std::max<size_t>(1, in.size() / 400);
      for (size_t i = 0; i < in.size(); i += step) {
        int type = kCoplanar;
        for (const Vec3& x : in[i].v) {
          const double t = dot(pl.n, x) - pl.w;
          type |= t < -kEps ? kBack : t > kEps ? kFront : kCoplanar;
        }
        if (type == kFront) ++fr;
        else if (type == kBack) ++bk;
        else if (type == kSpanning) ++sp;
      }
      const double score = std::abs(static_cast<double>(fr - bk)) + 8.0 * static_cast<double>(sp);
      if (score < bestScore) {
        bestScore = score;
        best = pl;
      }
    }
    return best;
  }

  void build(std::vector<Poly> in) {
    std::vector<std::pair<Node*, std::vector<Poly>>> stack;
    stack.emplace_back(this, std::move(in));
    while (!stack.empty()) {
      if (cancelled()) return;
      auto [n, ps] = std::move(stack.back());
      stack.pop_back();
      if (ps.empty()) continue;
      if (!n->hasPlane) {
        n->plane = choose(ps);
        n->hasPlane = true;
      }
      std::vector<Poly> f, b;
      for (Poly& p : ps) splitPoly(n->plane, std::move(p), n->polys, n->polys, f, b);
      if (!f.empty()) {
        if (!n->front) n->front = std::make_unique<Node>();
        stack.emplace_back(n->front.get(), std::move(f));
      }
      if (!b.empty()) {
        if (!n->back) n->back = std::make_unique<Node>();
        stack.emplace_back(n->back.get(), std::move(b));
      }
    }
  }
};

std::vector<Poly> polysOf(const Mesh& m) {
  std::vector<Poly> out;
  out.reserve(m.t.size());
  for (const Tri& t : m.t) {
    Poly p;
    if (makePoly(m.v[t.a], m.v[t.b], m.v[t.c], p)) out.push_back(std::move(p));
  }
  return out;
}

// --- turning the polygons into a watertight indexed mesh -------------------------------------------------------
// Splitting leaves T-junctions: a vertex of one polygon lies on the edge of its neighbour. The slicer joins
// outlines by shared vertices, so every such vertex is first put into the polygon whose edge it touches.

int64_t cellKey(int64_t x, int64_t y, int64_t z) { return (x * 73856093LL) ^ (y * 19349663LL) ^ (z * 83492791LL); }

struct Welder {
  double cell;
  std::vector<Vec3> v;
  std::unordered_map<int64_t, std::vector<uint32_t>> grid;
  explicit Welder(double c) : cell(c) {}
  uint32_t add(const Vec3& p) {
    const int64_t cx = static_cast<int64_t>(std::floor(p.x / cell)), cy = static_cast<int64_t>(std::floor(p.y / cell)),
                  cz = static_cast<int64_t>(std::floor(p.z / cell));
    for (int64_t dx = -1; dx <= 1; ++dx)
      for (int64_t dy = -1; dy <= 1; ++dy)
        for (int64_t dz = -1; dz <= 1; ++dz) {
          const auto it = grid.find(cellKey(cx + dx, cy + dy, cz + dz));
          if (it == grid.end()) continue;
          for (uint32_t id : it->second)
            if (length(v[id] - p) < cell) return id;
        }
    const uint32_t id = static_cast<uint32_t>(v.size());
    v.push_back(p);
    grid[cellKey(cx, cy, cz)].push_back(id);
    return id;
  }
};

Mesh assemble(const std::vector<Poly>& polys) {
  Mesh out;
  if (polys.empty()) return out;
  Box box;
  for (const Poly& p : polys)
    for (const Vec3& x : p.v) box.add(x);
  const double diag = std::max(1.0, length(box.size()));
  Welder w(kWeld);
  std::vector<std::vector<uint32_t>> rings;
  rings.reserve(polys.size());
  for (const Poly& p : polys) {
    std::vector<uint32_t> ids;
    for (const Vec3& x : p.v) {
      const uint32_t id = w.add(x);
      if (ids.empty() || ids.back() != id) ids.push_back(id);
    }
    while (ids.size() > 1 && ids.front() == ids.back()) ids.pop_back();
    rings.push_back(std::move(ids));
  }

  // a coarse grid over the vertices: which of them are near an edge
  const double gcell = diag / 48.0;
  std::unordered_map<int64_t, std::vector<uint32_t>> vgrid;
  auto cellOf = [&](double c, double lo) { return static_cast<int64_t>(std::floor((c - lo) / gcell)); };
  for (uint32_t id = 0; id < w.v.size(); ++id) {
    const Vec3& p = w.v[id];
    vgrid[cellKey(cellOf(p.x, box.mn.x), cellOf(p.y, box.mn.y), cellOf(p.z, box.mn.z))].push_back(id);
  }
  const double tol = kOnEdge;
  auto onEdge = [&](uint32_t a, uint32_t b, std::vector<std::pair<double, uint32_t>>& found) {
    const Vec3 &pa = w.v[a], &pb = w.v[b];
    const Vec3 d = pb - pa;
    const double len2 = dot(d, d);
    if (len2 < 1e-30) return;
    const int64_t x0 = cellOf(std::min(pa.x, pb.x) - tol, box.mn.x), x1 = cellOf(std::max(pa.x, pb.x) + tol, box.mn.x);
    const int64_t y0 = cellOf(std::min(pa.y, pb.y) - tol, box.mn.y), y1 = cellOf(std::max(pa.y, pb.y) + tol, box.mn.y);
    const int64_t z0 = cellOf(std::min(pa.z, pb.z) - tol, box.mn.z), z1 = cellOf(std::max(pa.z, pb.z) + tol, box.mn.z);
    for (int64_t x = x0; x <= x1; ++x)
      for (int64_t y = y0; y <= y1; ++y)
        for (int64_t z = z0; z <= z1; ++z) {
          const auto it = vgrid.find(cellKey(x, y, z));
          if (it == vgrid.end()) continue;
          for (uint32_t id : it->second) {
            if (id == a || id == b) continue;
            const double t = dot(w.v[id] - pa, d) / len2;
            if (t <= 0 || t >= 1) continue;
            if (length(w.v[id] - (pa + d * t)) < tol) found.push_back({t, id});
          }
        }
  };

  out.v = w.v;
  for (size_t k = 0; k < polys.size(); ++k) {
    const std::vector<uint32_t>& ids = rings[k];
    if (ids.size() < 3) continue;
    std::vector<uint32_t> ring;
    for (size_t i = 0; i < ids.size(); ++i) {
      const uint32_t a = ids[i], b = ids[(i + 1) % ids.size()];
      ring.push_back(a);
      std::vector<std::pair<double, uint32_t>> found;
      onEdge(a, b, found);
      std::sort(found.begin(), found.end());
      for (size_t f = 0; f < found.size(); ++f)
        if (f == 0 || found[f].second != found[f - 1].second) ring.push_back(found[f].second);
    }
    // ears of the convex polygon; the points that sit on its edges are used by the triangles next to them
    const Vec3 n = polys[k].plane.n;
    const double ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    const int axis = ax >= ay && ax >= az ? 0 : ay >= az ? 1 : 2;
    const double sgn = (axis == 0 ? n.x : axis == 1 ? n.y : n.z) >= 0 ? 1.0 : -1.0;
    auto uv = [&](uint32_t id) {
      const Vec3& p = out.v[id];
      return axis == 0 ? Vec2{p.y, p.z} : axis == 1 ? Vec2{p.z, p.x} : Vec2{p.x, p.y};
    };
    auto area2 = [&](uint32_t a, uint32_t b, uint32_t c) {
      const Vec2 pa = uv(a), pb = uv(b), pc = uv(c);
      return sgn * ((pb.x - pa.x) * (pc.y - pa.y) - (pb.y - pa.y) * (pc.x - pa.x));
    };
    const double tiny = 1e-12 * diag * diag;
    while (ring.size() > 3) {
      bool cut = false;
      const size_t cnt = ring.size();
      for (size_t i = 0; i < cnt && !cut; ++i) {
        const uint32_t a = ring[(i + cnt - 1) % cnt], b = ring[i], c = ring[(i + 1) % cnt];
        if (area2(a, b, c) <= tiny) continue;
        // the new edge a-c must not pass through another point of the ring: that would make a new T-junction
        bool spans = false;
        const Vec3 pa = out.v[a], dv = out.v[c] - pa;
        const double len2 = dot(dv, dv);
        for (uint32_t other : ring) {
          if (other == a || other == b || other == c) continue;
          const double t = dot(out.v[other] - pa, dv) / len2;
          if (t > 0 && t < 1 && length(out.v[other] - (pa + dv * t)) < tol) {
            spans = true;
            break;
          }
        }
        if (spans) continue;
        out.t.push_back({a, b, c});
        ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
        cut = true;
      }
      if (!cut) break;
    }
    // what is left: a triangle, or (when no ear was found) a ring that a fan closes. Flat triangles of the fan stay:
    // they keep the neighbours' edges joined and the slicer skips them.
    for (size_t i = 1; i + 1 < ring.size(); ++i) out.t.push_back({ring[0], ring[i], ring[i + 1]});
  }
  return out;
}

}  // namespace

Mesh booleanMesh(const Mesh& ma, const Mesh& mb, BoolOp op, BoolReport* report, size_t maxTriangles,
                 const std::atomic<bool>* cancel) {
  if (report) *report = {};
  g_cancel = cancel;
  if (ma.t.size() + mb.t.size() > maxTriangles) {
    if (report) report->tooBig = true;
    return {};
  }
  if (ma.empty() || mb.empty()) {
    Mesh r;
    if (op == BoolOp::Union) r = ma.empty() ? mb : ma;
    else if (op == BoolOp::Difference) r = ma;
    if (report) report->triangles = static_cast<int>(r.t.size());
    return r;
  }
  auto stopped = [&] {
    if (!cancelled()) return false;
    if (report) report->cancelled = true;
    return true;
  };
  Node a, b;
  a.build(polysOf(ma));
  b.build(polysOf(mb));
  if (stopped()) return {};
  switch (op) {
    case BoolOp::Union:
      a.clipTo(b);
      b.clipTo(a);
      b.invert();
      b.clipTo(a);
      b.invert();
      break;
    case BoolOp::Difference:
      a.invert();
      a.clipTo(b);
      b.clipTo(a);
      b.invert();
      b.clipTo(a);
      b.invert();
      break;
    case BoolOp::Intersection:
      a.invert();
      b.clipTo(a);
      b.invert();
      a.clipTo(b);
      b.clipTo(a);
      break;
  }
  if (stopped()) return {};
  std::vector<Poly> rest;
  b.all(rest);
  a.build(std::move(rest));
  if (stopped()) return {};
  if (op != BoolOp::Union) a.invert();
  std::vector<Poly> out;
  a.all(out);

  Mesh r = assemble(out);
  if (report) report->triangles = static_cast<int>(r.t.size());
  return r;
}

}  // namespace rs
