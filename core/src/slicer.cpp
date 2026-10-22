#include "rs/slicer.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace rs {

int MeshSlicer::layerCountFor(double zMax, double layerHeight) {
  int n = static_cast<int>(std::ceil(zMax / layerHeight - 1e-6));
  return std::max(n, 1);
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
  for (const Tri& t : mesh_.t) {
    int lo, hi;
    range(t, lo, hi);
    for (int i = lo; i <= hi; ++i) start_[static_cast<size_t>(i) + 1]++;
  }
  for (int i = 0; i < n_; ++i) start_[static_cast<size_t>(i) + 1] += start_[static_cast<size_t>(i)];
  tris_.resize(start_[static_cast<size_t>(n_)]);
  std::vector<uint32_t> fill(start_.begin(), start_.end() - 1);
  for (uint32_t ti = 0; ti < mesh_.t.size(); ++ti) {
    int lo, hi;
    range(mesh_.t[ti], lo, hi);
    for (int i = lo; i <= hi; ++i) tris_[fill[static_cast<size_t>(i)]++] = ti;
  }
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

    Cross c[2];
    int nc = 0;
    auto edge = [&](uint32_t i, uint32_t j, bool ui, bool uj) {
      if (ui == uj || nc >= 2) return;
      const uint32_t lo = std::min(i, j), hi = std::max(i, j);  // canonical order => identical numbers
      const Vec3& pl = mesh_.v[lo];
      const Vec3& ph = mesh_.v[hi];
      const double s = (z - pl.z) / (ph.z - pl.z);
      c[nc++] = {(static_cast<uint64_t>(lo) << 32) | hi, pl.x + s * (ph.x - pl.x), pl.y + s * (ph.y - pl.y)};
    };
    edge(t.a, t.b, ua, ub);
    edge(t.b, t.c, ub, uc);
    edge(t.c, t.a, uc, ua);
    if (nc != 2) continue;

    // Orient so the solid lies on the left of the directed segment (opposite to the outward normal).
    const Vec3 n = cross(vb - va, vc - va);
    const double dx = c[1].x - c[0].x, dy = c[1].y - c[0].y;
    if ((-dy) * n.x + dx * n.y > 0) std::swap(c[0], c[1]);
    if (c[0].x == c[1].x && c[0].y == c[1].y) continue;  // zero-length sliver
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

}  // namespace rs
