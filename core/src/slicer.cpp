#include "rs/slicer.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "rs/parallel.h"

namespace rs {

int MeshSlicer::layerCountFor(double zMax, double layerHeight) {
  const double n = std::ceil(zMax / layerHeight - 1e-6);  // NaN or absurd heights must not reach the cast
  if (!(n >= 1)) return 1;
  return n > 1e7 ? 10000000 : static_cast<int>(n);
}

MeshSlicer::MeshSlicer(const Mesh& mesh, double layerHeight, int layerCount)
    : mesh_(mesh), h_(layerHeight), n_(layerCount) {
  start_.assign(static_cast<size_t>(n_) + 1, 0);
  auto range = [&](const Tri& t, int& lo, int& hi) {
    double z0 = std::min({mesh_.v[t.a].z, mesh_.v[t.b].z, mesh_.v[t.c].z});
    double z1 = std::max({mesh_.v[t.a].z, mesh_.v[t.b].z, mesh_.v[t.c].z});
    // plane i is at (i + 0.5) h; one extra layer each side, exact test happens when slicing
    lo = static_cast<int>(std::floor(z0 / h_ - 0.5));
    hi = static_cast<int>(std::floor(z1 / h_ - 0.5)) + 1;
    lo = std::max(lo, 0);
    hi = std::min(hi, n_ - 1);
  };
  // On all cores: the layer range of every triangle first, then each thread counts and fills its own run of layers,
  // taking the triangles in their order, so the lists are the same whatever the number of threads.
  const size_t nt = mesh_.t.size();
  std::vector<std::pair<int, int>> rg(nt);
  parallelFor(nt, 50000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) range(mesh_.t[i], rg[i].first, rg[i].second);
  });
  const size_t blocks = std::min<size_t>(static_cast<size_t>(n_), static_cast<size_t>(maxThreads()) * 4);
  auto byLayers = [&](auto&& visit) {
    parallelFor(blocks, 1, [&](size_t b0, size_t b1) {
      const int l0 = static_cast<int>(b0 * static_cast<size_t>(n_) / blocks);
      const int l1 = static_cast<int>(b1 * static_cast<size_t>(n_) / blocks);
      for (uint32_t ti = 0; ti < nt; ++ti) {
        const int lo = std::max(rg[ti].first, l0), hi = std::min(rg[ti].second, l1 - 1);
        for (int i = lo; i <= hi; ++i) visit(i, ti);
      }
    });
  };
  byLayers([&](int i, uint32_t) { start_[static_cast<size_t>(i) + 1]++; });
  for (int i = 0; i < n_; ++i) start_[static_cast<size_t>(i) + 1] += start_[static_cast<size_t>(i)];
  tris_.resize(start_[static_cast<size_t>(n_)]);
  std::vector<uint32_t> fill(start_.begin(), start_.end() - 1);
  byLayers([&](int i, uint32_t ti) { tris_[fill[static_cast<size_t>(i)]++] = ti; });
}

namespace {
struct Seg {
  uint64_t k0, k1;  // edge ids of the start / end crossing
  double x0, y0, x1, y1;
};
struct Cross {
  uint64_t key;
  double x, y;
};
}  // namespace

void MeshSlicer::slice(int layer, std::vector<Contour>& out, SliceStats* stats) const {
  out.clear();
  if (layer < 0 || layer >= n_) return;
  const double z = (layer + 0.5) * h_;
  std::vector<Seg> segs;
  segs.reserve(start_[static_cast<size_t>(layer) + 1] - start_[static_cast<size_t>(layer)]);

  for (uint32_t k = start_[static_cast<size_t>(layer)]; k < start_[static_cast<size_t>(layer) + 1]; ++k) {
    const Tri& t = mesh_.t[tris_[k]];
    const Vec3& va = mesh_.v[t.a];
    const Vec3& vb = mesh_.v[t.b];
    const Vec3& vc = mesh_.v[t.c];
    const bool ua = va.z >= z, ub = vb.z >= z, uc = vc.z >= z;
    if (ua == ub && ub == uc) continue;

    auto at = [&](uint32_t i, uint32_t j) {
      const uint32_t lo = std::min(i, j), hi = std::max(i, j);  // canonical order => identical numbers
      const Vec3& pl = mesh_.v[lo];
      const Vec3& ph = mesh_.v[hi];
      const double s = (z - pl.z) / (ph.z - pl.z);
      return Cross{(static_cast<uint64_t>(lo) << 32) | hi, pl.x + s * (ph.x - pl.x), pl.y + s * (ph.y - pl.y)};
    };
    // The vertex alone on its side of the plane (L) and the ones before (P) and after (N) it in the triangle's turn.
    // The direction comes from that turn, not from the normal, so the solid lies on the left of the segment even when
    // it has no length: a vertex lying exactly on the plane gives a point here, and dropping it left the whole contour
    // open (a lost layer, or a hollow model printed inside out).
    const bool la = ua != ub && ua != uc, lb = ub != ua && ub != uc;
    const uint32_t L = la ? t.a : lb ? t.b : t.c, P = la ? t.c : lb ? t.a : t.b, N = la ? t.b : lb ? t.c : t.a;
    Cross c[2] = {at(L, N), at(P, L)};
    if (!(la ? ua : lb ? ub : uc)) std::swap(c[0], c[1]);
    segs.push_back({c[0].key, c[1].key, c[0].x, c[0].y, c[1].x, c[1].y});
  }
  if (segs.empty()) return;

  std::vector<uint32_t> order(segs.size());
  std::iota(order.begin(), order.end(), 0u);
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return segs[a].k0 < segs[b].k0; });
  std::vector<char> used(segs.size(), 0);

  auto findNext = [&](uint64_t key) -> int {
    auto it = std::lower_bound(order.begin(), order.end(), key,
                               [&](uint32_t idx, uint64_t k) { return segs[idx].k0 < k; });
    for (; it != order.end() && segs[*it].k0 == key; ++it)
      if (!used[*it]) return static_cast<int>(*it);
    return -1;
  };

  for (size_t s = 0; s < segs.size(); ++s) {
    if (used[s]) continue;
    Contour pts;
    size_t cur = s;
    bool closed = false;
    for (;;) {
      used[cur] = 1;
      pts.push_back({segs[cur].x0, segs[cur].y0});
      const uint64_t k = segs[cur].k1;
      if (k == segs[s].k0) {
        closed = true;
        break;
      }
      int nx = findNext(k);
      if (nx < 0) break;
      cur = static_cast<size_t>(nx);
    }
    if (closed && pts.size() >= 3) out.push_back(std::move(pts));
    else if (stats) stats->openChains++;
  }
}

namespace {

double signedArea(const Contour& c) {
  double a = 0;
  for (size_t i = 0; i < c.size(); ++i) {
    const Vec2 &p = c[i], &q = c[(i + 1) % c.size()];
    a += p.x * q.y - q.x * p.y;
  }
  return a / 2;
}

}  // namespace

namespace {

// The area inside any of the contours (non-zero winding), so shells that overlap — the discs, cones and raft of
// supports — count once, as the raster of the real slice counts them. Exact along x, sampled in rows along y.
double unionArea(const std::vector<Contour>& cs) {
  constexpr double kRowMm = 0.02;  // finer than any printer's pixel
  struct Cross {
    double x;
    int dir;
  };
  double y0 = 1e300, y1 = -1e300;
  for (const Contour& c : cs)
    for (const Vec2& p : c) y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
  if (!(y0 < y1)) return 0;
  const auto row0 = static_cast<int64_t>(std::floor(y0 / kRowMm));
  // the crossings of every row, reused from layer to layer: sorting a row at a time, not the whole layer
  thread_local std::vector<std::vector<Cross>> rows;
  const size_t count = static_cast<size_t>(static_cast<int64_t>(std::ceil(y1 / kRowMm)) - row0) + 1;
  if (rows.size() < count) rows.resize(count);
  for (const Contour& c : cs)
    for (size_t i = 0; i < c.size(); ++i) {
      const Vec2 &p = c[i], &q = c[(i + 1) % c.size()];
      if (p.y == q.y) continue;
      const Vec2 &lo = p.y < q.y ? p : q, &hi = p.y < q.y ? q : p;
      for (auto r = static_cast<int64_t>(std::ceil(lo.y / kRowMm - 0.5)); (r + 0.5) * kRowMm < hi.y; ++r) {
        const double y = (r + 0.5) * kRowMm;
        rows[static_cast<size_t>(r - row0)].push_back({lo.x + (hi.x - lo.x) * (y - lo.y) / (hi.y - lo.y), q.y > p.y ? 1 : -1});
      }
    }
  double len = 0;
  for (size_t r = 0; r < count; ++r) {
    std::vector<Cross>& xs = rows[r];
    std::sort(xs.begin(), xs.end(), [](const Cross& a, const Cross& b) { return a.x < b.x; });
    int wind = 0;
    for (size_t k = 0; k < xs.size(); ++k) {
      if (wind != 0) len += xs[k].x - xs[k - 1].x;
      wind += xs[k].dir;
    }
    xs.clear();
  }
  return len * kRowMm;
}

}  // namespace

std::vector<float> layerAreas(const Mesh& mesh, double layerHeight, const std::atomic<bool>* cancel) {
  if (mesh.empty() || !(layerHeight > 0)) return {};
  const int n = MeshSlicer::layerCountFor(mesh.bounds().mx.z, layerHeight);
  const MeshSlicer slicer(mesh, layerHeight, n);
  std::vector<float> out(static_cast<size_t>(n), 0.f);
  parallelFor(static_cast<size_t>(n), 8, [&](size_t lo, size_t hi) {
    std::vector<Contour> cs;
    for (size_t i = lo; i < hi && !(cancel && *cancel); ++i) {
      slicer.slice(static_cast<int>(i), cs);
      out[i] = static_cast<float>(unionArea(cs));
    }
  });
  if (cancel && *cancel) return {};
  return out;
}

void offsetContours(std::vector<Contour>& contours, double d) {
  if (contours.empty() || !(std::fabs(d) > 1e-9)) return;
  double widest = 0;
  for (const Contour& c : contours) {
    const double a = signedArea(c);
    if (std::fabs(a) > std::fabs(widest)) widest = a;
  }
  if (widest == 0) return;
  // Material lies on the left of a counter-clockwise outer boundary (and of a clockwise hole); the other way round when
  // the outer boundaries run clockwise. `out` is the unit normal pointing away from the material.
  const double side = widest > 0 ? 1.0 : -1.0;
  constexpr double kMiter = 3.0;

  struct Vertex {
    Vec2 q;     // where the corner went
    Vec2 next;  // unit direction of the original edge to the next vertex
  };
  std::vector<Contour> result;
  result.reserve(contours.size());
  for (const Contour& in : contours) {
    Contour p;
    for (const Vec2& v : in)
      if (p.empty() || std::hypot(v.x - p.back().x, v.y - p.back().y) > 1e-9) p.push_back(v);
    while (p.size() > 1 && std::hypot(p.front().x - p.back().x, p.front().y - p.back().y) <= 1e-9) p.pop_back();
    if (p.size() < 3) continue;
    const double before = signedArea(p);
    const size_t n = p.size();
    std::vector<Vec2> dir(n);
    for (size_t i = 0; i < n; ++i) {
      const Vec2 &a = p[i], &b = p[(i + 1) % n];
      const double l = std::hypot(b.x - a.x, b.y - a.y);
      dir[i] = {(b.x - a.x) / l, (b.y - a.y) / l};
    }
    auto out = [&](const Vec2& u) { return side > 0 ? Vec2{u.y, -u.x} : Vec2{-u.y, u.x}; };
    std::vector<Vertex> vs(n);
    for (size_t i = 0; i < n; ++i) {
      const Vec2 n0 = out(dir[(i + n - 1) % n]), n1 = out(dir[i]);
      const double k = 1 + n0.x * n1.x + n0.y * n1.y;  // 1 + cos of the turn
      Vec2 m{n0.x + n1.x, n0.y + n1.y};
      if (k < 1e-9) {
        m = n0;  // a spike turned back on itself
      } else {
        m = {m.x / k, m.y / k};
        const double len = std::hypot(m.x, m.y);
        if (len > kMiter) m = {m.x * kMiter / len, m.y * kMiter / len};
      }
      vs[i] = {{p[i].x + m.x * d, p[i].y + m.y * d}, dir[i]};
    }
    // an edge the move turned over is a feature that has closed up: its two ends become one
    for (int pass = 0; pass < 8 && vs.size() >= 3; ++pass) {
      std::vector<Vertex> next;
      next.reserve(vs.size());
      bool changed = false;
      for (size_t i = 0; i < vs.size(); ++i) {
        const Vertex &a = vs[i], &b = vs[(i + 1) % vs.size()];
        const bool turned = (b.q.x - a.q.x) * a.next.x + (b.q.y - a.q.y) * a.next.y < 0;
        if (turned && i + 1 < vs.size()) {
          next.push_back({{(a.q.x + b.q.x) / 2, (a.q.y + b.q.y) / 2}, b.next});
          ++i;
          changed = true;
        } else if (turned) {  // the closing edge: merge into the first vertex
          next.front().q = {(next.front().q.x + a.q.x) / 2, (next.front().q.y + a.q.y) / 2};
          changed = true;
        } else {
          next.push_back(a);
        }
      }
      vs = std::move(next);
      if (!changed) break;
    }
    if (vs.size() < 3) continue;
    Contour q;
    q.reserve(vs.size());
    for (const Vertex& v : vs) q.push_back(v.q);
    const double after = signedArea(q);
    if (after * before <= 0 || std::fabs(after) < 1e-9) continue;  // gone, or turned inside out
    result.push_back(std::move(q));
  }
  // A hole that no outer boundary holds any more (the wall around it closed up) goes too: left alone it would fill.
  std::vector<double> areas(result.size());
  for (size_t i = 0; i < result.size(); ++i) areas[i] = signedArea(result[i]);
  std::vector<size_t> outers;
  for (size_t i = 0; i < result.size(); ++i)
    if ((areas[i] > 0) == (widest > 0)) outers.push_back(i);
  std::vector<char> keep(result.size(), 1);
  for (size_t i = 0; i < result.size(); ++i) {
    if ((areas[i] > 0) == (widest > 0)) continue;
    const Vec2 v = result[i][0];
    bool held = false;
    for (size_t o = 0; o < outers.size() && !held; ++o) {
      const Contour& c = result[outers[o]];
      bool in = false;
      for (size_t a = 0, b = c.size() - 1; a < c.size(); b = a++)
        if ((c[a].y > v.y) != (c[b].y > v.y) && v.x < (c[b].x - c[a].x) * (v.y - c[a].y) / (c[b].y - c[a].y) + c[a].x) in = !in;
      held = in;
    }
    keep[i] = held;
  }
  std::vector<Contour> kept;
  kept.reserve(result.size());
  for (size_t i = 0; i < result.size(); ++i)
    if (keep[i]) kept.push_back(std::move(result[i]));
  contours = std::move(kept);
}

}  // namespace rs
