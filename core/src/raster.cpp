#include "rs/raster.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace rs {

namespace {

struct Edge {
  double x0, y0, y1, dxdy;  // x0 is the x at y0; y0 < y1
  int dir;
};

class RowSink {
 public:
  virtual ~RowSink() = default;
  virtual void emptyRows(int count) = 0;
  // Non-empty row: `levels[x]` is valid for x in [x0, x1]; everything else is level 0.
  virtual void row(int x0, int x1, const uint8_t* levels) = 0;
};

std::vector<Edge> buildEdges(const std::vector<Contour>& contours, const RasterSpec& s) {
  const int W = s.width, H = s.height;
  std::vector<Edge> edges;
  for (const Contour& c : contours) {
    const size_t n = c.size();
    for (size_t i = 0; i < n; ++i) {
      const Vec2& a = c[i];
      const Vec2& b = c[(i + 1) % n];
      double ax = W * 0.5 + s.shiftX + (s.flipX ? -a.x : a.x) * s.pxPerMmX;
      double bx = W * 0.5 + s.shiftX + (s.flipX ? -b.x : b.x) * s.pxPerMmX;
      double ay = H * 0.5 + s.shiftY + (s.flipY ? a.y : -a.y) * s.pxPerMmY;
      double by = H * 0.5 + s.shiftY + (s.flipY ? b.y : -b.y) * s.pxPerMmY;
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
  std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });
  return edges;
}

// Pixel-centre sampling: a pixel is on when its centre lies inside the outline.
void scanBinary(const std::vector<Edge>& edges, const RasterSpec& s, RowSink& sink) {
  const int W = s.width, H = s.height;
  std::vector<uint8_t> levels(static_cast<size_t>(W), 0);
  std::vector<std::pair<double, int>> xs;
  std::vector<std::pair<int, int>> spans;
  std::vector<int> active;
  size_t next = 0;
  int y = 0, pendingEmpty = 0;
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
    const double ys = y + 0.5;
    while (next < edges.size() && edges[next].y0 <= ys) active.push_back(static_cast<int>(next++));
    active.erase(std::remove_if(active.begin(), active.end(), [&](int e) { return edges[static_cast<size_t>(e)].y1 <= ys; }),
                 active.end());
    xs.clear();
    for (int e : active) {
      const Edge& ed = edges[static_cast<size_t>(e)];
      xs.emplace_back(ed.x0 + (ys - ed.y0) * ed.dxdy, ed.dir);
    }
    std::sort(xs.begin(), xs.end());
    // the spans come in rising order and never overlap: each is filled at once
    spans.clear();
    int wind = 0;
    double start = 0;
    for (const auto& cx : xs) {
      const int prev = wind;
      wind += cx.second;
      if (prev == 0 && wind != 0) {
        start = cx.first;
      } else if (prev != 0 && wind == 0) {
        const double xa = std::max(0.0, start), xb = std::min<double>(W, cx.first);
        const int i0 = static_cast<int>(std::ceil(xa - 0.5)), i1 = static_cast<int>(std::ceil(xb - 0.5));
        if (i1 > i0) spans.emplace_back(i0, i1);
      }
    }
    if (spans.empty()) {
      ++pendingEmpty;
    } else {
      flushEmpty();
      const int minx = spans.front().first, maxx = spans.back().second - 1;
      std::memset(levels.data() + minx, 0, static_cast<size_t>(maxx - minx + 1));
      for (const auto& [a, b] : spans) std::memset(levels.data() + a, s.maxLevel, static_cast<size_t>(b - a));
      sink.row(minx, maxx, levels.data());
    }
    ++y;
  }
  flushEmpty();
}

// Exact area coverage by signed-area accumulation, one band of rows at a time (memory stays small).
void scanExact(const std::vector<Edge>& edges, const RasterSpec& s, RowSink& sink) {
  const int W = s.width, H = s.height;
  constexpr int kBand = 64;
  // The rows are cut into cells, and only the ones an edge went through are read and cleared: a band of a 16K screen
  // takes megabytes, and going over all of it on every core waited for the memory, not for the processor.
  constexpr int kCell = 64;
  const size_t cells = (static_cast<size_t>(W) + 2 + kCell - 1) / kCell, stride = cells * kCell;
  // kept by the thread from layer to layer: each row leaves them all zero, and new megabytes for every layer cost more
  // than drawing it
  thread_local std::vector<float> acc;
  thread_local std::vector<uint8_t> touched;
  if (acc.size() != stride * kBand) {
    acc.assign(stride * kBand, 0.f);
    touched.assign(cells * kBand, 0);
  }
  std::vector<int> rmin(kBand), rmax(kBand);
  std::vector<uint8_t> levels(static_cast<size_t>(W), 0);
  std::vector<size_t> active;
  size_t next = 0;
  int pendingEmpty = 0;
  auto flushEmpty = [&] {
    if (pendingEmpty) sink.emptyRows(pendingEmpty);
    pendingEmpty = 0;
  };
  // N gray levels = N-1 steps above black; a format that has fewer levels than that keeps all of its own.
  const int steps = s.grayLevels >= 2 && s.grayLevels - 1 < s.maxLevel ? s.grayLevels - 1 : 0;

  auto draw = [&](const Edge& e, int b0, int b1) {
    const double ya = std::max(e.y0, static_cast<double>(b0)), yb = std::min(e.y1, static_cast<double>(b1));
    if (yb <= ya) return;
    double x = e.x0 + (ya - e.y0) * e.dxdy;
    const int rowEnd = static_cast<int>(std::ceil(yb));
    for (int y = static_cast<int>(std::floor(ya)); y < rowEnd; ++y) {
      const double dy = std::min(static_cast<double>(y + 1), yb) - std::max(static_cast<double>(y), ya);
      if (dy <= 0) continue;
      const double xn = x + e.dxdy * dy;
      const double d = dy * e.dir;
      // Everything left of the image collapses onto column 0, everything right of it is dropped.
      const double xa = std::clamp(x, 0.0, static_cast<double>(W)), xb = std::clamp(xn, 0.0, static_cast<double>(W));
      x = xn;
      const double xlo = std::min(xa, xb), xhi = std::max(xa, xb);
      const int r = y - b0;
      float* a = &acc[static_cast<size_t>(r) * stride];
      const int x0i = static_cast<int>(std::floor(xlo)), x1i = static_cast<int>(std::ceil(xhi));
      rmin[static_cast<size_t>(r)] = std::min(rmin[static_cast<size_t>(r)], x0i);
      rmax[static_cast<size_t>(r)] = std::max(rmax[static_cast<size_t>(r)], std::max(x1i, x0i + 1));
      std::memset(&touched[static_cast<size_t>(r) * cells + static_cast<size_t>(x0i / kCell)], 1,
                  static_cast<size_t>(std::max(x1i, x0i + 1) / kCell - x0i / kCell + 1));
      if (x1i <= x0i + 1) {
        const double xmf = 0.5 * (xa + xb) - x0i;
        a[x0i] += static_cast<float>(d - d * xmf);
        a[x0i + 1] += static_cast<float>(d * xmf);
      } else {
        const double inv = 1.0 / (xhi - xlo);
        const double x0f = xlo - x0i;
        const double a0 = 0.5 * inv * (1 - x0f) * (1 - x0f);
        const double x1f = xhi - x1i + 1;
        const double am = 0.5 * inv * x1f * x1f;
        a[x0i] += static_cast<float>(d * a0);
        if (x1i == x0i + 2) {
          a[x0i + 1] += static_cast<float>(d * (1 - a0 - am));
        } else {
          const double a1 = inv * (1.5 - x0f);
          a[x0i + 1] += static_cast<float>(d * (a1 - a0));
          for (int xi = x0i + 2; xi < x1i - 1; ++xi) a[xi] += static_cast<float>(d * inv);
          const double a2 = a1 + (x1i - x0i - 3) * inv;
          a[x1i - 1] += static_cast<float>(d * (1 - a2 - am));
        }
        a[x1i] += static_cast<float>(d * am);
      }
    }
  };

  for (int b0 = 0; b0 < H; b0 += kBand) {
    const int b1 = std::min(H, b0 + kBand);
    while (next < edges.size() && edges[next].y0 < b1) active.push_back(next++);
    active.erase(std::remove_if(active.begin(), active.end(), [&](size_t e) { return edges[e].y1 <= b0; }), active.end());
    if (active.empty()) {
      if (next >= edges.size()) {
        pendingEmpty += H - b0;
        break;
      }
      pendingEmpty += b1 - b0;
      continue;
    }
    std::fill(rmin.begin(), rmin.end(), INT_MAX);
    std::fill(rmax.begin(), rmax.end(), -1);
    for (size_t e : active) draw(edges[e], b0, b1);

    for (int r = 0; r < b1 - b0; ++r) {
      const size_t ri = static_cast<size_t>(r);
      if (rmax[ri] < rmin[ri]) {
        ++pendingEmpty;
        continue;
      }
      float* a = &acc[ri * stride];
      uint8_t* hit = &touched[ri * cells];
      const int x0 = std::max(rmin[ri], 0), x1 = std::min(rmax[ri], W - 1);
      double run = 0;
      int first = -1, last = -1;
      for (int x = x0; x <= x1;) {
        run += a[x];
        const double cov = std::min(std::fabs(run), 1.0);
        int lv = static_cast<int>(cov * s.maxLevel + 0.5);
        if (steps > 0) lv = (static_cast<int>(cov * steps + 0.5) * s.maxLevel + steps / 2) / steps;
        int e = x + 1;  // no edge up to here: the level stays, inside a model as in the empty space between two
        for (uint64_t w[4]; e + 8 <= x1 + 1;) {
          if (!hit[e / kCell]) {
            e = std::min((e / kCell + 1) * kCell, x1 + 1);
            continue;
          }
          std::memcpy(w, a + e, sizeof w);
          if (w[0] | w[1] | w[2] | w[3]) break;
          e += 8;
        }
        std::memset(levels.data() + x, lv, static_cast<size_t>(e - x));
        if (lv) {
          if (first < 0) first = x;
          last = e - 1;
        }
        x = e;
      }
      for (size_t c = 0; c < cells; ++c)
        if (hit[c]) std::fill_n(a + c * kCell, kCell, 0.f);
      std::memset(hit, 0, cells);
      if (first < 0) {
        ++pendingEmpty;
      } else {
        flushEmpty();
        sink.row(first, last, levels.data());
      }
    }
  }
  flushEmpty();
}

void scan(const std::vector<Contour>& contours, const RasterSpec& s, RowSink& sink) {
  const std::vector<Edge> edges = buildEdges(contours, s);
  if (edges.empty()) {
    sink.emptyRows(s.height);
    return;
  }
  if (s.aa > 1) scanExact(edges, s, sink);
  else scanBinary(edges, s, sink);
}

// The rows of what is cut out of a layer, kept only where there is something.
class CutMask : public RowSink {
 public:
  struct Row {
    int x0 = 0;
    std::vector<uint8_t> levels;
  };
  explicit CutMask(int height) : rows(static_cast<size_t>(height)) {}
  std::vector<Row> rows;
  void emptyRows(int count) override { y_ += count; }
  void row(int x0, int x1, const uint8_t* lv) override {
    Row& r = rows[static_cast<size_t>(y_++)];
    r.x0 = x0;
    r.levels.assign(lv + x0, lv + x1 + 1);
  }

 private:
  int y_ = 0;
};

// Passes the rows of a layer on with the mask taken out of them.
class CutSink : public RowSink {
 public:
  CutSink(const RasterSpec& s, const CutMask& mask, RowSink& out)
      : s_(s), mask_(mask), out_(out), levels_(static_cast<size_t>(s.width), 0) {}
  void emptyRows(int count) override {
    out_.emptyRows(count);
    y_ += count;
  }
  void row(int x0, int x1, const uint8_t* lv) override {
    const CutMask::Row& m = mask_.rows[static_cast<size_t>(y_++)];
    if (m.levels.empty()) {
      out_.row(x0, x1, lv);
      return;
    }
    int first = -1, last = -1;
    const int mx0 = m.x0, mx1 = m.x0 + static_cast<int>(m.levels.size()) - 1;
    for (int x = x0; x <= x1; ++x) {
      int l = lv[x];
      if (x >= mx0 && x <= mx1) l = l * (s_.maxLevel - m.levels[static_cast<size_t>(x - mx0)]) / s_.maxLevel;
      levels_[static_cast<size_t>(x)] = static_cast<uint8_t>(l);
      if (l) {
        if (first < 0) first = x;
        last = x;
      }
    }
    if (first < 0) out_.emptyRows(1);
    else out_.row(first, last, levels_.data());
  }

 private:
  const RasterSpec& s_;
  const CutMask& mask_;
  RowSink& out_;
  std::vector<uint8_t> levels_;
  int y_ = 0;
};

// Gray scale: every level the layer has (its coverage) mapped into grayMin..grayMax of 255, through a table.
class GraySink : public RowSink {
 public:
  GraySink(const RasterSpec& s, RowSink& out) : out_(out), levels_(static_cast<size_t>(s.width), 0), map_(256, 0) {
    const double lo = s.grayMin * s.maxLevel / 255.0, hi = s.grayMax * s.maxLevel / 255.0;
    for (int l = 1; l <= s.maxLevel; ++l)
      map_[static_cast<size_t>(l)] = static_cast<uint8_t>(std::max(1.0, std::round(lo + (hi - lo) * l / s.maxLevel)));
  }
  void emptyRows(int count) override { out_.emptyRows(count); }
  void row(int x0, int x1, const uint8_t* lv) override {
    for (int x = x0; x <= x1; ++x) levels_[static_cast<size_t>(x)] = map_[lv[x]];
    out_.row(x0, x1, levels_.data());
  }

 private:
  RowSink& out_;
  std::vector<uint8_t> levels_, map_;
};

// A layer, with its gray scale when the spec asks for one.
void scanLayer(const std::vector<Contour>& contours, const RasterSpec& s, RowSink& sink) {
  if (s.grayMax <= 0 || s.aa <= 1) {
    scan(contours, s, sink);
    return;
  }
  GraySink gray(s, sink);
  scan(contours, s, gray);
}

void scanCut(const std::vector<Contour>& contours, const std::vector<Contour>* cuts, const RasterSpec& s, RowSink& sink) {
  if (!cuts || cuts->empty()) {
    scanLayer(contours, s, sink);
    return;
  }
  CutMask mask(s.height);
  scan(*cuts, s, mask);
  CutSink cut(s, mask, sink);
  scanLayer(contours, s, cut);
}

class EncoderSink : public RowSink {
 public:
  EncoderSink(const RasterSpec& s, const std::vector<RunEncoder*>& e) : s_(s), enc_(e), partW_(s.width / s.partitions) {}
  RasterStats stats;

  void emptyRows(int count) override {
    for (RunEncoder* e : enc_) e->put(0, static_cast<uint64_t>(count) * static_cast<uint64_t>(partW_));
  }
  void row(int x0, int x1, const uint8_t* lv) override {
    if (x0 > 0) run(0, 0, x0);
    int x = x0;
    while (x <= x1) {
      const uint8_t l = lv[x];
      int e = x + 1;
      const uint64_t same = 0x0101010101010101ULL * l;  // 32, then eight pixels of this level at a time first
      for (uint64_t w[4]; e + 32 <= x1 + 1 && (std::memcpy(w, lv + e, sizeof w),
                                               ((w[0] ^ same) | (w[1] ^ same) | (w[2] ^ same) | (w[3] ^ same)) == 0);)
        e += 32;
      for (uint64_t w; e + 8 <= x1 + 1 && (std::memcpy(&w, lv + e, 8), w == same);) e += 8;
      while (e <= x1 && lv[e] == l) ++e;
      run(l, x, e);
      stats.levelSum += static_cast<uint64_t>(l) * static_cast<uint64_t>(e - x);
      if (l) stats.nonzero += static_cast<uint64_t>(e - x);
      x = e;
    }
    if (x1 + 1 < s_.width) run(0, x1 + 1, s_.width);
  }

 private:
  void run(uint8_t level, int xa, int xb) {
    for (int p = xa / partW_; p <= (xb - 1) / partW_; ++p) {
      const int lo = std::max(xa, p * partW_), hi = std::min(xb, (p + 1) * partW_);
      enc_[static_cast<size_t>(p)]->put(level, static_cast<uint64_t>(hi - lo));
    }
  }
  const RasterSpec& s_;
  const std::vector<RunEncoder*>& enc_;
  int partW_;
};

class BitmapSink : public RowSink {
 public:
  BitmapSink(const RasterSpec& s, std::vector<uint8_t>& o) : s_(s), out_(o) {
    out_.assign(static_cast<size_t>(s.width) * static_cast<size_t>(s.height), 0);
  }
  uint64_t area = 0;
  void emptyRows(int count) override { y_ += count; }
  void row(int x0, int x1, const uint8_t* lv) override {
    uint8_t* dst = out_.data() + static_cast<size_t>(y_) * static_cast<size_t>(s_.width);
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

RasterStats rasterizeToEncoders(const std::vector<Contour>& contours, const RasterSpec& spec,
                                const std::vector<RunEncoder*>& enc, const std::vector<Contour>* cuts) {
  EncoderSink sink(spec, enc);
  scanCut(contours, cuts, spec, sink);
  return sink.stats;
}

uint64_t rasterizeToBitmap(const std::vector<Contour>& contours, const RasterSpec& spec, std::vector<uint8_t>& out,
                           const std::vector<Contour>* cuts) {
  BitmapSink sink(spec, out);
  scanCut(contours, cuts, spec, sink);
  return sink.area;
}

}  // namespace rs
