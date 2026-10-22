#include "rs/raster.h"

#include <algorithm>
#include <cmath>

namespace rs {

namespace {

struct Edge {
  double x0, y0, y1, dxdy;
  int dir;
};

class RowSink {
 public:
  virtual ~RowSink() = default;
  virtual void emptyRows(int count) = 0;
  // Non-empty row: `levels[x]` is valid for x in [x0, x1]; everything else is level 0.
  virtual void row(int x0, int x1, const uint8_t* levels) = 0;
};

void scan(const std::vector<Contour>& contours, const RasterSpec& s, RowSink& sink) {
  const int W = s.width, H = s.height;
  std::vector<Edge> edges;
  for (const Contour& c : contours) {
    const size_t n = c.size();
    for (size_t i = 0; i < n; ++i) {
      const Vec2& a = c[i];
      const Vec2& b = c[(i + 1) % n];
      double ax = W * 0.5 + (s.flipX ? -a.x : a.x) * s.pxPerMmX;
      double bx = W * 0.5 + (s.flipX ? -b.x : b.x) * s.pxPerMmX;
      double ay = H * 0.5 + (s.flipY ? a.y : -a.y) * s.pxPerMmY;
      double by = H * 0.5 + (s.flipY ? b.y : -b.y) * s.pxPerMmY;
      if (ay == by) continue;
      int dir = 1;
      if (by < ay) {
        std::swap(ax, bx);
        std::swap(ay, by);
        dir = -1;
      }
      edges.push_back({ax, ay, by, (bx - ax) / (by - ay), dir});
    }
  }
  if (edges.empty()) {
    sink.emptyRows(H);
    return;
  }
  std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });

  const int S = std::max(1, s.aa);
  const bool binary = S == 1;
  std::vector<float> part(static_cast<size_t>(W) + 2, 0.f);
  std::vector<int> dif(static_cast<size_t>(W) + 2, 0);
  std::vector<uint8_t> levels(static_cast<size_t>(W), 0);
  std::vector<std::pair<double, int>> xs;
  std::vector<int> active;
  size_t next = 0;
  int y = 0;
  int pendingEmpty = 0;
  auto flushEmpty = [&] {
    if (pendingEmpty) sink.emptyRows(pendingEmpty);
    pendingEmpty = 0;
  };

  while (y < H) {
    if (active.empty()) {
      if (next >= edges.size()) {
        pendingEmpty += H - y;
        break;
      }
      const int ny = std::max(y, static_cast<int>(std::floor(edges[next].y0)));
      if (ny >= H) {
        pendingEmpty += H - y;
        break;
      }
      if (ny > y) {
        pendingEmpty += ny - y;
        y = ny;
        continue;
      }
    }

    int minx = W, maxx = -1;
    for (int sub = 0; sub < S; ++sub) {
      const double ys = y + (sub + 0.5) / S;
      while (next < edges.size() && edges[next].y0 <= ys) active.push_back(static_cast<int>(next++));
      active.erase(std::remove_if(active.begin(), active.end(), [&](int e) { return edges[e].y1 <= ys; }),
                   active.end());
      xs.clear();
      for (int e : active) xs.emplace_back(edges[e].x0 + (ys - edges[e].y0) * edges[e].dxdy, edges[e].dir);
      std::sort(xs.begin(), xs.end());
      int wind = 0;
      double start = 0;
      for (const auto& cx : xs) {
        const int prev = wind;
        wind += cx.second;
        if (prev == 0 && wind != 0) {
          start = cx.first;
        } else if (prev != 0 && wind == 0) {
          const double xa = std::max(0.0, start), xb = std::min<double>(W, cx.first);
          if (binary) {
            const int i0 = static_cast<int>(std::ceil(xa - 0.5)), i1 = static_cast<int>(std::ceil(xb - 0.5));
            if (i1 > i0) {
              dif[i0]++;
              dif[i1]--;
              minx = std::min(minx, i0);
              maxx = std::max(maxx, i1 - 1);
            }
          } else if (xb > xa) {
            const int ia = static_cast<int>(std::floor(xa)), ib = static_cast<int>(std::floor(xb));
            if (ia == ib) {
              part[ia] += static_cast<float>(xb - xa);
            } else {
              part[ia] += static_cast<float>(ia + 1 - xa);
              part[ib] += static_cast<float>(xb - ib);
              dif[ia + 1]++;
              dif[ib]--;
            }
            minx = std::min(minx, ia);
            maxx = std::max(maxx, std::min(ib, W - 1));
          }
        }
      }
    }

    if (maxx < minx) {
      ++pendingEmpty;
    } else {
      flushEmpty();
      int run = 0;
      const float inv = static_cast<float>(s.maxLevel) / static_cast<float>(S);
      for (int x = minx; x <= maxx; ++x) {
        run += dif[x];
        if (binary) {
          levels[x] = run > 0 ? static_cast<uint8_t>(s.maxLevel) : 0;
        } else {
          const float cov = part[x] + static_cast<float>(run);
          const int lv = static_cast<int>(cov * inv + 0.5f);
          levels[x] = static_cast<uint8_t>(std::clamp(lv, 0, s.maxLevel));
        }
      }
      sink.row(minx, maxx, levels.data());
      const int clearTo = std::min(maxx + 1, W + 1);
      for (int x = minx; x <= clearTo; ++x) {
        dif[x] = 0;
        part[x] = 0.f;
      }
    }
    ++y;
  }
  flushEmpty();
}

class EncoderSink : public RowSink {
 public:
  EncoderSink(const RasterSpec& s, std::vector<VufEncoder>& e) : s_(s), enc_(e), partW_(s.width / s.partitions) {}
  uint64_t area = 0;

  void emptyRows(int count) override {
    for (auto& e : enc_) e.put(0, static_cast<uint64_t>(count) * partW_);
  }
  void row(int x0, int x1, const uint8_t* lv) override {
    if (x0 > 0) run(0, 0, x0);
    int x = x0;
    while (x <= x1) {
      const uint8_t l = lv[x];
      int e = x + 1;
      while (e <= x1 && lv[e] == l) ++e;
      run(l, x, e);
      area += static_cast<uint64_t>(l) * (e - x);
      x = e;
    }
    if (x1 + 1 < s_.width) run(0, x1 + 1, s_.width);
  }

 private:
  void run(uint8_t level, int xa, int xb) {
    for (int p = xa / partW_; p <= (xb - 1) / partW_; ++p) {
      const int lo = std::max(xa, p * partW_), hi = std::min(xb, (p + 1) * partW_);
      enc_[static_cast<size_t>(p)].put(level, static_cast<uint64_t>(hi - lo));
    }
  }
  const RasterSpec& s_;
  std::vector<VufEncoder>& enc_;
  int partW_;
};

class BitmapSink : public RowSink {
 public:
  BitmapSink(const RasterSpec& s, std::vector<uint8_t>& o) : s_(s), out_(o) {
    out_.assign(static_cast<size_t>(s.width) * s.height, 0);
  }
  uint64_t area = 0;
  void emptyRows(int count) override { y_ += count; }
  void row(int x0, int x1, const uint8_t* lv) override {
    uint8_t* dst = out_.data() + static_cast<size_t>(y_) * s_.width;
    for (int x = x0; x <= x1; ++x) {
      dst[x] = lv[x];
      area += lv[x];
    }
    ++y_;
  }

 private:
  const RasterSpec& s_;
  std::vector<uint8_t>& out_;
  int y_ = 0;
};

}  // namespace

uint64_t rasterizeToEncoders(const std::vector<Contour>& contours, const RasterSpec& spec,
                             std::vector<VufEncoder>& enc) {
  EncoderSink sink(spec, enc);
  scan(contours, spec, sink);
  return sink.area;
}

uint64_t rasterizeToBitmap(const std::vector<Contour>& contours, const RasterSpec& spec, std::vector<uint8_t>& out) {
  BitmapSink sink(spec, out);
  scan(contours, spec, sink);
  return sink.area;
}

}  // namespace rs
