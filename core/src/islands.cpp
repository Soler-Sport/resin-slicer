#include "rs/islands.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>
#include <thread>

#include "rs/raster.h"
#include "rs/run_encoder.h"

namespace rs {

namespace {

// The set runs of a layer, from the run stream of the scan (one strip, levels 0 or 1).
class RunCollector : public RunEncoder {
 public:
  RunCollector(int width, std::vector<PixelRun>& out) : w_(static_cast<uint64_t>(width)), out_(out) {}
  void put(uint8_t level, uint64_t count) override {
    if (level && count) {  // a set run never crosses the end of a row: the scan ends every row on its own
      const int x = static_cast<int>(pos_ % w_);
      out_.push_back({static_cast<int>(pos_ / w_), x, x + static_cast<int>(count) - 1});
    }
    pos_ += count;
  }
  uint64_t pixels() const override { return pos_; }
  std::vector<uint8_t> finish() override { return {}; }

 private:
  uint64_t w_, pos_ = 0;
  std::vector<PixelRun>& out_;
};

}  // namespace

std::vector<RunIsland> islandsOfRuns(const std::vector<PixelRun>& below, const std::vector<PixelRun>& runs,
                                     long long minRestPixels) {
  const size_t n = runs.size();
  std::vector<int> parent(n);
  std::iota(parent.begin(), parent.end(), 0);
  auto root = [&](int i) {
    while (parent[static_cast<size_t>(i)] != i) {
      parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
      i = parent[static_cast<size_t>(i)];
    }
    return i;
  };
  // the pixels of every run over a set pixel of the layer below: both lists go in row order
  std::vector<long long> rest(n, 0);
  size_t j = 0;
  for (size_t i = 0; i < n; ++i) {
    const PixelRun& r = runs[i];
    while (j < below.size() && (below[j].y < r.y || (below[j].y == r.y && below[j].x1 < r.x0))) ++j;
    for (size_t k = j; k < below.size() && below[k].y == r.y && below[k].x0 <= r.x1; ++k)
      rest[i] += std::min(below[k].x1, r.x1) - std::max(below[k].x0, r.x0) + 1;
  }
  // the parts: runs joined with the runs of the row above that touch them, diagonals included
  size_t aboveStart = 0, aboveEnd = 0;
  for (size_t rowStart = 0; rowStart < n;) {
    const int y = runs[rowStart].y;
    size_t rowEnd = rowStart;
    while (rowEnd < n && runs[rowEnd].y == y) ++rowEnd;
    if (aboveEnd > aboveStart && runs[aboveStart].y == y - 1) {
      size_t k0 = aboveStart;
      for (size_t i = rowStart; i < rowEnd; ++i) {
        while (k0 < aboveEnd && runs[k0].x1 + 1 < runs[i].x0) ++k0;
        for (size_t k = k0; k < aboveEnd && runs[k].x0 <= runs[i].x1 + 1; ++k) {
          const int ri = root(static_cast<int>(i)), rk = root(static_cast<int>(k));
          if (ri != rk) parent[static_cast<size_t>(std::max(ri, rk))] = std::min(ri, rk);
        }
      }
    }
    aboveStart = rowStart;
    aboveEnd = rowEnd;
    rowStart = rowEnd;
  }
  // a part's root is its first run in row order, so parts come out in the order they start
  std::vector<RunIsland> parts;
  std::vector<int> slot(n, -1);
  for (size_t i = 0; i < n; ++i) {
    const size_t r = static_cast<size_t>(root(static_cast<int>(i)));
    if (slot[r] < 0) {
      slot[r] = static_cast<int>(parts.size());
      parts.emplace_back();
    }
    RunIsland& p = parts[static_cast<size_t>(slot[r])];
    p.runs.push_back(i);
    p.pixels += runs[i].x1 - runs[i].x0 + 1;
    p.resting += rest[i];
  }
  const long long need = std::max<long long>(1, minRestPixels);
  parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const RunIsland& p) { return p.resting >= need; }),
              parts.end());
  return parts;
}

std::vector<LayerIsland> findLayerIslands(const LayerContours& layers, int layerCount, const Box& bounds,
                                          const IslandSearch& o, IslandControl* ctl) {
  if (!bounds.valid() || layerCount < 2 || !(o.pixel > 0) || !layers) return {};
  const double px = o.pixel;
  const int W = static_cast<int>(std::ceil(bounds.size().x / px)) + 3;
  const int H = static_cast<int>(std::ceil(bounds.size().y / px)) + 3;
  const double x0 = bounds.mn.x - px, y0 = bounds.mn.y - px;
  RasterSpec spec;
  spec.width = W;
  spec.height = H;
  spec.maxLevel = 1;
  spec.pxPerMmX = spec.pxPerMmY = 1.0 / px;
  spec.flipY = true;  // row r is y0 + (r + 0.5) px
  spec.shiftX = -W * 0.5 - x0 / px;
  spec.shiftY = -H * 0.5 - y0 / px;
  const long long minRest = o.minRest > 0 ? static_cast<long long>(std::ceil(o.minRest / (px * px) - 1e-9)) : 0;

  const int first = 1, span = layerCount - first;  // the first layer rests on the plate
  int threads = o.threads > 0 ? o.threads : static_cast<int>(std::thread::hardware_concurrency());
  threads = std::clamp(std::min(threads, span / 8), 1, 64);
  std::vector<std::vector<LayerIsland>> found(static_cast<size_t>(threads));
  std::atomic<int> done{0};
  std::mutex progressMutex;

  auto work = [&](int t) {
    const int a = first + span * t / threads, b = first + span * (t + 1) / threads;
    std::vector<Contour> solid, cut;
    std::vector<PixelRun> prev, runs;  // the set runs of the layer below and of this one
    auto raster = [&](int layer, std::vector<PixelRun>& out) {
      solid.clear();
      cut.clear();
      out.clear();
      layers(layer, solid, cut);
      if (solid.empty()) return;
      RunCollector collect(W, out);
      rasterizeToEncoders(solid, spec, {&collect}, cut.empty() ? nullptr : &cut);
    };
    raster(a - 1, prev);
    for (int layer = a; layer < b; ++layer) {
      if (ctl && ctl->cancel) return;
      raster(layer, runs);
      for (const RunIsland& part : islandsOfRuns(prev, runs, minRest)) {
        LayerIsland is;
        is.layer = layer;
        is.area = static_cast<double>(part.pixels) * px * px;
        if (is.area < o.minArea) continue;
        is.resting = static_cast<double>(part.resting) * px * px;
        double sx = 0, sy = 0;
        int bx0 = W, bx1 = -1, by0 = H, by1 = -1;
        for (size_t k : part.runs) {
          const PixelRun& r = runs[k];
          const double len = r.x1 - r.x0 + 1;
          sx += len * (r.x0 + r.x1) * 0.5;
          sy += len * r.y;
          bx0 = std::min(bx0, r.x0);
          bx1 = std::max(bx1, r.x1);
          by0 = std::min(by0, r.y);
          by1 = std::max(by1, r.y);
        }
        const double n = static_cast<double>(part.pixels);
        is.center = {x0 + (sx / n + 0.5) * px, y0 + (sy / n + 0.5) * px};
        is.mn = {x0 + bx0 * px, y0 + by0 * px};
        is.mx = {x0 + (bx1 + 1) * px, y0 + (by1 + 1) * px};
        found[static_cast<size_t>(t)].push_back(is);
      }
      std::swap(prev, runs);
      const int d = ++done;
      if (ctl && ctl->progress && (d % 16 == 0 || d == span)) {
        std::lock_guard<std::mutex> lock(progressMutex);
        ctl->progress(d, span);
      }
    }
  };
  std::vector<std::thread> pool;
  for (int t = 1; t < threads; ++t) pool.emplace_back(work, t);
  work(0);
  for (std::thread& th : pool) th.join();
  if (ctl && ctl->cancel) return {};

  std::vector<LayerIsland> all;  // each thread holds a run of layers in order: the threads in order are all in order
  for (auto& f : found) all.insert(all.end(), f.begin(), f.end());
  return all;
}

std::vector<LayerIsland> findLayerIslands(const Mesh& mesh, double layerHeight, const IslandSearch& o,
                                          IslandControl* ctl) {
  const Box box = mesh.bounds();
  if (!box.valid() || !(layerHeight > 0)) return {};
  const int count = MeshSlicer::layerCountFor(box.mx.z, layerHeight);
  const MeshSlicer slicer(mesh, layerHeight, count);
  return findLayerIslands([&](int layer, std::vector<Contour>& solid, std::vector<Contour>&) { slicer.slice(layer, solid); },
                          count, box, o, ctl);
}

}  // namespace rs
