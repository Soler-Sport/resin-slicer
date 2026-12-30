#include "rs/supports.h"

#include <algorithm>
#include <memory>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "fs_path.h"
#include "json.h"
#include "rs/parallel.h"
#include "rs/raster.h"
#include "rs/slicer.h"

namespace rs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr double kPlateClearance = 0.3;  // points this close to the plate are carried by it
constexpr double kSafeDist = 0.3;        // extra clearance of a column from the model (Lychee: 0.3 mm)
constexpr double kMaxTipAngle = 60;      // tip axis from the vertical (Lychee: support.max_tip_angle)
thread_local int gRound = 10;            // segments of the round parts (set by supportMesh)

// --- catalog

SupportSize makeSize(const char* id, const char* name, double contact, double baseD, double baseH, double baseTipD) {
  SupportSize s;
  s.id = id;
  s.name = name;
  s.contactD = contact;
  s.baseD = baseD;
  s.baseH = baseH;
  s.baseTipContactD = contact;
  s.baseTipD = baseTipD;
  s.breakD = contact * 2;
  return s;
}

void readSize(const Json& j, SupportSize& s) {
  s.name = j.str("name", s.name);
  s.contactD = j.num("contactD", s.contactD);
  s.tipD = j.num("tipD", s.tipD);
  s.tipLength = j.num("tipLength", s.tipLength);
  s.columnD = j.num("columnD", s.columnD);
  s.baseD = j.num("baseD", s.baseD);
  s.baseH = j.num("baseH", s.baseH);
  s.baseTipContactD = j.num("baseTipContactD", s.baseTipContactD);
  s.baseTipD = j.num("baseTipD", s.baseTipD);
  s.baseTipLength = j.num("baseTipLength", s.baseTipLength);
  s.coneH = j.num("coneH", s.coneH);
  s.coneStart = j.num("coneStart", s.coneStart);
  s.breakD = j.num("breakD", s.breakD);
  s.penetration = j.num("penetration", s.penetration);
}

void readClasses(const Json* arr, std::array<SupportClass, 3>& c) {
  if (!arr || arr->type != Json::Arr) return;
  for (size_t i = 0; i < arr->a.size() && i < c.size(); ++i) {
    const Json& e = arr->a[i];
    c[i].from = e.num("from", c[i].from);
    c[i].spacing = e.num("spacing", c[i].spacing);
    c[i].size = e.str("size", c[i].size);
  }
}

void readPreset(const Json& j, AutoSupportPreset& p) {
  p.name = j.str("name", p.name);
  if (const Json* is = j.find("islands"); is && is->type == Json::Obj) {
    p.islands = is->boolean("enabled", p.islands);
    readClasses(is->find("classes"), p.islandClasses);
  }
  if (const Json* o = j.find("overhangs"); o && o->type == Json::Obj) {
    p.overhangs = o->boolean("enabled", p.overhangs);
    p.ignoreOverhangUnder = o->num("ignoreUnder", p.ignoreOverhangUnder);
    p.overhangMinArea = o->num("minArea", p.overhangMinArea);
    readClasses(o->find("classes"), p.overhangClasses);
  }
  if (const Json* s = j.find("secondary"); s && s->type == Json::Obj) {
    p.secondary = s->boolean("enabled", p.secondary);
    p.secondaryAngle = s->num("angle", p.secondaryAngle);
    if (const Json* arr = s->find("classes"); arr && arr->type == Json::Arr)
      for (size_t i = 0; i < arr->a.size() && i < p.secondaryClasses.size(); ++i) {
        const Json& e = arr->a[i];
        SecondaryClass& c = p.secondaryClasses[i];
        c.from = e.num("from", c.from);
        c.spacing = e.num("spacing", c.spacing);
        c.height = e.num("height", c.height);
        c.size = e.str("size", c.size);
      }
  }
  if (const Json* s = j.find("stabilization"); s && s->type == Json::Obj) {
    p.stabilization = s->boolean("enabled", p.stabilization);
    p.stabilizationDensity = s->num("density", p.stabilizationDensity);
    p.stabilizationMinArea = s->num("minArea", p.stabilizationMinArea);
    p.stabilizationAngle = s->num("angle", p.stabilizationAngle);
    p.stabilizationSize = s->str("size", p.stabilizationSize);
  }
  p.searchGround = j.num("searchGround", p.searchGround);
  p.onlyOnGround = j.boolean("onlyOnGround", p.onlyOnGround);
  p.autolift = j.boolean("autolift", p.autolift);
  p.liftHeight = j.num("liftHeight", p.liftHeight);
  if (const Json* l = j.find("learned"); l && l->type == Json::Obj) {
    p.learned = l->str("set", p.learned);
    p.learnedThreshold = l->num("threshold", p.learnedThreshold);
    p.learnedSpacing = l->num("spacing", p.learnedSpacing);
  }
  if (const Json* l = j.find("links"); l && l->type == Json::Obj) {
    p.joinTips = l->num("joinTips", p.joinTips);
    p.joinAngle = l->num("joinAngle", p.joinAngle);
    if (const Json* b = l->find("braces"); b && b->type == Json::Obj) {
      p.braces = b->boolean("enabled", true);
      p.brace.stepZ = b->num("step", p.brace.stepZ);
      p.brace.maxDistance = b->num("distance", p.brace.maxDistance);
      p.brace.neighbours = static_cast<int>(b->num("neighbours", p.brace.neighbours));
      p.brace.diameter = b->num("diameter", p.brace.diameter);
      p.brace.cross = b->boolean("cross", p.brace.cross);
      p.brace.ends = b->boolean("ends", p.brace.ends);
      p.brace.levels = static_cast<int>(b->num("levels", p.brace.levels));
      p.brace.gapZ = b->num("gap", p.brace.gapZ);
    }
  }
}

// --- geometry helpers

Vec3 normalized(const Vec3& v) {
  const double l = length(v);
  return l > 0 ? v * (1.0 / l) : Vec3{0, 0, -1};
}

// Two unit vectors perpendicular to the unit vector w, with u x v = w.
void basis(const Vec3& w, Vec3& u, Vec3& v) {
  const Vec3 a = std::fabs(w.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
  u = normalized(cross(a, w));
  v = cross(w, u);
}

// Triangles bucketed by their XY extent, for vertical rays and short segments against the model.
class TriGrid {
 public:
  // `cell` is the largest cell: a dense model gets smaller ones, so a cell holds a few triangles and not thousands.
  // The result of a query does not depend on the cell, only its speed does.
  TriGrid(const Mesh& m, double cell) : m_(m), cell_(cell) {
    box_ = m.bounds();
    const double area = (box_.mx.x - box_.mn.x) * (box_.mx.y - box_.mn.y);
    constexpr double kMostCells = 4e6, kSmallestCell = 0.05;
    if (area > 0 && !m.t.empty()) {
      const double dense = std::sqrt(area * 8.0 / static_cast<double>(m.t.size()));
      cell_ = std::clamp(dense, std::max(kSmallestCell, std::sqrt(area / kMostCells)), std::max(cell, kSmallestCell));
    }
    // a few huge triangles over fine cells must not fill the memory: then the cells grow until the list fits
    constexpr uint64_t kMostEntries = 300000000;
    const size_t nt = m.t.size();
    struct Cells {
      int x0, x1, y0, y1;
    };
    std::vector<Cells> cells(nt);
    for (;;) {
      nx_ = std::max(1, static_cast<int>(std::ceil((box_.mx.x - box_.mn.x) / cell_)) + 1);
      ny_ = std::max(1, static_cast<int>(std::ceil((box_.mx.y - box_.mn.y) / cell_)) + 1);
      std::atomic<uint64_t> entries{0};
      parallelFor(nt, 50000, [&](size_t lo, size_t hi) {
        uint64_t e = 0;
        for (size_t i = lo; i < hi; ++i) {
          const Vec3 &a = m.v[m.t[i].a], &b = m.v[m.t[i].b], &c = m.v[m.t[i].c];
          Cells& k = cells[i];
          k = {cx(std::min({a.x, b.x, c.x})), cx(std::max({a.x, b.x, c.x})), cy(std::min({a.y, b.y, c.y})), cy(std::max({a.y, b.y, c.y}))};
          e += static_cast<uint64_t>(k.x1 - k.x0 + 1) * static_cast<uint64_t>(k.y1 - k.y0 + 1);
        }
        entries += e;
      });
      if (entries <= kMostEntries || cell_ >= cell) break;  // at the largest cell the list is what it is
      cell_ = std::min(cell_ * 2, cell);
    }
    // On all cores: every block of grid rows counts, then fills, its own cells, taking the triangles in their
    // order, so the lists are the same whatever the number of threads.
    std::vector<uint32_t> counts(static_cast<size_t>(nx_) * ny_ + 1, 0);
    const size_t blocks = std::min<size_t>(static_cast<size_t>(ny_), static_cast<size_t>(maxThreads()) * 4);
    auto byRows = [&](auto&& visit) {
      parallelFor(blocks, 1, [&](size_t b0, size_t b1) {
        const int r0 = static_cast<int>(b0 * static_cast<size_t>(ny_) / blocks), r1 = static_cast<int>(b1 * static_cast<size_t>(ny_) / blocks);
        for (uint32_t i = 0; i < nt; ++i) {
          const Cells& k = cells[i];
          for (int y = std::max(k.y0, r0); y <= std::min(k.y1, r1 - 1); ++y)
            for (int x = k.x0; x <= k.x1; ++x) visit(static_cast<size_t>(y) * nx_ + x, i);
        }
      });
    };
    byRows([&](size_t c, uint32_t) { ++counts[c + 1]; });
    for (size_t i = 1; i < counts.size(); ++i) counts[i] += counts[i - 1];
    start_ = counts;
    items_.resize(counts.back());
    byRows([&](size_t c, uint32_t i) { items_[counts[c]++] = i; });
    normal_.resize(nt);
    parallelFor(nt, 50000, [&](size_t lo, size_t hi) {
      for (size_t i = lo; i < hi; ++i) {
        const Vec3 &a = m.v[m.t[i].a], &b = m.v[m.t[i].b], &c = m.v[m.t[i].c];
        normal_[i] = normalized(cross(b - a, c - a));
      }
    });
  }

  // The triangles of the columns of cells within r of p seen from above (some of them more than once).
  template <class Visit>
  void around(const Vec3& p, double r, Visit visit) const {
    const int x0 = cx(p.x - r), x1 = cx(p.x + r), y1 = cy(p.y + r);
    for (int y = cy(p.y - r); y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
        for (uint32_t i : cellAt(x, y)) visit(i);
  }

  const Vec3& normal(int tri) const { return normal_[static_cast<size_t>(tri)]; }

  // The nearest surface crossed by the vertical line through (x, y) below z (dir -1) or above it (dir +1), among
  // the first `limit` triangles (the model, when the supports were appended after it).
  bool vertical(double x, double y, double z, int dir, double& hitZ, int* tri = nullptr, size_t limit = SIZE_MAX) const {
    if (x < box_.mn.x || x > box_.mx.x || y < box_.mn.y || y > box_.mx.y) return false;
    bool found = false;
    for (uint32_t i : cellAt(cx(x), cy(y))) {
      if (i >= limit) continue;
      const Tri& t = m_.t[i];
      const Vec3 &a = m_.v[t.a], &b = m_.v[t.b], &c = m_.v[t.c];
      const double d = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
      if (std::fabs(d) < 1e-14) continue;
      const double l1 = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / d;
      const double l2 = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / d;
      if (l1 < -1e-9 || l2 < -1e-9 || l1 + l2 > 1 + 1e-9) continue;
      const double hz = a.z + l1 * (b.z - a.z) + l2 * (c.z - a.z);
      if (dir < 0 ? hz >= z : hz <= z) continue;
      if (!found || (dir < 0 ? hz > hitZ : hz < hitZ)) {
        hitZ = hz;
        if (tri) *tri = static_cast<int>(i);
        found = true;
      }
    }
    return found;
  }

  // Whether p lies inside the solid: the winding number of an upward ray (each crossing counts by the side the
  // face looks to), so shells that overlap each other count as one solid.
  bool inside(const Vec3& p) const {
    const double x = p.x + 1.3e-5, y = p.y + 0.7e-5;  // off the edges a point on a corner would hit twice
    if (x < box_.mn.x || x > box_.mx.x || y < box_.mn.y || y > box_.mx.y) return false;
    int winding = 0;
    for (uint32_t i : cellAt(cx(x), cy(y))) {
      const Tri& t = m_.t[i];
      const Vec3 &a = m_.v[t.a], &b = m_.v[t.b], &c = m_.v[t.c];
      const double d = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
      if (std::fabs(d) < 1e-14) continue;
      const double l1 = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / d;
      const double l2 = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / d;
      if (l1 < 0 || l2 < 0 || l1 + l2 > 1) continue;
      if (a.z + l1 * (b.z - a.z) + l2 * (c.z - a.z) <= p.z) continue;
      winding += d > 0 ? 1 : -1;  // counter-clockwise from above = the face looks up
    }
    return winding != 0;
  }

  // Whether the segment a-b crosses the model surface.
  bool segmentHits(const Vec3& a, const Vec3& b) const {
    const Vec3 dir = b - a;
    auto cellHits = [&](int x, int y) {
      for (uint32_t i : cellAt(x, y)) {
        const Tri& t = m_.t[i];
        const Vec3 &p0 = m_.v[t.a], &p1 = m_.v[t.b], &p2 = m_.v[t.c];
        const Vec3 e1 = p1 - p0, e2 = p2 - p0, h = cross(dir, e2);
        const double det = dot(e1, h);
        if (std::fabs(det) < 1e-14) continue;
        const double f = 1.0 / det;
        const Vec3 s = a - p0;
        const double u = f * dot(s, h);
        if (u < 0 || u > 1) continue;
        const Vec3 q = cross(s, e1);
        const double v = f * dot(dir, q);
        if (v < 0 || u + v > 1) continue;
        const double tt = f * dot(e2, q);
        if (tt > 1e-9 && tt < 1 - 1e-9) return true;
      }
      return false;
    };
    // Only the cells the segment passes over, seen from above: a triangle it crosses lies in one of them (each
    // triangle is in every cell its bounds reach). The box of cells around a slanted segment held hundreds more.
    // The walk runs on the part of the segment inside the grid box: from outside, the clamped cell and the real
    // point disagree and cells would be skipped. A triangle outside the box does not exist, so the rest needs none.
    double t0 = 0, t1 = 1;
    for (int k = 0; k < 2; ++k) {
      const double p = k ? a.y : a.x, d = k ? dir.y : dir.x, lo = k ? box_.mn.y : box_.mn.x, hi = k ? box_.mx.y : box_.mx.x;
      if (d == 0) {
        if (p < lo || p > hi) return false;
        continue;
      }
      t0 = std::max(t0, std::min((lo - p) / d, (hi - p) / d));
      t1 = std::min(t1, std::max((lo - p) / d, (hi - p) / d));
    }
    if (t0 > t1) return false;
    const Vec3 wa = a + dir * t0, wb = a + dir * t1;
    // rounding can put the entry a hair below the box: floor would then say cell -1 where cx/cy say 0, and skip a row
    const double x0 = std::max(0.0, (wa.x - box_.mn.x) / cell_), y0 = std::max(0.0, (wa.y - box_.mn.y) / cell_);
    const double dx = (wb.x - box_.mn.x) / cell_ - x0, dy = (wb.y - box_.mn.y) / cell_ - y0;
    int ix = cx(wa.x), iy = cy(wa.y);
    const int jx = cx(wb.x), jy = cy(wb.y), sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1;
    constexpr double kNever = 1e300;
    const double stepX = dx != 0 ? 1 / std::fabs(dx) : kNever, stepY = dy != 0 ? 1 / std::fabs(dy) : kNever;
    double nextX = dx != 0 ? (std::floor(x0) + (sx > 0 ? 1 : 0) - x0) / dx : kNever;
    double nextY = dy != 0 ? (std::floor(y0) + (sy > 0 ? 1 : 0) - y0) / dy : kNever;
    for (int guard = 0; guard <= nx_ + ny_ + 2; ++guard) {
      if (cellHits(ix, iy)) return true;
      if (ix == jx && iy == jy) break;
      if (std::fabs(nextX - nextY) < 1e-12) {  // through a corner: the two cells beside it as well
        if (cellHits(std::clamp(ix + sx, 0, nx_ - 1), iy) || cellHits(ix, std::clamp(iy + sy, 0, ny_ - 1))) return true;
      }
      if (nextX < nextY) {
        nextX += stepX;
        ix = std::clamp(ix + sx, 0, nx_ - 1);
      } else {
        nextY += stepY;
        iy = std::clamp(iy + sy, 0, ny_ - 1);
      }
    }
    return false;
  }

 private:
  int cx(double x) const { return std::clamp(static_cast<int>((x - box_.mn.x) / cell_), 0, nx_ - 1); }
  int cy(double y) const { return std::clamp(static_cast<int>((y - box_.mn.y) / cell_), 0, ny_ - 1); }

  struct Items {
    const uint32_t* first;
    const uint32_t* last;
    const uint32_t* begin() const { return first; }
    const uint32_t* end() const { return last; }
  };
  Items cellAt(int x, int y) const {
    const size_t c = static_cast<size_t>(y) * nx_ + x;
    return {items_.data() + start_[c], items_.data() + start_[c + 1]};
  }

  const Mesh& m_;
  double cell_;
  Box box_;
  int nx_ = 1, ny_ = 1;
  std::vector<uint32_t> start_, items_;  // the triangles of cell c are items_[start_[c] .. start_[c + 1])
  std::vector<Vec3> normal_;
};

// Points kept apart by a minimum distance (3D). A query of radius r looks into a grid whose cells are at least r
// wide, so only the 27 cells around the point can hold a closer one; one such grid is kept per cell size asked for
// (the passes use a few radii), filled from the points so far when first needed. The answers are exactly those of
// comparing with every point.
class PointSet {
 public:
  explicit PointSet(double minCell) : minCell_(minCell) {}
  // Whether a stored point lies closer than r to p.
  bool near(const Vec3& p, double r) const {
    if (all_.size() <= 32) {  // a handful: comparing with each is quicker than any lookup
      for (const Vec3& q : all_)
        if (length(q - p) < r) return true;
      return false;
    }
    const Grid& g = gridFor(r);
    // only the cells the box of radius r around p reaches: mostly 8 of the 27
    for (long long z = idx(p.z - r, g.cell); z <= idx(p.z + r, g.cell); ++z)
      for (long long y = idx(p.y - r, g.cell); y <= idx(p.y + r, g.cell); ++y)
        for (long long x = idx(p.x - r, g.cell); x <= idx(p.x + r, g.cell); ++x) {
          auto it = g.map.find(pack(x, y, z));
          if (it == g.map.end()) continue;
          for (uint32_t k : it->second)
            if (length(all_[k] - p) < r) return true;
        }
    return false;
  }
  void add(const Vec3& p) {
    all_.push_back(p);
    for (Grid& g : grids_) put(g, static_cast<uint32_t>(all_.size() - 1));
  }

 private:
  struct Grid {
    double cell;
    std::unordered_map<long long, std::vector<uint32_t>> map;
  };
  static long long idx(double v, double cell) { return static_cast<long long>(std::floor(v / cell)); }
  static long long pack(long long x, long long y, long long z) {
    return ((x & 0x1FFFFF) << 42) | ((y & 0x1FFFFF) << 21) | (z & 0x1FFFFF);
  }
  void put(Grid& g, uint32_t k) const {
    const Vec3& q = all_[k];
    g.map[pack(idx(q.x, g.cell), idx(q.y, g.cell), idx(q.z, g.cell))].push_back(k);
  }
  // The grid with the smallest cell (minCell doubled as often as needed) that is not narrower than r.
  const Grid& gridFor(double r) const {
    double cell = minCell_;
    while (cell < r) cell *= 2;
    for (const Grid& g : grids_)
      if (g.cell == cell) return g;
    grids_.push_back({cell, {}});
    for (uint32_t k = 0; k < all_.size(); ++k) put(grids_.back(), k);
    return grids_.back();
  }
  double minCell_;
  std::vector<Vec3> all_;
  mutable std::deque<Grid> grids_;  // deque: a new grid leaves the references to the others valid
};

const SupportClass& classFor(const std::array<SupportClass, 3>& c, double value) {
  size_t k = 0;
  for (size_t i = 1; i < c.size(); ++i)
    if (value >= c[i].from) k = i;
  return c[k];
}

SupportSize sizeOf(const SupportCatalog& cat, const std::string& id) {
  if (const SupportSize* s = cat.size(id)) return *s;
  return cat.sizes.empty() ? SupportSize{} : cat.sizes.front();
}

// --- islands: parts of a layer that touch nothing of the layer below

struct IslandHit {
  int layer;
  std::vector<SupportPoint> points;
};

// The set runs of a layer, collected from the run stream of the scan (one strip, levels 0 or 1).
struct IslandRun {
  int y, x0, x1;
};
class RunCollector : public RunEncoder {
 public:
  RunCollector(int width, std::vector<IslandRun>& out) : w_(static_cast<uint64_t>(width)), out_(out) {}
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
  std::vector<IslandRun>& out_;
};

void findIslands(const Mesh& m, const TriGrid& grid, const AutoSupportPreset& preset, const SupportCatalog& cat,
                 double h, SupportControl* ctl, std::vector<SupportPoint>& out) {
  const Box box = m.bounds();
  if (!box.valid() || h <= 0) return;
  const double px = std::clamp(std::max(box.size().x, box.size().y) / 1000.0, 0.05, 0.25);
  const int W = static_cast<int>(std::ceil(box.size().x / px)) + 3;
  const int H = static_cast<int>(std::ceil(box.size().y / px)) + 3;
  const double x0 = box.mn.x - px, y0 = box.mn.y - px;
  RasterSpec spec;
  spec.width = W;
  spec.height = H;
  spec.maxLevel = 1;
  spec.pxPerMmX = spec.pxPerMmY = 1.0 / px;
  spec.flipY = true;  // row r is y0 + (r + 0.5) px
  spec.shiftX = -W * 0.5 - x0 / px;
  spec.shiftY = -H * 0.5 - y0 / px;

  const int layers = MeshSlicer::layerCountFor(box.mx.z, h);
  const int first = std::max(0, static_cast<int>(std::floor(box.mn.z / h)) - 1);
  if (layers <= first) return;
  MeshSlicer slicer(m, h, layers);

  int threads = ctl && ctl->threads > 0 ? ctl->threads : static_cast<int>(std::thread::hardware_concurrency());
  const int span = layers - first;
  threads = std::clamp(std::min(threads, span / 8), 1, 64);
  std::vector<std::vector<IslandHit>> found(static_cast<size_t>(threads));
  std::atomic<int> done{0};
  std::mutex progressMutex;

  auto work = [&](int t) {
    const int a = first + span * t / threads, b = first + span * (t + 1) / threads;
    std::vector<Contour> contours;
    std::vector<IslandRun> prev, runs;  // the set runs of the layer below and of this one, in row order
    std::vector<int> stack, pixels, parent, roots, members;
    std::vector<char> touch;
    std::vector<uint8_t> boxPx;  // one island over its bounding box: 1 set, 2 reached
    auto root = [&](int i) {
      while (parent[static_cast<size_t>(i)] != i) {
        parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
        i = parent[static_cast<size_t>(i)];
      }
      return i;
    };
    // a layer as runs straight from the scan: no full-size image to clear, fill and read again
    auto raster = [&](int layer, std::vector<IslandRun>& out) {
      contours.clear();
      out.clear();
      if (layer >= 0) slicer.slice(layer, contours);
      if (contours.empty()) return;
      RunCollector collect(W, out);
      rasterizeToEncoders(contours, spec, {&collect});
    };
    raster(a - 1, prev);
    for (int layer = a; layer < b; ++layer) {
      if (ctl && ctl->cancel) return;
      raster(layer, runs);
      const double zLayer = (layer + 0.5) * h;
      // A part is an island when none of its pixels is set on the layer below. The parts are found on the runs
      // (8-connected); only islands are flooded pixel by pixel, from their first pixel in row order.
      parent.resize(runs.size());
      std::iota(parent.begin(), parent.end(), 0);
      touch.assign(runs.size(), 0);
      size_t j = 0;  // the run below: both lists go in row order and the runs of a row do not overlap
      for (size_t i = 0; i < runs.size(); ++i) {
        const IslandRun& r = runs[i];
        while (j < prev.size() && (prev[j].y < r.y || (prev[j].y == r.y && prev[j].x1 < r.x0))) ++j;
        touch[i] = j < prev.size() && prev[j].y == r.y && prev[j].x0 <= r.x1;
      }
      // join with the runs of the row above that touch these, diagonals included
      size_t aboveStart = 0, aboveEnd = 0;
      for (size_t rowStart = 0; rowStart < runs.size();) {
        const int y = runs[rowStart].y;
        size_t rowEnd = rowStart;
        while (rowEnd < runs.size() && runs[rowEnd].y == y) ++rowEnd;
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
      roots.resize(runs.size());
      for (size_t i = 0; i < runs.size(); ++i) {
        roots[i] = root(static_cast<int>(i));  // the smallest run of the part: its first in row order
        if (touch[i]) touch[static_cast<size_t>(roots[i])] = 1;
      }
      // the runs of the islands, island by island in the order of their first runs
      members.clear();
      for (size_t i = 0; i < runs.size(); ++i)
        if (!touch[static_cast<size_t>(roots[i])]) members.push_back(static_cast<int>(i));
      std::stable_sort(members.begin(), members.end(), [&](int p, int q) { return roots[static_cast<size_t>(p)] < roots[static_cast<size_t>(q)]; });
      for (size_t g = 0; g < members.size();) {
        const int r = roots[static_cast<size_t>(members[g])];
        size_t e = g;
        int bx0 = W, bx1 = -1, by0 = H, by1 = -1;
        for (; e < members.size() && roots[static_cast<size_t>(members[e])] == r; ++e) {
          const IslandRun& run = runs[static_cast<size_t>(members[e])];
          bx0 = std::min(bx0, run.x0);
          bx1 = std::max(bx1, run.x1);
          by0 = std::min(by0, run.y);
          by1 = std::max(by1, run.y);
        }
        const int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
        boxPx.assign(static_cast<size_t>(bw) * bh, 0);
        for (size_t k = g; k < e; ++k) {
          const IslandRun& run = runs[static_cast<size_t>(members[k])];
          std::memset(boxPx.data() + static_cast<size_t>(run.y - by0) * bw + (run.x0 - bx0), 1, static_cast<size_t>(run.x1 - run.x0 + 1));
        }
        g = e;
        // flood the island from its first pixel, in the same order as over the whole image
        const IslandRun& firstRun = runs[static_cast<size_t>(r)];
        pixels.clear();
        stack.assign(1, (firstRun.y - by0) * bw + (firstRun.x0 - bx0));
        boxPx[static_cast<size_t>(stack[0])] = 2;
        while (!stack.empty()) {
          const int lp = stack.back();
          stack.pop_back();
          const int x = lp % bw, y = lp / bw;
          pixels.push_back((y + by0) * W + (x + bx0));
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              const int nx = x + dx, ny = y + dy;
              if (nx < 0 || ny < 0 || nx >= bw || ny >= bh) continue;
              const int q = ny * bw + nx;
              if (boxPx[static_cast<size_t>(q)] == 1) {
                boxPx[static_cast<size_t>(q)] = 2;
                stack.push_back(q);
              }
            }
        }
        // points over the island: the pixel nearest its centre first, then every `spacing` mm
        const double area = pixels.size() * px * px;
        const SupportClass& cls = classFor(preset.islandClasses, area);
        const SupportSize size = sizeOf(cat, cls.size);
        double sx = 0, sy = 0;
        for (int p : pixels) {
          sx += p % W;
          sy += p / W;
        }
        sx /= pixels.size();
        sy /= pixels.size();
        int ref = pixels.front();
        double best = 1e300;
        for (int p : pixels) {
          const double d = (p % W - sx) * (p % W - sx) + (p / W - sy) * (p / W - sy);
          if (d < best) {
            best = d;
            ref = p;
          }
        }
        std::vector<int> chosen{ref};
        const double sp = std::max(cls.spacing, px) / px;  // in pixels
        const int step = std::max(1, static_cast<int>(sp / 3));
        for (int p : pixels) {
          const int x = p % W, y = p / W;
          if (x % step || y % step) continue;
          bool ok = true;
          for (int c : chosen) {
            const double dx = c % W - x, dy = c / W - y;
            if (dx * dx + dy * dy < sp * sp) {
              ok = false;
              break;
            }
          }
          if (ok) chosen.push_back(p);
        }
        IslandHit hit{layer, {}};
        for (int c : chosen) {
          const double x = x0 + (c % W + 0.5) * px, y = y0 + (c / W + 0.5) * px;
          double hz = 0;
          int tri = -1;
          if (!grid.vertical(x, y, zLayer, -1, hz, &tri) || zLayer - hz > 2.5 * h) continue;
          if (hz < kPlateClearance) continue;
          Vec3 n = grid.normal(tri);
          if (n.z > -0.2) n = {0, 0, -1};
          hit.points.push_back({{x, y, hz}, n, SupportKind::Island, size});
        }
        if (!hit.points.empty()) found[static_cast<size_t>(t)].push_back(std::move(hit));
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

  std::vector<IslandHit> all;
  for (auto& f : found)
    for (auto& hit : f) all.push_back(std::move(hit));
  std::stable_sort(all.begin(), all.end(), [](const IslandHit& a, const IslandHit& b) { return a.layer < b.layer; });
  for (auto& hit : all)
    for (auto& p : hit.points) out.push_back(std::move(p));
}

// --- surface regions: overhangs and stabilization

// Groups the triangles for which `want` holds into regions joined by shared edges.
std::vector<std::vector<int>> regions(const Mesh& m, const std::vector<char>& want) {
  std::vector<int> parent(m.t.size());
  std::iota(parent.begin(), parent.end(), 0);
  auto find = [&](int i) {
    while (parent[static_cast<size_t>(i)] != i) {
      parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
      i = parent[static_cast<size_t>(i)];
    }
    return i;
  };
  // all sides of the wanted triangles, sorted: triangles sharing an edge end up next to each other
  std::vector<size_t> at(m.t.size() + 1, 0);  // where the sides of each wanted triangle go
  for (size_t i = 0; i < m.t.size(); ++i) at[i + 1] = at[i] + (want[i] ? 3 : 0);
  std::vector<std::pair<unsigned long long, int>> sides(at.back());
  parallelFor(m.t.size(), 50000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) {
      if (!want[i]) continue;
      const uint32_t v[3] = {m.t[i].a, m.t[i].b, m.t[i].c};
      for (int e = 0; e < 3; ++e) {
        const uint32_t p = std::min(v[e], v[(e + 1) % 3]), q = std::max(v[e], v[(e + 1) % 3]);
        sides[at[i] + static_cast<size_t>(e)] = {(static_cast<unsigned long long>(p) << 32) | q, static_cast<int>(i)};
      }
    }
  });
  parallelSort(sides, [](const std::pair<unsigned long long, int>& a, const std::pair<unsigned long long, int>& b) { return a < b; });
  for (size_t s = 1; s < sides.size(); ++s)
    if (sides[s].first == sides[s - 1].first) parent[static_cast<size_t>(find(sides[s].second))] = find(sides[s - 1].second);
  std::vector<int> index(m.t.size(), -1);  // region of each root
  std::vector<std::vector<int>> r;
  for (size_t i = 0; i < m.t.size(); ++i) {
    if (!want[i]) continue;
    int& k = index[static_cast<size_t>(find(static_cast<int>(i)))];
    if (k < 0) {
      k = static_cast<int>(r.size());
      r.emplace_back();
    }
    r[static_cast<size_t>(k)].push_back(static_cast<int>(i));
  }
  return r;
}

double triArea(const Mesh& m, int i) {
  const Tri& t = m.t[static_cast<size_t>(i)];
  return 0.5 * length(cross(m.v[t.b] - m.v[t.a], m.v[t.c] - m.v[t.a]));
}

// Candidate points spread over the region's triangles about `spacing` / 3 apart, lowest first.
std::vector<std::pair<Vec3, int>> candidates(const Mesh& m, const std::vector<int>& tris, double spacing) {
  const double cellArea = (spacing / 3) * (spacing / 3);
  // the points of each triangle at their own place in the list: made on all cores in the same order as one by one
  std::vector<size_t> at(tris.size() + 1, 0);
  for (size_t j = 0; j < tris.size(); ++j)
    at[j + 1] = at[j] + 2 + static_cast<size_t>(std::min(4000.0, triArea(m, tris[j]) / cellArea));
  std::vector<std::pair<Vec3, int>> c(at.back());
  parallelFor(tris.size(), 2000, [&](size_t lo, size_t hi) {
    for (size_t j = lo; j < hi; ++j) {
      const int i = tris[j];
      const Tri& t = m.t[static_cast<size_t>(i)];
      const Vec3 &a = m.v[t.a], &b = m.v[t.b], &cc = m.v[t.c];
      // the lowest corner always (local minima need a point), the centre, then an even spread (R2 sequence)
      const Vec3* low = &a;
      if (b.z < low->z) low = &b;
      if (cc.z < low->z) low = &cc;
      size_t o = at[j];
      c[o++] = {*low, i};
      c[o++] = {(a + b + cc) * (1.0 / 3), i};
      for (int k = 1; o < at[j + 1]; ++k) {
        double u = std::fmod(0.5 + k * 0.7548776662466927, 1.0), v = std::fmod(0.5 + k * 0.5698402909980532, 1.0);
        if (u + v > 1) {
          u = 1 - u;
          v = 1 - v;
        }
        c[o++] = {a + (b - a) * u + (cc - a) * v, i};
      }
    }
  });
  // lowest first, equal heights in the order made (as a stable sort would leave them), sorted on all cores
  std::vector<std::pair<double, uint32_t>> order(c.size());
  for (size_t k = 0; k < c.size(); ++k) order[k] = {c[k].first.z, static_cast<uint32_t>(k)};
  parallelSort(order, [](const std::pair<double, uint32_t>& a, const std::pair<double, uint32_t>& b) { return a < b; });
  std::vector<std::pair<Vec3, int>> sorted(c.size());
  for (size_t k = 0; k < order.size(); ++k) sorted[k] = c[order[k].second];
  return sorted;
}

// Appends a closed frustum from a (radius ra) to b (radius rb).
void addFrustum(Mesh& m, const Vec3& a, const Vec3& b, double ra, double rb) {
  if (length(b - a) < 1e-6) return;
  const Vec3 w = normalized(b - a);
  Vec3 u, v;
  basis(w, u, v);
  const uint32_t o = static_cast<uint32_t>(m.v.size());
  const int kRound = gRound;
  for (int i = 0; i < kRound; ++i) {
    const double t = 2 * kPi * i / kRound;
    const Vec3 dir = u * std::cos(t) + v * std::sin(t);
    m.v.push_back(a + dir * ra);
    m.v.push_back(b + dir * rb);
  }
  const uint32_t ca = static_cast<uint32_t>(m.v.size()), cb = ca + 1;
  m.v.push_back(a);
  m.v.push_back(b);
  for (uint32_t i = 0; i < kRound; ++i) {
    const uint32_t a0 = o + 2 * i, b0 = a0 + 1, a1 = o + 2 * ((i + 1) % kRound), b1 = a1 + 1;
    m.t.push_back({a0, a1, b1});
    m.t.push_back({a0, b1, b0});
    m.t.push_back({ca, a1, a0});
    m.t.push_back({cb, b0, b1});
  }
}

// Appends a closed low-poly sphere.
void addSphere(Mesh& m, const Vec3& c, double r) {
  const int kRound = gRound, rings = std::max(5, kRound / 2);
  const uint32_t o = static_cast<uint32_t>(m.v.size());
  m.v.push_back(c + Vec3{0, 0, -r});
  for (int j = 1; j < rings; ++j) {
    const double phi = kPi * j / rings - kPi / 2;
    for (int i = 0; i < kRound; ++i) {
      const double t = 2 * kPi * i / kRound;
      m.v.push_back(c + Vec3{r * std::cos(phi) * std::cos(t), r * std::cos(phi) * std::sin(t), r * std::sin(phi)});
    }
  }
  const uint32_t top = static_cast<uint32_t>(m.v.size());
  m.v.push_back(c + Vec3{0, 0, r});
  auto at = [&](int ring, int i) { return o + 1 + static_cast<uint32_t>((ring - 1) * kRound + (i % kRound)); };
  for (int i = 0; i < kRound; ++i) {
    m.t.push_back({o, at(1, i + 1), at(1, i)});
    m.t.push_back({top, at(rings - 1, i), at(rings - 1, i + 1)});
  }
  for (int j = 1; j < rings - 1; ++j)
    for (int i = 0; i < kRound; ++i) {
      m.t.push_back({at(j, i), at(j, i + 1), at(j + 1, i + 1)});
      m.t.push_back({at(j, i), at(j + 1, i + 1), at(j + 1, i)});
    }
}

}  // namespace

bool segmentCrossesMesh(const Mesh& m, const Vec3& a, const Vec3& b, double cell) {
  return TriGrid(m, cell).segmentHits(a, b);
}

const SupportSize* SupportCatalog::size(const std::string& id) const {
  for (const SupportSize& s : sizes)
    if (s.id == id) return &s;
  return nullptr;
}

const AutoSupportPreset* SupportCatalog::preset(const std::string& id) const {
  for (const AutoSupportPreset& p : presets)
    if (p.id == id) return &p;
  return nullptr;
}

SupportCatalog defaultSupportCatalog() {
  SupportCatalog c;
  c.sizes.push_back(makeSize("spl0", "Light", 0.24, 5, 0.25, 1.0));
  c.sizes.push_back(makeSize("spl1", "Medium", 0.3, 5.5, 0.275, 1.1));
  c.sizes.push_back(makeSize("spl2", "Heavy", 0.4, 6.5, 0.325, 1.3));
  c.sizes.push_back(makeSize("spl3", "Stabilization Ultra Light", 0.18, 4.5, 0.225, 0.9));
  SupportSize pillar = makeSize("spl4", "Interior Pillar", 1, 5, 0.25, 1);
  pillar.tipD = pillar.columnD = 1;
  pillar.tipLength = pillar.baseTipLength = 1;
  c.sizes.push_back(pillar);

  AutoSupportPreset d;
  d.id = "asp0";
  d.name = "Default";
  d.islandClasses = {SupportClass{0, 1.3, "spl0"}, SupportClass{2.4, 1.5, "spl1"}, SupportClass{3.2, 1.8, "spl2"}};
  d.ignoreOverhangUnder = 40;
  d.overhangMinArea = 1.7;
  d.overhangClasses = {SupportClass{0, 3.3, "spl0"}, SupportClass{1000, 2.55, "spl1"}, SupportClass{2000, 1.8, "spl2"}};
  d.stabilizationSize = "spl3";
  d.secondary = true;  // as Lychee's Default
  c.presets.push_back(d);

  AutoSupportPreset in;
  in.id = "asp1";
  in.name = "Interior";
  in.islandClasses = {SupportClass{0, 1.4, "spl4"}, SupportClass{5, 1.4, "spl4"}, SupportClass{10, 3, "spl4"}};
  in.ignoreOverhangUnder = 35;
  in.overhangMinArea = 8.84;
  in.overhangClasses = {SupportClass{0, 10, "spl4"}, SupportClass{1600, 7, "spl4"}, SupportClass{3200, 4, "spl4"}};
  in.stabilization = false;
  in.stabilizationDensity = 10;
  in.stabilizationMinArea = 10;
  in.stabilizationAngle = 20;
  in.stabilizationSize = "spl4";
  in.secondaryClasses = {SecondaryClass{0.1, 1.8, 1.8, "spl4"}, SecondaryClass{10, 1.8, 3, "spl4"},
                         SecondaryClass{200, 1.8, 3, "spl4"}};
  in.searchGround = 30;
  in.autolift = false;
  c.presets.push_back(in);

  // the tips people use in our Lychee projects (median contact, tip and its length; tools/lychee_fit.py)
  // (ids of their own: those of Lychee, spl* and asp*, come in from its settings files)
  for (const auto& [id, name, contact, length] : {std::tuple{"learned-w", "Learned Wheels", 0.22, 1.0},
                                                  std::tuple{"learned-o", "Learned Other", 0.2, 1.3}}) {
    SupportSize s = makeSize(id, name, contact, 5, 0.25, 1.0);
    s.tipD = 0.7;
    s.tipLength = length;
    c.sizes.push_back(s);
  }
  // Олежка: the median tip, column and base of the 2026 projects (the column of Lychee is as thick as the tip);
  // the trees then set the contact, tip and length of each point
  SupportSize oleg = makeSize("oleg", "Олежка", 0.2, kOlegBaseD, 0.25, 1.0);
  oleg.tipD = oleg.columnD = 0.7;
  oleg.tipLength = 1.3;
  oleg.breakD = 0;  // the trees give each point its break point (olegSize)
  c.sizes.push_back(oleg);
  // thresholds and spacings picked on projects kept out of the training (build_m/fit_learned.ps1; Олежка: the
  // validation half of build_m/lys_eval_*.txt, tools/lychee_eval.py)
  for (const auto& [id, name, set, size, threshold, spacing] :
       {std::tuple{"learned-wheels", "Learned: wheels", "wheels", "learned-w", 0.5, 0.8},
        std::tuple{"learned-other", "Learned: other", "other", "learned-o", 0.3, 0.8},
        std::tuple{"oleg", "Олежка", "oleg", "oleg", kOlegThreshold, kOlegSpacing}}) {
    AutoSupportPreset l = d;
    l.id = id;
    l.name = name;
    l.learned = set;
    l.learnedThreshold = threshold;
    l.learnedSpacing = spacing;
    l.secondary = false;  // the learned placement has its own points
    if (l.id == "oleg") {  // tied as people tie them in our 2026 projects (rs_cli lyslinks, also in supports.json)
      l.joinTips = kOlegJoinTips;
      l.joinAngle = kOlegJoinAngle;
      l.braces = true;
      l.brace = olegBraces();
    }
    for (SupportClass& k : l.islandClasses) k.size = size;
    c.presets.push_back(l);
  }
  return c;
}

bool loadSupportCatalog(const std::string& path, SupportCatalog& out, std::string& err) {
  std::ifstream f(fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open " + path;
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  Json root;
  if (!parseJson(ss.str(), root, err)) return false;
  if (root.type != Json::Obj) {
    err = "supports file: an object expected";
    return false;
  }
  if (const Json* sizes = root.find("sizes"); sizes && sizes->type == Json::Arr)
    for (const Json& j : sizes->a) {
      const std::string id = j.str("id", "");
      if (id.empty()) continue;
      SupportSize* s = nullptr;
      for (SupportSize& e : out.sizes)
        if (e.id == id) s = &e;
      if (!s) {
        out.sizes.push_back(SupportSize{});
        s = &out.sizes.back();
        s->id = id;
      }
      readSize(j, *s);
    }
  if (const Json* presets = root.find("presets"); presets && presets->type == Json::Arr)
    for (const Json& j : presets->a) {
      const std::string id = j.str("id", "");
      if (id.empty()) continue;
      AutoSupportPreset* p = nullptr;
      for (AutoSupportPreset& e : out.presets)
        if (e.id == id) p = &e;
      if (!p) {
        out.presets.push_back(AutoSupportPreset{});
        p = &out.presets.back();
        p->id = id;
      }
      readPreset(j, *p);
    }
  return true;
}

std::vector<SupportPoint> findSupportPoints(const Mesh& model, const AutoSupportPreset& preset,
                                            const SupportCatalog& cat, double layerHeight, SupportControl* ctl) {
  std::vector<SupportPoint> pts;
  if (model.empty()) return pts;
  if (!preset.learned.empty()) {
    LearnedOptions o;
    o.set = learnedSet(preset.learned);
    o.threshold = preset.learnedThreshold;
    o.spacing = preset.learnedSpacing;
    o.size = sizeOf(cat, preset.islandClasses[0].size);
    AutoSupportPreset islands = preset;
    islands.learned.clear();
    return learnedSupportPoints(model, o, islands, cat, layerHeight, ctl);
  }
  const TriGrid grid(model, 2.0);
  PointSet taken(2.0);

  // 1. islands: always kept, nothing else holds them
  if (preset.islands) {
    std::vector<SupportPoint> islands;
    findIslands(model, grid, preset, cat, layerHeight, ctl, islands);
    for (SupportPoint& p : islands) {
      if (taken.near(p.p, 0.5 * p.size.contactD + 0.3)) continue;
      taken.add(p.p);
      pts.push_back(std::move(p));
    }
  }
  if (ctl && ctl->cancel) return {};

  std::vector<Vec3> normal(model.t.size());
  std::vector<double> centreZ(model.t.size());
  for (size_t i = 0; i < model.t.size(); ++i) {
    normal[i] = grid.normal(static_cast<int>(i));
    const Tri& t = model.t[i];
    centreZ[i] = (model.v[t.a].z + model.v[t.b].z + model.v[t.c].z) / 3;
  }
  // angle of a face looking down from the horizontal
  auto downAngle = [&](size_t i) { return std::acos(std::clamp(-normal[i].z, -1.0, 1.0)) / kDeg; };
  // a face inside another shell of the model (overlapping bodies) carries nothing
  auto hidden = [&](const Vec3& p, int tri) { return grid.inside(p + normal[static_cast<size_t>(tri)] * 0.05); };
  // Takes the candidates in order, each unless a point taken before lies closer than r or it is hidden. Whether
  // one of the points from before this call is that close is worked out on all cores first; only the rest is
  // compared one by one with the points this call adds. The result is that of taking them one by one.
  auto pick = [&](const std::vector<std::pair<Vec3, int>>& cands, double r, SupportKind kind, const SupportSize& size) {
    if (cands.empty()) return;
    (void)taken.near(cands.front().first, r);  // makes the lookup grid for r now: the threads below only read it
    std::vector<char> clear(cands.size());
    parallelFor(cands.size(), 4096, [&](size_t lo, size_t hi) {
      for (size_t i = lo; i < hi; ++i) clear[i] = !taken.near(cands[i].first, r);
    });
    PointSet added(2.0);
    for (size_t i = 0; i < cands.size(); ++i) {
      const auto& [p, tri] = cands[i];
      if (!clear[i] || added.near(p, r) || hidden(p, tri)) continue;
      taken.add(p);
      added.add(p);
      pts.push_back({p, normal[static_cast<size_t>(tri)], kind, size});
    }
  };
  auto facesDown = [&](double limit) {
    std::vector<char> want(model.t.size(), 0);
    for (size_t i = 0; i < model.t.size(); ++i)
      want[i] = normal[i].z < 0 && downAngle(i) < limit && centreZ[i] >= kPlateClearance;
    return want;
  };

  // 2. overhangs: faces flatter than (90 - ignoreUnder) degrees from the horizontal
  if (preset.overhangs) {
    for (const std::vector<int>& reg : regions(model, facesDown(90 - preset.ignoreOverhangUnder))) {
      double area = 0, volume = 0;
      // what the supports carry: the material straight above each face. Worked out on all cores, then added up in
      // the order of the faces, so that the sum does not depend on the number of threads.
      std::vector<double> above(reg.size(), 0.0);
      parallelFor(reg.size(), 2000, [&](size_t begin, size_t end) {
        for (size_t k = begin; k < end; ++k) {
          const int i = reg[k];
          const Tri& t = model.t[static_cast<size_t>(i)];
          const Vec3 c = (model.v[t.a] + model.v[t.b] + model.v[t.c]) * (1.0 / 3);
          double top = 0;
          if (grid.vertical(c.x, c.y, c.z + 1e-6, +1, top))
            above[k] = triArea(model, i) * std::fabs(normal[static_cast<size_t>(i)].z) * (top - c.z);
        }
      });
      for (size_t k = 0; k < reg.size(); ++k) {
        area += triArea(model, reg[k]);
        volume += above[k];
      }
      if (area < preset.overhangMinArea) continue;
      const SupportClass& cls = classFor(preset.overhangClasses, volume);
      const SupportSize size = sizeOf(cat, cls.size);
      pick(candidates(model, reg, cls.spacing), cls.spacing, SupportKind::Overhang, size);
    }
  }
  if (ctl && ctl->cancel) return {};

  // 2b. reinforcement (Lychee: secondary): faces looking down at most (90 - secondaryAngle) degrees from straight
  // down; with the overhangs on, only those steeper than the overhangs take (they hold themselves up, but a lot of
  // material over them can still tear them off the vat). A region gets the largest class whose volume it reaches: the
  // material straight above its faces, counted up to that class's height.
  if (preset.secondary) {
    std::vector<char> want = facesDown(90 - preset.secondaryAngle);
    if (preset.overhangs)
      for (size_t i = 0; i < want.size(); ++i)
        if (want[i] && downAngle(i) < 90 - preset.ignoreOverhangUnder) want[i] = 0;
    for (const std::vector<int>& reg : regions(model, want)) {
      std::vector<std::array<double, 3>> above(reg.size(), std::array<double, 3>{0.0, 0.0, 0.0});
      parallelFor(reg.size(), 2000, [&](size_t begin, size_t end) {
        for (size_t k = begin; k < end; ++k) {
          const int i = reg[k];
          const Tri& t = model.t[static_cast<size_t>(i)];
          const Vec3 c = (model.v[t.a] + model.v[t.b] + model.v[t.c]) * (1.0 / 3);
          double top = 0;
          if (!grid.vertical(c.x, c.y, c.z + 1e-6, +1, top)) continue;
          const double shadow = triArea(model, i) * std::fabs(normal[static_cast<size_t>(i)].z);
          for (size_t q = 0; q < 3; ++q)
            above[k][q] = shadow * std::max(0.0, std::min(top - c.z, preset.secondaryClasses[q].height));
        }
      });
      std::array<double, 3> volume{0.0, 0.0, 0.0};
      for (const std::array<double, 3>& a : above)  // in the order of the faces: the same sum on any number of threads
        for (size_t q = 0; q < 3; ++q) volume[q] += a[q];
      const SecondaryClass* cls = nullptr;
      for (size_t q = 3; q-- > 0;)
        if (volume[q] >= preset.secondaryClasses[q].from) {
          cls = &preset.secondaryClasses[q];
          break;
        }
      if (!cls || !(cls->spacing >= 0.1)) continue;
      pick(candidates(model, reg, cls->spacing), cls->spacing, SupportKind::Reinforcement, sizeOf(cat, cls->size));
    }
  }
  if (ctl && ctl->cancel) return {};

  // 3. stabilization: sparse points on every face looking down more than the angle threshold
  if (preset.stabilization) {
    const SupportSize size = sizeOf(cat, preset.stabilizationSize);
    for (const std::vector<int>& reg : regions(model, facesDown(90 - preset.stabilizationAngle))) {
      double area = 0;
      for (int i : reg) area += triArea(model, i);
      if (area < preset.stabilizationMinArea) continue;
      pick(candidates(model, reg, preset.stabilizationDensity), preset.stabilizationDensity, SupportKind::Stabilization, size);
    }
  }
  return pts;
}

namespace {

enum class Placed { None, Pillar, Tilted, OnModel };

// The tip leaves the surface along its normal, turned down to at most kMaxTipAngle from the vertical.
Vec3 tipDirection(const Vec3& n) {
  Vec3 d = normalized(n);
  if (std::acos(std::clamp(-d.z, -1.0, 1.0)) > kMaxTipAngle * kDeg) {
    Vec3 hor{d.x, d.y, 0};
    hor = length(hor) > 1e-9 ? normalized(hor) : Vec3{1, 0, 0};
    d = hor * std::sin(kMaxTipAngle * kDeg) + Vec3{0, 0, -1} * std::cos(kMaxTipAngle * kDeg);
  }
  return d;
}

// Pass 1: a straight pillar; pass 2: a tilted column (at least 60 degrees with the floor) to a point from where the
// floor is free; pass 3: standing on the model below.
// `modelTris`: how many of the grid's first triangles are the model; the supports appended after them are in the way
// of the new column, except for their feet on the plate, which may overlap the new one's.
// `extra`: a grid of more things in the way (the supports standing, kept apart from the model's grid).
Placed placeSupport(const TriGrid& grid, const SupportPoint& pt, const AutoSupportPreset& preset, Support& s,
                    size_t modelTris = SIZE_MAX, const TriGrid* extra = nullptr) {
  const double footTop = pt.size.baseH + pt.size.coneH;
  // Is the vertical column of radius r from `top` down to `bottomZ` free of the model and of the other columns?
  auto columnClear = [&](const Vec3& top, double bottomZ, double r) {
    for (int k = -1; k < 6; ++k) {
      const double a = k * 60 * kDeg;
      const double x = top.x + (k < 0 ? 0 : r * std::cos(a)), y = top.y + (k < 0 ? 0 : r * std::sin(a));
      double hz = 0;
      if (grid.vertical(x, y, top.z, -1, hz, nullptr, modelTris) && hz > bottomZ) return false;
      // a neighbour's base disc or cone below: the column stands on the plate beside it, no need to lean away
      if (grid.vertical(x, y, top.z, -1, hz) && hz > std::max(bottomZ, footTop)) return false;
      if (extra && extra->vertical(x, y, top.z, -1, hz) && hz > std::max(bottomZ, footTop)) return false;
    }
    return true;
  };
  // Is the tube of radius r along a-b free of the model?
  auto tubeClear = [&](const Vec3& a, const Vec3& b, double r) {
    Vec3 u, v;
    basis(normalized(b - a), u, v);
    for (int k = -1; k < 6; ++k) {
      const double ang = k * 60 * kDeg;
      const Vec3 o = k < 0 ? Vec3{} : (u * std::cos(ang) + v * std::sin(ang)) * r;
      if (grid.segmentHits(a + o, b + o) || (extra && extra->segmentHits(a + o, b + o))) return false;
    }
    return true;
  };

  s.kind = pt.kind;
  s.size = pt.size;
  s.tip = pt.p;
  s.onModel = false;
  const Vec3 d = tipDirection(pt.n);
  s.tipJoin = pt.p + d * pt.size.tipLength;
  const double floorZ = pt.size.baseH + 0.3;
  if (s.tipJoin.z < floorZ)  // too close to the plate for a whole tip: a short straight one
    s.tipJoin = {pt.p.x, pt.p.y, std::max(pt.size.baseH, pt.p.z - std::max(0.1, (pt.p.z - pt.size.baseH) * 0.6))};
  const double r = pt.size.columnD / 2 + kSafeDist;

  if (columnClear(s.tipJoin, 0, r)) {
    s.knee = s.tipJoin;
    s.base = {s.tipJoin.x, s.tipJoin.y, 0};
    return Placed::Pillar;
  }
  if (s.tipJoin.z > floorZ + 1) {
    const double prefer = std::atan2(d.y, d.x);
    for (double len : {3.0, 6.0, 10.0, 15.0, preset.searchGround}) {
      if (len > preset.searchGround + 1e-9) continue;
      for (double tilt : {20.0, 30.0})
        // azimuths alternate around the direction the tip already leans to
        for (int k = 0; k < 12; ++k) {
          const int step = (k + 1) / 2 * ((k % 2) ? 1 : -1);
          const double az = prefer + step * 30 * kDeg;
          const Vec3 dir{std::sin(tilt * kDeg) * std::cos(az), std::sin(tilt * kDeg) * std::sin(az),
                         -std::cos(tilt * kDeg)};
          const Vec3 knee = s.tipJoin + dir * len;
          if (knee.z < floorZ + 0.5) continue;
          if (!columnClear(knee, 0, r) || !tubeClear(s.tipJoin, knee, r)) continue;  // the cheap test first
          s.knee = knee;
          s.base = {knee.x, knee.y, 0};
          return Placed::Tilted;
        }
    }
  }
  if (!preset.onlyOnGround) {
    double hz = 0;
    int tri = -1;
    if (grid.vertical(s.tipJoin.x, s.tipJoin.y, s.tipJoin.z, -1, hz, &tri) && grid.normal(tri).z > 0.2 &&
        s.tipJoin.z - hz >= pt.size.baseTipLength + 0.5 &&
        columnClear(s.tipJoin, hz + pt.size.baseTipLength * 0.5, r)) {
      s.knee = s.tipJoin;
      s.base = {s.tipJoin.x, s.tipJoin.y, hz};
      s.onModel = true;
      return Placed::OnModel;
    }
  }
  return Placed::None;
}

}  // namespace

std::vector<Support> buildSupports(const Mesh& model, const std::vector<SupportPoint>& points,
                                   const AutoSupportPreset& preset, SupportReport* report) {
  std::vector<Support> out;
  SupportReport rep;
  const TriGrid grid(model, 2.0);
  // each point on its own, on all cores; the results are then collected in the order of the points
  std::vector<Support> made(points.size());
  std::vector<Placed> how(points.size(), Placed::None);
  parallelFor(points.size(), 16, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) how[i] = placeSupport(grid, points[i], preset, made[i]);
  });
  for (size_t i = 0; i < points.size(); ++i) {
    const size_t kind = static_cast<size_t>(points[i].kind);
    ++rep.points[kind];
    switch (how[i]) {
      case Placed::None: ++rep.cancelled[kind]; continue;
      case Placed::Pillar: ++rep.pillars; break;
      case Placed::Tilted: ++rep.tilted; break;
      case Placed::OnModel: ++rep.onModel; break;
    }
    ++rep.made[kind];
    out.push_back(made[i]);
  }
  if (report) *report = rep;
  return out;
}

bool buildSupport(const Mesh& model, const SupportPoint& point, const AutoSupportPreset& preset, Support& out) {
  return SupportBuilder(model).build(point, preset, out);
}

Support moveSupportTip(const Support& old, const Vec3& point, const Vec3& normal) {
  if (old.brace) return old;
  Support s = old;
  s.tip = point;
  s.tipJoin = point + tipDirection(normal) * s.size.tipLength;
  if (s.joined) {  // one straight part from the tip to where it meets the other column
    s.knee = s.tipJoin;
    return s;
  }
  // the knee straight above the foot: the slanted part rises at 45 degrees to the tip, never into the foot itself
  const double run = std::hypot(s.tipJoin.x - s.base.x, s.tipJoin.y - s.base.y);
  const double footTop = s.base.z + (s.onModel ? s.size.baseTipLength : s.size.baseH + s.size.coneH);
  const double hi = std::max(footTop, s.tipJoin.z);
  s.knee = {s.base.x, s.base.y, std::clamp(s.tipJoin.z - run, footTop, hi)};
  return s;
}

struct SupportBuilder::Data {
  Mesh mesh;
  size_t modelTris;
  TriGrid grid;  // over `mesh` above: built after it, and it keeps a reference to it
  Data(Mesh m, size_t model) : mesh(std::move(m)), modelTris(std::min(model, mesh.t.size())), grid(mesh, 2.0) {}
};

SupportBuilder::SupportBuilder(Mesh model, size_t modelTriangles)
    : d_(std::make_shared<const Data>(std::move(model), modelTriangles)) {}

SupportBuilder SupportBuilder::withObstacles(Mesh obstacles) const {
  SupportBuilder b = *this;
  b.obstacles_ = obstacles.t.empty() ? nullptr : std::make_shared<const Data>(std::move(obstacles), SIZE_MAX);
  return b;
}

bool SupportBuilder::build(const SupportPoint& point, const AutoSupportPreset& preset, Support& out) const {
  return placeSupport(d_->grid, point, preset, out, d_->modelTris, obstacles_ ? &obstacles_->grid : nullptr) != Placed::None;
}

Support SupportBuilder::straighten(const Support& old) const {
  if (old.brace) return old;
  Support s = old;
  s.knee = s.tipJoin;
  s.joined = false;
  double hz = 0;
  // only the model itself carries a column: the feet of the supports around are not something to stand on
  s.onModel = d_->grid.vertical(s.tipJoin.x, s.tipJoin.y, s.tipJoin.z, -1, hz, nullptr, d_->modelTris) && hz > 0;
  s.base = {s.tipJoin.x, s.tipJoin.y, s.onModel ? hz : 0.0};
  s.footDir = {0, 0, 1};
  return s;
}

bool SupportBuilder::merge(std::vector<Support>& supports, std::string& why) const {
  std::vector<size_t> join;
  for (size_t k = 0; k < supports.size(); ++k)
    if (!supports[k].brace) join.push_back(k);
  if (join.size() < 2) {
    why = "two or more supports are needed";
    return false;
  }
  // the junction: above the middle of the ends of the tips, low enough for every slanted part to fall at 45 degrees
  Vec3 mid;
  for (size_t k : join) mid = mid + supports[k].tipJoin;
  mid = mid * (1.0 / static_cast<double>(join.size()));
  double z = 1e300, lowest = 1e300, footTop = 0, r = 0;
  for (size_t k : join) {
    const Support& s = supports[k];
    z = std::min(z, s.tipJoin.z - std::hypot(s.tipJoin.x - mid.x, s.tipJoin.y - mid.y));
    lowest = std::min(lowest, s.tipJoin.z);
    footTop = std::max(footTop, s.size.baseH + s.size.coneH);
    r = std::max(r, s.size.columnD / 2 + kSafeDist);
  }
  z = std::min(z, lowest - 0.5);  // a tip right above the middle still gets a bit of column of its own
  if (z < footTop + 0.5) {
    why = "the supports are too far apart or too low to meet above one foot";
    return false;
  }
  const Vec3 j{mid.x, mid.y, z};
  // the trunk and the slanted parts must stay out of the model (the trunk as wide as the thickest column)
  for (int k = -1; k < 6; ++k) {
    const double a = k * 60 * kDeg;
    double hz = 0;
    if (d_->grid.vertical(j.x + (k < 0 ? 0 : r * std::cos(a)), j.y + (k < 0 ? 0 : r * std::sin(a)), j.z, -1, hz, nullptr,
                          d_->modelTris) &&
        hz > 0) {
      why = "the model is under the place where the supports would meet";
      return false;
    }
  }
  for (size_t k : join)
    if (d_->grid.segmentHits(supports[k].tipJoin, j)) {
      why = "a slanted part would go through the model";
      return false;
    }
  for (size_t k : join) {
    Support& s = supports[k];
    s.knee = j;
    s.base = {j.x, j.y, 0};
    s.onModel = false;
    s.joined = false;
    s.footDir = {0, 0, 1};
  }
  return true;
}

namespace {

// Distance of p from the segment a-b, seen from above.
double flatDistance(const Vec3& p, const Vec3& a, const Vec3& b) {
  const double abx = b.x - a.x, aby = b.y - a.y, len2 = abx * abx + aby * aby;
  const double t = len2 > 1e-12 ? std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / len2, 0.0, 1.0) : 0.0;
  return std::hypot(p.x - (a.x + abx * t), p.y - (a.y + aby * t));
}

// The convex hull of points, counter-clockwise (Andrew's monotone chain).
std::vector<Vec2> hull(std::vector<Vec2> p) {
  std::sort(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
  p.erase(std::unique(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; }), p.end());
  if (p.size() < 3) return p;
  auto turn = [](const Vec2& o, const Vec2& a, const Vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
  std::vector<Vec2> h(2 * p.size());
  size_t k = 0;
  for (size_t i = 0; i < p.size(); ++i) {
    while (k >= 2 && turn(h[k - 2], h[k - 1], p[i]) <= 0) --k;
    h[k++] = p[i];
  }
  for (size_t i = p.size() - 1, lower = k + 1; i-- > 0;) {
    while (k >= lower && turn(h[k - 2], h[k - 1], p[i]) <= 0) --k;
    h[k++] = p[i];
  }
  h.resize(k - 1);
  return h;
}

}  // namespace

std::vector<Vec2> convexHull(std::vector<Vec2> points) { return hull(std::move(points)); }

std::vector<Support> makeBraces(const Mesh& model, const std::vector<Support>& supports, const BraceOptions& o) {
  struct Column {
    size_t at;
    double x, y, lo, hi, radius;
  };
  std::vector<Column> cols;
  for (size_t i = 0; i < supports.size(); ++i) {
    const Support& s = supports[i];
    if (s.brace || s.onModel || s.joined) continue;  // a joined one has no column of its own on the plate
    // the vertical part: from over the base cone up to the knee (the tip cone and a leaning stretch are left alone)
    const double lo = s.size.baseH + 1.5 + o.diameter / 2, hi = s.knee.z - 0.5;
    if (hi - lo >= 0.5) cols.push_back({i, s.knee.x, s.knee.y, lo, hi, s.size.columnD / 2});
  }
  std::vector<Support> out;
  if (cols.size() < 2 || !(o.stepZ > 0.1) || o.neighbours < 1) return out;
  std::unique_ptr<TriGrid> gridPtr;
  if (!model.empty()) gridPtr = std::make_unique<TriGrid>(model, 2.0);
  auto barClear = [&](const Vec3& a, const Vec3& b) {
    if (!gridPtr) return true;
    const TriGrid& grid = *gridPtr;
    Vec3 u, v;
    basis(normalized(b - a), u, v);
    const double r = o.diameter / 2 + kSafeDist / 2;
    for (int k = -1; k < 6; ++k) {
      const double ang = k * 60 * kDeg;
      const Vec3 off = k < 0 ? Vec3{} : (u * std::cos(ang) + v * std::sin(ang)) * r;
      if (grid.segmentHits(a + off, b + off)) return false;
    }
    return true;
  };

  // pairs: each column with its nearest ones
  std::vector<char> wanted(supports.size(), o.only.empty());
  for (size_t k : o.only)
    if (k < wanted.size()) wanted[k] = 1;
  std::vector<std::pair<size_t, size_t>> pairs;
  for (size_t i = 0; i < cols.size(); ++i) {
    if (!wanted[cols[i].at]) continue;
    std::vector<std::pair<double, size_t>> near;
    for (size_t j = 0; j < cols.size(); ++j) {
      if (!wanted[cols[j].at]) continue;
      const double d = std::hypot(cols[i].x - cols[j].x, cols[i].y - cols[j].y);
      if (j != i && d <= o.maxDistance && d > cols[i].radius + cols[j].radius + o.diameter) near.push_back({d, j});
    }
    std::sort(near.begin(), near.end());
    for (size_t k = 0; k < near.size() && k < static_cast<size_t>(o.neighbours); ++k)
      pairs.push_back({std::min(i, near[k].second), std::max(i, near[k].second)});
  }
  std::sort(pairs.begin(), pairs.end());
  pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());

  for (const auto& [ia, ib] : pairs) {
    const Column &A = cols[ia], &B = cols[ib];
    const double zlo = std::max(A.lo, B.lo), zhi = std::min(A.hi, B.hi);
    if (zhi - zlo < 0.5) continue;
    // another column in the way (seen from above) leaves this pair out
    bool blocked = false;
    for (size_t k = 0; k < cols.size() && !blocked; ++k) {
      if (k == ia || k == ib || cols[k].hi < zlo || cols[k].lo > zhi) continue;
      blocked = flatDistance({cols[k].x, cols[k].y, 0}, {A.x, A.y, 0}, {B.x, B.y, 0}) < cols[k].radius + o.diameter / 2 + 0.3;
    }
    if (blocked) continue;
    std::vector<double> levels;
    for (double z = zlo; z <= zhi + 1e-9; z += o.stepZ) levels.push_back(z);
    if (levels.back() < zhi - o.stepZ / 2) levels.push_back(zhi);
    if (levels.size() == 1 && zhi - zlo >= 0.5) levels.push_back(zhi);
    if (o.levels > 0 && levels.size() > static_cast<size_t>(o.levels) + 1) levels.resize(static_cast<size_t>(o.levels) + 1);
    SupportSize size = supports[A.at].size;
    size.columnD = o.diameter;
    auto bar = [&](double za, double zb) {
      const Vec3 a{A.x, A.y, za}, b{B.x, B.y, zb};
      if (!barClear(a, b)) return;
      Support s;
      s.kind = SupportKind::Reinforcement;
      s.size = size;
      s.brace = true;
      s.onModel = true;
      s.tip = s.tipJoin = s.knee = a;
      s.base = b;
      out.push_back(s);
    };
    if (o.cross && o.gapZ > 0) {  // Xs apart, the last one ending at the top of the pair
      auto x = [&](double za, double zb) {
        bar(za, zb);
        bar(zb, za);
      };
      const bool any = o.levels <= 0;
      double end = zlo;
      int n = 0;
      for (double z = zlo; z + o.stepZ <= zhi + 1e-9 && (any || n < o.levels); z += o.stepZ + o.gapZ, ++n) {
        x(z, z + o.stepZ);
        end = z + o.stepZ;
      }
      if (n == 0)
        x(zlo, zhi);
      else if (zhi - end > o.gapZ && (any || n < o.levels))
        x(std::max(end + o.gapZ, zhi - o.stepZ), zhi);
      continue;
    }
    if (o.cross && levels.size() > 1) {
      if (o.ends) {
        bar(levels.front(), levels.front());
        bar(levels.back(), levels.back());
      }
      for (size_t k = 0; k + 1 < levels.size(); ++k) {
        bar(levels[k], levels[k + 1]);
        bar(levels[k + 1], levels[k]);
      }
    } else {
      for (double z : levels) bar(z, z);
    }
  }
  return out;
}

int joinNearSupports(const Mesh& model, std::vector<Support>& supports, double tipDist, double angle) {
  constexpr double kBelowTip = 0.5;   // the slanted part meets the column at least this far under its tip, mm
  constexpr double kOverCone = 0.5;   // and this far over its base cone, mm
  if (!(tipDist > 0) || !(angle > 0 && angle < 90) || model.empty()) return 0;
  const TriGrid grid(model, 2.0);
  std::vector<size_t> pillars;
  for (size_t k = 0; k < supports.size(); ++k) {
    const Support& s = supports[k];
    if (!s.brace && !s.onModel && !s.joined && length(s.knee - s.tipJoin) < 1e-9) pillars.push_back(k);
  }
  std::stable_sort(pillars.begin(), pillars.end(), [&](size_t a, size_t b) { return supports[a].tipJoin.z > supports[b].tipJoin.z; });
  std::vector<char> taken(supports.size());  // joined, or carrying one
  const double slope = 1 / std::tan(angle * kDeg);  // down per mm across
  int joined = 0;
  for (size_t k : pillars) {
    if (taken[k]) continue;
    Support& s = supports[k];
    size_t best = SIZE_MAX;
    double bestD = tipDist;
    Vec3 bestMeet;
    for (size_t h : pillars) {
      const Support& p = supports[h];
      if (h == k || taken[h] || p.tipJoin.z >= s.tipJoin.z) continue;
      const double d = length(p.tip - s.tip);
      if (d > bestD) continue;
      const Vec3 meet{p.knee.x, p.knee.y, s.tipJoin.z - std::hypot(s.tipJoin.x - p.knee.x, s.tipJoin.y - p.knee.y) * slope};
      if (meet.z > p.knee.z - kBelowTip || meet.z < p.size.baseH + p.size.coneH + kOverCone || grid.segmentHits(s.tipJoin, meet))
        continue;
      best = h;
      bestD = d;
      bestMeet = meet;
    }
    if (best == SIZE_MAX) continue;
    s.joined = true;
    s.knee = s.tipJoin;
    s.base = bestMeet;
    s.footDir = {0, 0, 1};  // the column it meets runs straight up
    taken[k] = taken[best] = 1;
    ++joined;
  }
  return joined;
}

Vec3 nearestOnSegment(const Vec3& p, const Vec3& a, const Vec3& b) {
  const Vec3 ab = b - a;
  const double l2 = dot(ab, ab);
  return a + ab * (l2 > 0 ? std::clamp(dot(p - a, ab) / l2, 0.0, 1.0) : 0.0);
}

bool onColumn(const Vec3& p, const Support& s) {
  const double r = s.size.columnD / 2 + 0.2;
  return length(p - nearestOnSegment(p, s.tipJoin, s.knee)) < r || length(p - nearestOnSegment(p, s.knee, s.base)) < r;
}

void dropDependents(const std::vector<Support>& supports, std::vector<char>& drop) {
  for (bool more = true; more;) {
    more = false;
    for (size_t k = 0; k < supports.size(); ++k) {
      const Support& s = supports[k];
      if (drop[k] || (!s.brace && !s.joined)) continue;
      for (size_t d = 0; d < supports.size(); ++d) {
        if (!drop[d] || supports[d].brace) continue;
        if (onColumn(s.base, supports[d]) || (s.brace && onColumn(s.tip, supports[d]))) {
          drop[k] = 1;
          more = true;
          break;
        }
      }
    }
  }
}

namespace {

// The braces between columns a and c of `columns` made anew, as `old` (the braces that were between them) were made:
// diagonal or not, the same step between levels and the same thickness.
std::vector<Support> bracesLike(const Mesh& model, const std::vector<Support>& columns, size_t a, size_t c,
                                const std::vector<const Support*>& old) {
  BraceOptions o;
  o.cross = false;  // unless a diagonal shows they were crossed
  std::vector<double> levels;
  for (const Support* b : old) {
    o.diameter = b->size.columnD;
    if (std::fabs(b->tip.z - b->base.z) > 1e-6) {
      o.cross = true;
      o.stepZ = std::fabs(b->tip.z - b->base.z);
    }
    levels.push_back(b->tip.z);
  }
  std::sort(levels.begin(), levels.end());
  double step = 0;  // the least rise from one level to the next
  for (size_t k = 1; k < levels.size(); ++k)
    if (levels[k] - levels[k - 1] > 1e-6 && (step == 0 || levels[k] - levels[k - 1] < step)) step = levels[k] - levels[k - 1];
  if (!o.cross && step > 0) o.stepZ = step;
  // crossed with bare column between the Xs (an X's two bars start at its two ends: those levels are one step apart)
  std::vector<double> starts;
  for (const Support* b : old) starts.push_back(std::min(b->tip.z, b->base.z));
  std::sort(starts.begin(), starts.end());
  for (size_t k = 1; o.cross && k < starts.size(); ++k)
    if (const double pitch = starts[k] - starts[k - 1]; pitch > o.stepZ + 1e-6 && (o.gapZ == 0 || pitch - o.stepZ < o.gapZ))
      o.gapZ = pitch - o.stepZ;
  o.maxDistance = 1e9;
  o.neighbours = 1;
  o.only = {a, c};
  return makeBraces(model, columns, o);
}

// Which column on the plate of `supports` stands where p is seen from above (a brace end sits on its axis).
size_t columnAt(const std::vector<Support>& supports, const Vec3& p) {
  for (size_t k = 0; k < supports.size(); ++k) {
    const Support& s = supports[k];
    if (!s.brace && !s.onModel && !s.joined && std::hypot(p.x - s.knee.x, p.y - s.knee.y) < 1e-3) return k;
  }
  return SIZE_MAX;
}

}  // namespace

std::vector<Support> carrySupports(const Mesh& model, const std::vector<Support>& supports,
                                   const std::function<Vec3(const Vec3&)>& move) {
  const SupportBuilder builder(model);
  std::vector<Support> out;
  std::vector<size_t> now(supports.size(), SIZE_MAX);  // where each support is in `out`
  for (size_t i = 0; i < supports.size(); ++i) {
    Support s = supports[i];
    if (s.brace) continue;
    if (s.onModel) {  // both ends on the model: it goes along whole
      const Vec3 base = move(s.base);
      if (length(s.footDir) > 1e-9) s.footDir = normalized(move(s.base + s.footDir) - base) * length(s.footDir);
      s.tip = move(s.tip);
      s.tipJoin = move(s.tipJoin);
      s.knee = move(s.knee);
      s.base = base;
      now[i] = out.size();
      out.push_back(s);
      continue;
    }
    const double len = length(s.tipJoin - s.tip);
    const Vec3 tip = move(s.tip);
    s.tip = tip;
    s.tipJoin = tip + normalized(move(s.tipJoin) - tip) * len;
    if (s.tipJoin.z < s.size.baseH + s.size.coneH) continue;  // at the plate now: the plate carries it
    s.knee = s.tipJoin;
    s.base = {s.tipJoin.x, s.tipJoin.y, 0};
    s.joined = false;
    s.footDir = {0, 0, 1};
    now[i] = out.size();
    out.push_back(builder.straighten(s));
  }
  // the braces: made anew between the same two columns, where those stand now
  std::vector<std::pair<std::pair<size_t, size_t>, const Support*>> bars;
  for (const Support& b : supports) {
    if (!b.brace) continue;
    const size_t x = columnAt(supports, b.tip), y = columnAt(supports, b.base);
    if (x == SIZE_MAX || y == SIZE_MAX || now[x] == SIZE_MAX || now[y] == SIZE_MAX) continue;
    bars.push_back({{std::min(now[x], now[y]), std::max(now[x], now[y])}, &b});
  }
  std::sort(bars.begin(), bars.end());
  const size_t columns = out.size();
  for (size_t k = 0; k < bars.size();) {
    std::vector<const Support*> old;
    const auto pair = bars[k].first;
    for (; k < bars.size() && bars[k].first == pair; ++k) old.push_back(bars[k].second);
    const std::vector<Support> made =
        bracesLike(model, std::vector<Support>(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(columns)), pair.first,
                   pair.second, old);
    out.insert(out.end(), made.begin(), made.end());
  }
  return out;
}

std::vector<Support> liftSupports(const Mesh& model, const std::vector<Support>& supports, double dz) {
  const Vec3 up{0, 0, dz};
  // the straight part of a column on the plate: from its foot up to its knee (it stays where it is)
  auto onStraight = [&](const Vec3& p) {
    for (const Support& o : supports) {
      if (o.brace || o.onModel || o.joined) continue;
      const double r = std::hypot(p.x - o.knee.x, p.y - o.knee.y);
      if (r < o.size.columnD / 2 + 0.5 && p.z <= o.knee.z + 1e-6 && p.z >= o.base.z - 1e-6) return true;
    }
    return false;
  };
  std::vector<Support> out;
  std::vector<Support> braces;
  for (Support s : supports) {
    if (s.brace) {
      braces.push_back(s);
      continue;
    }
    const bool whole = s.onModel || (s.joined && !onStraight(s.base));
    s.tip = s.tip + up;
    s.tipJoin = s.tipJoin + up;
    s.knee = s.knee + up;
    if (whole) {
      s.base = s.base + up;
    } else if (!s.joined) {
      const double lowest = std::min(s.base.z + s.size.baseH + s.size.coneH, s.tipJoin.z);
      if (s.knee.z < lowest) s.knee.z = lowest;
    }
    out.push_back(s);
  }
  // the columns a brace end sits on (by where they stand), and the braces made anew for the pairs left too high
  auto column = [&](const Vec3& p) { return columnAt(out, p); };
  std::vector<std::pair<size_t, size_t>> stale;
  for (const Support& b : braces) {
    const size_t a = column(b.tip), c = column(b.base);
    if (a == SIZE_MAX || c == SIZE_MAX) continue;  // not between two columns on the plate: nothing to go by
    if (b.tip.z > out[a].knee.z - 0.5 + 1e-6 || b.base.z > out[c].knee.z - 0.5 + 1e-6)
      stale.push_back({std::min(a, c), std::max(a, c)});
  }
  std::sort(stale.begin(), stale.end());
  stale.erase(std::unique(stale.begin(), stale.end()), stale.end());
  std::vector<Support> kept, made;
  for (const Support& b : braces) {
    const size_t a = column(b.tip), c = column(b.base);
    if (a == SIZE_MAX || c == SIZE_MAX ||
        !std::binary_search(stale.begin(), stale.end(), std::make_pair(std::min(a, c), std::max(a, c))))
      kept.push_back(b);
  }
  for (const auto& [a, c] : stale) {
    std::vector<const Support*> old;
    for (const Support& b : braces) {
      const size_t x = column(b.tip), y = column(b.base);
      if (std::min(x, y) == a && std::max(x, y) == c) old.push_back(&b);
    }
    const std::vector<Support> bars = bracesLike(model, out, a, c, old);
    made.insert(made.end(), bars.begin(), bars.end());
  }
  out.insert(out.end(), kept.begin(), kept.end());
  out.insert(out.end(), made.begin(), made.end());
  return out;
}

// A slab of an outline from `z0` up `h` mm, where the outline is (extrusion comes out centred in XY, on z = 0).
static Mesh raftSlab(const std::vector<Vec2>& ring, double z0, double h) {
  Mesh m = extrudeOutlines({ring}, h);
  if (m.empty()) return m;
  Box b;
  for (const Vec2& p : ring) b.add(Vec3{p.x, p.y, 0});
  m.translate({b.center().x, b.center().y, z0});
  return m;
}

// The points of a polygon that holds the disc of radius r around (cx, cy); the centre alone when r is not positive.
static void raftRing(std::vector<Vec2>& pts, double cx, double cy, double r) {
  constexpr int kRing = 24;
  if (!(r > 0)) {
    pts.push_back({cx, cy});
    return;
  }
  const double rr = r / std::cos(kPi / kRing);
  for (int k = 0; k < kRing; ++k) {
    const double a = 2 * kPi * k / kRing;
    pts.push_back({cx + rr * std::cos(a), cy + rr * std::sin(a)});
  }
}

// The outlines of a raft `inset` mm in from its own outline (the chamfer narrows the slab by that much): one outline
// for Hull and Rect, overlapping ones for Discs and Concave (the slicer takes their union).
static std::vector<std::vector<Vec2>> raftOutlines(const std::vector<Support>& supports, const std::vector<Vec2>& footprint,
                                                   const RaftOptions& o, double inset) {
  struct Base {
    double x, y, r;  // the base disc and the margin round it, less the inset
  };
  std::vector<Base> bases;
  for (const Support& s : supports)
    if (!s.brace && !s.onModel && !s.joined)  // the base discs on the plate (a joined one has none)
      bases.push_back({s.knee.x, s.knee.y, s.size.baseD / 2 + o.margin - inset});
  std::vector<std::vector<Vec2>> out;
  if (bases.empty()) return out;
  switch (o.shape) {
    case RaftShape::Hull: {
      std::vector<Vec2> pts;
      for (const Base& b : bases) raftRing(pts, b.x, b.y, b.r);
      for (const Vec2& p : footprint) raftRing(pts, p.x, p.y, o.margin - inset);
      std::vector<Vec2> h = hull(pts);
      if (h.size() >= 3) out.push_back(std::move(h));
      break;
    }
    case RaftShape::Rect: {
      double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
      for (const Base& b : bases) {
        x0 = std::min(x0, b.x - b.r);
        x1 = std::max(x1, b.x + b.r);
        y0 = std::min(y0, b.y - b.r);
        y1 = std::max(y1, b.y + b.r);
      }
      if (x0 < x1 && y0 < y1) out.push_back({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
      break;
    }
    case RaftShape::Discs:
    case RaftShape::Concave: {
      for (const Base& b : bases) {
        if (!(b.r > 0.01)) continue;
        std::vector<Vec2> ring;
        raftRing(ring, b.x, b.y, b.r);
        out.push_back(std::move(ring));
      }
      if (o.shape == RaftShape::Discs) break;
      // Concave: the discs joined into one plate by bands along the shortest tree through their centres (Prim), each
      // as wide as the smaller of the two discs it joins, so the plate follows the bases and never spans the empty
      // corners a convex hull would fill
      const size_t n = bases.size();
      std::vector<double> best(n, 1e300);
      std::vector<size_t> from(n, SIZE_MAX);
      std::vector<char> in(n, 0);
      best[0] = 0;
      for (size_t step = 0; step < n; ++step) {
        size_t u = SIZE_MAX;
        for (size_t i = 0; i < n; ++i)
          if (!in[i] && (u == SIZE_MAX || best[i] < best[u])) u = i;
        in[u] = 1;
        if (from[u] != SIZE_MAX) {
          const Base &a = bases[from[u]], &b = bases[u];
          const double w = std::min(a.r, b.r), dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
          if (w > 0.01 && len > 1e-6) {
            const double px = -dy / len * w, py = dx / len * w;
            out.push_back({{a.x + px, a.y + py}, {a.x - px, a.y - py}, {b.x - px, b.y - py}, {b.x + px, b.y + py}});
          }
        }
        for (size_t i = 0; i < n; ++i)
          if (!in[i]) {
            const double d = std::hypot(bases[i].x - bases[u].x, bases[i].y - bases[u].y);
            if (d < best[i]) {
              best[i] = d;
              from[i] = u;
            }
          }
      }
      break;
    }
  }
  return out;
}

Mesh makeRaft(const std::vector<Support>& supports, const std::vector<Vec2>& footprint, const RaftOptions& o) {
  if (!(o.thickness > 0) || !(o.margin >= 0)) return {};
  // the chamfer: from the full outline on the plate in steps of at most 0.05 mm (a layer) up to `chamfer` mm in at
  // the height of `chamfer` (45 degrees), then straight up to the top
  const double c = std::isfinite(o.chamfer) ? std::clamp(o.chamfer, 0.0, o.thickness) : 0.0;
  const int steps = c > 0 ? std::clamp(static_cast<int>(std::ceil(c / 0.05 - 1e-9)), 1, 10) : 0;
  Mesh out;
  auto level = [&](double inset, double z0, double h) {
    if (!(h > 1e-9)) return;
    for (const std::vector<Vec2>& ring : raftOutlines(supports, footprint, o, inset)) out.append(raftSlab(ring, z0, h));
  };
  for (int k = 0; k < steps; ++k) level(c * k / steps, c * k / steps, c / steps);
  level(c, c, o.thickness - c);
  return out;
}

// The point of triangle abc nearest to p.
static Vec3 closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  const Vec3 ab = b - a, ac = c - a, ap = p - a;
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0 && d2 <= 0) return a;
  const Vec3 bp = p - b;
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return b;
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
  const Vec3 cp = p - c;
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return c;
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
  const double k = 1.0 / (va + vb + vc);
  return a + ab * (vb * k) + ac * (vc * k);
}

// Takes triangle t for the nearest surface to p when it is nearer than `best`.
static bool nearer(const Mesh& m, const Tri& t, const Vec3& p, double maxNz, double& best, Vec3& hit, Vec3& normal) {
  const Vec3 &a = m.v[t.a], &b = m.v[t.b], &c = m.v[t.c];
  if (p.x < std::min({a.x, b.x, c.x}) - best || p.x > std::max({a.x, b.x, c.x}) + best ||
      p.y < std::min({a.y, b.y, c.y}) - best || p.y > std::max({a.y, b.y, c.y}) + best ||
      p.z < std::min({a.z, b.z, c.z}) - best || p.z > std::max({a.z, b.z, c.z}) + best)
    return false;
  Vec3 n = cross(b - a, c - a);
  const double nl = length(n);
  if (nl < 1e-12) return false;
  n = n * (1.0 / nl);
  if (n.z > maxNz) return false;
  const Vec3 q = closestOnTriangle(p, a, b, c);
  const double d = length(q - p);
  if (d >= best) return false;
  best = d;
  hit = q;
  normal = n;
  return true;
}

bool nearestSurface(const Mesh& m, const Vec3& p, double maxDist, double maxNz, Vec3& hit, Vec3& normal) {
  bool found = false;
  for (const Tri& t : m.t) found |= nearer(m, t, p, maxNz, maxDist, hit, normal);
  return found;
}

bool SupportBuilder::nearest(const Vec3& p, double maxDist, double maxNz, Vec3& hit, Vec3& normal) const {
  bool found = false;
  d_->grid.around(p, maxDist, [&](uint32_t i) {
    if (i < d_->modelTris) found |= nearer(d_->mesh, d_->mesh.t[i], p, maxNz, maxDist, hit, normal);
  });
  return found;
}

int snapSupports(const Mesh& model, std::vector<Support>& supports, double reach) {
  const std::vector<Support> before = supports;
  std::vector<char> drop(supports.size(), 0);
  parallelFor(supports.size(), 8, [&](size_t lo, size_t hi) {
    for (size_t k = lo; k < hi; ++k) {
      Support& s = supports[k];
      if (s.brace) continue;
      Vec3 tip, n;
      if (!nearestSurface(model, s.tip, reach, 0.2, tip, n)) {
        drop[k] = 1;
        continue;
      }
      bool moved = length(tip - s.tip) > 1e-3;
      if (s.onModel && !s.joined) {
        Vec3 foot, fn;
        if (!nearestSurface(model, s.base, reach, 1.0, foot, fn)) {
          drop[k] = 1;
          continue;
        }
        if (length(foot - s.base) > 1e-3) {
          s.base = foot;
          moved = true;
        }
      }
      if (moved) s = moveSupportTip(s, tip, n);  // a support whose surface is still there stays as it was
    }
  });
  // a brace with an end on a column that moved away from it would hang in the air
  for (size_t b = 0; b < supports.size(); ++b)
    if (supports[b].brace)
      for (size_t k = 0; k < supports.size() && !drop[b]; ++k)
        if (!supports[k].brace)
          for (const Vec3& end : {supports[b].tip, supports[b].base})
            if (onColumn(end, before[k]) && !onColumn(end, supports[k])) drop[b] = 1;
  dropDependents(supports, drop);
  int gone = 0;
  for (size_t k = supports.size(); k-- > 0;)
    if (drop[k]) {
      supports.erase(supports.begin() + static_cast<std::ptrdiff_t>(k));
      ++gone;
    }
  return gone;
}

Mesh supportMesh(const std::vector<Support>& supports, int segments, unsigned parts) {
  gRound = std::max(6, segments);
  struct Reset {
    ~Reset() { gRound = 10; }
  } reset;
  const bool tips = parts & kPartTips, mids = parts & kPartMiddles, bases = parts & kPartBases;
  constexpr double kLineD = 0.12;   // the thin lines of kPartLines
  Mesh m;
  auto line = [&m](const Vec3& a, const Vec3& b) {
    if (length(b - a) > 1e-6) addFrustum(m, a, b, kLineD / 2, kLineD / 2);
  };
  for (const Support& s : supports) {
    const SupportSize& z = s.size;
    const double rc = z.columnD / 2;
    if (parts & kPartContacts && !s.brace) {
      addSphere(m, s.tip, z.contactD / 2);  // as wide as the contact itself
      if (s.onModel && !s.joined) addSphere(m, s.base, z.baseTipContactD / 2);
    }
    if (parts & kPartLines) {
      if (s.brace) {
        line(s.tip, s.base);
      } else {
        line(s.tip, s.tipJoin);
        line(s.tipJoin, s.knee);
        line(s.knee, s.joined || s.onModel ? s.base : Vec3{s.knee.x, s.knee.y, 0});
      }
    }
    if (s.brace) {
      if (!mids) continue;
      if (length(s.base - s.tip) > 1e-6) addFrustum(m, s.tip, s.base, rc, rc);
      addSphere(m, s.tip, rc);
      addSphere(m, s.base, rc);
      continue;
    }
    if (tips) {
      // tip: slightly into the model so the contact fuses with it
      const Vec3 d = normalized(s.tipJoin - s.tip);
      const double tipLen = length(s.tipJoin - s.tip), ballR = z.breakD / 2;
      // the wide end of a tip is the column's: whatever the column is made, thinner or thicker, the tip follows it
      const double tipR = rc;
      if (ballR > z.contactD / 2 && tipLen > 2 * ballR + 0.05) {
        // a break point: a ball that sits in the model itself, nothing between them. Its centre is as far from the
        // surface as makes the circle they share the contact diameter; the penetration pushes it in further.
        const double h = std::sqrt(ballR * ballR - z.contactD * z.contactD / 4);
        const Vec3 ball = s.tip + d * std::max(0.0, h - z.penetration);
        addSphere(m, ball, ballR);
        addFrustum(m, ball, s.tipJoin, z.contactD / 2, tipR);  // the cone starts thin again: the ball stands out of it
      } else {
        addFrustum(m, s.tip - d * z.penetration, s.tipJoin, z.contactD / 2, tipR);
      }
      addSphere(m, s.tipJoin, rc);
    }
    if (mids && length(s.knee - s.tipJoin) > 1e-6) {
      addFrustum(m, s.tipJoin, s.knee, rc, rc);
      addSphere(m, s.knee, rc);
    }
    if (s.joined) {  // the rest runs into the column of another support
      if (!mids) continue;
      if (length(s.base - s.knee) > 1e-6) addFrustum(m, s.knee, s.base, rc, rc);
      // no ball at the joint: a fillet under the part, from a little before the joint down to the other column's
      // axis below it, so the two blend without a bulge (`base` is on that axis)
      // `footDir`: which way the other column runs up there, as long as the fillet runs down along it. Round ends,
      // each a bit thinner than the part it sits in, so that no flat end shows out of either.
      const Vec3 along = length(s.base - s.knee) > 1e-6 ? normalized(s.base - s.knee) : Vec3{0, 0, -1};
      const Vec3 down = length(s.footDir) > 1e-9 ? s.footDir : Vec3{0, 0, 2.5 * rc};
      const Vec3 a = s.base - along * (2 * rc), b = s.base - down;
      const double ra = rc * 0.9, rb = rc * 0.6;
      if (length(b - a) > 1e-6) addFrustum(m, a, b, ra, rb);
      addSphere(m, a, ra);
      addSphere(m, b, rb);
      continue;
    }
    if (s.onModel) {
      const Vec3 up = length(s.footDir) > 1e-9 ? normalized(s.footDir) : Vec3{0, 0, 1};
      const Vec3 foot = s.base + up * z.baseTipLength;
      if (mids && length(s.knee - foot) > 1e-6) {
        addFrustum(m, s.knee, foot, rc, rc);
        addSphere(m, foot, rc);
      }
      // the lower tip on the model is a tip and the base of the support at once
      if (tips || bases) addFrustum(m, s.base - up * z.penetration, foot, z.baseTipContactD / 2, rc);
      continue;
    }
    // base on the plate: a disc and a cone up to the column
    const Vec3 b0{s.knee.x, s.knee.y, 0}, b1{s.knee.x, s.knee.y, z.baseH};
    const double coneH = std::min(z.coneH, std::max(0.0, s.knee.z - z.baseH));
    if (bases) {
      addFrustum(m, b0, b1, z.baseD / 2, z.baseD / 2);
      if (coneH > 0) addFrustum(m, b1, b1 + Vec3{0, 0, coneH}, std::max(rc, z.baseD * z.coneStart), rc);
    }
    if (mids && s.knee.z > z.baseH) addFrustum(m, s.knee, b1, rc, rc);
  }
  return m;
}

std::vector<Support> autoSupport(const Mesh& model, const AutoSupportPreset& preset, const SupportCatalog& cat,
                                 double layerHeight, SupportReport* report, SupportControl* ctl) {
  const std::vector<SupportPoint> pts = findSupportPoints(model, preset, cat, layerHeight, ctl);
  if (ctl && ctl->cancel) return {};
  std::vector<Support> out = buildSupports(model, pts, preset, report);
  if (preset.joinTips > 0) joinNearSupports(model, out, preset.joinTips, preset.joinAngle);
  if (preset.braces) {
    const std::vector<Support> bars = makeBraces(model, out, preset.brace);
    out.insert(out.end(), bars.begin(), bars.end());
  }
  return out;
}

std::vector<SupportCandidate> supportCandidates(const Mesh& model) {
  constexpr double kCell = 0.3;               // one surface sample per cube of this side, mm
  constexpr double kRadii[3] = {0.5, 1, 2};   // the neighbourhoods looked at, mm
  constexpr double kHash = 2;                 // side of the lookup cells: the largest radius
  constexpr double kNoCeiling = 50;           // "material above" when nothing is above, mm
  std::vector<SupportCandidate> out;
  if (model.empty()) return out;
  const TriGrid grid(model, 2.0);
  const Box box = model.bounds();
  const double height = std::max(box.mx.z - box.mn.z, 1e-6);
  const Vec3 centre = (box.mn + box.mx) * 0.5;
  const double halfDiag = std::max(std::hypot(box.mx.x - box.mn.x, box.mx.y - box.mn.y) / 2, 1e-6);
  // samples of the whole surface: a big triangle gets several, then one is kept per cube
  struct Sample {
    Vec3 p, n;
  };
  std::vector<Sample> all;
  {
    std::unordered_map<int64_t, uint32_t> cube;
    auto key = [](const Vec3& p, double c) {
      return (static_cast<int64_t>(std::floor(p.x / c)) & 0x1FFFFF) << 42 |
             (static_cast<int64_t>(std::floor(p.y / c)) & 0x1FFFFF) << 21 | (static_cast<int64_t>(std::floor(p.z / c)) & 0x1FFFFF);
    };
    for (size_t i = 0; i < model.t.size(); ++i) {
      const Vec3 &a = model.v[model.t[i].a], &b = model.v[model.t[i].b], &c = model.v[model.t[i].c];
      const Vec3 n = grid.normal(static_cast<int>(i));
      const int k = std::max(1, static_cast<int>(std::ceil(std::sqrt(triArea(model, static_cast<int>(i)) / (kCell * kCell)))));
      for (int u = 0; u < k; ++u)
        for (int v = 0; u + v < k; ++v) {
          const double s = (u + 1.0 / 3) / k, t = (v + 1.0 / 3) / k;
          const Vec3 p = a + (b - a) * s + (c - a) * t;
          if (cube.emplace(key(p, kCell), static_cast<uint32_t>(all.size())).second) all.push_back({p, n});
        }
    }
  }
  // the samples sorted by lookup cell, to find the neighbours of a point
  auto cellOf = [&](const Vec3& p) {
    return std::array<int, 3>{static_cast<int>(std::floor((p.x - box.mn.x) / kHash)),
                              static_cast<int>(std::floor((p.y - box.mn.y) / kHash)),
                              static_cast<int>(std::floor((p.z - box.mn.z) / kHash))};
  };
  const int nx = static_cast<int>((box.mx.x - box.mn.x) / kHash) + 2, ny = static_cast<int>((box.mx.y - box.mn.y) / kHash) + 2;
  auto flat = [&](const std::array<int, 3>& c) { return (static_cast<int64_t>(c[2]) * ny + c[1]) * nx + c[0]; };
  std::vector<std::pair<int64_t, uint32_t>> byCell(all.size());
  for (uint32_t i = 0; i < all.size(); ++i) byCell[i] = {flat(cellOf(all[i].p)), i};
  std::sort(byCell.begin(), byCell.end());

  std::vector<uint32_t> cands;
  for (uint32_t i = 0; i < all.size(); ++i)
    if (-all[i].n.z >= std::cos(kCandidateMaxAngle * kDeg) && all[i].p.z >= kPlateClearance) cands.push_back(i);
  out.resize(cands.size());
  parallelFor(cands.size(), 256, [&](size_t lo, size_t hi) {
    for (size_t k = lo; k < hi; ++k) {
      const Sample& s = all[cands[k]];
      double lowest[3] = {s.p.z, s.p.z, s.p.z}, highest1 = s.p.z, agree[3] = {0, 0, 0}, sumZ1 = 0, sumNz1 = 0, minDot0 = 1;
      int count[3] = {0, 0, 0}, down1 = 0, down2 = 0;
      const auto c = cellOf(s.p);
      for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int64_t f = flat({c[0] + dx, c[1] + dy, c[2] + dz});
            auto it = std::lower_bound(byCell.begin(), byCell.end(), std::make_pair(f, uint32_t{0}));
            for (; it != byCell.end() && it->first == f; ++it) {
              const Sample& q = all[it->second];
              const double d = length(q.p - s.p);
              for (int r = 0; r < 3; ++r)
                if (d <= kRadii[r]) {
                  lowest[r] = std::min(lowest[r], q.p.z);
                  ++count[r];
                  agree[r] += dot(q.n, s.n);
                }
              const bool down = -q.n.z >= std::cos(kCandidateMaxAngle * kDeg);
              if (d <= kRadii[0]) minDot0 = std::min(minDot0, dot(q.n, s.n));
              if (d <= kRadii[1]) {
                highest1 = std::max(highest1, q.p.z);
                sumZ1 += q.p.z;
                sumNz1 += q.n.z;
                down1 += down;
              }
              if (d <= kRadii[2]) down2 += down;
            }
          }
      double below = s.p.z, above = kNoCeiling, hz = 0;
      const bool overModel = grid.vertical(s.p.x, s.p.y, s.p.z - 1e-4, -1, hz);
      if (overModel) below = s.p.z - hz;
      if (grid.vertical(s.p.x, s.p.y, s.p.z + 1e-4, +1, hz)) above = hz - s.p.z;
      SupportCandidate& o = out[k];
      o.p = s.p;
      o.n = s.n;
      const double n1 = std::max(1, count[1]), n2 = std::max(1, count[2]);
      const double radial = std::hypot(s.p.x - centre.x, s.p.y - centre.y) / halfDiag;
      o.f = {static_cast<float>(std::acos(std::clamp(-s.n.z, -1.0, 1.0)) / kDeg),
             static_cast<float>(s.p.z - box.mn.z),
             static_cast<float>((s.p.z - box.mn.z) / height),
             static_cast<float>(s.p.z - lowest[0]),
             static_cast<float>(s.p.z - lowest[1]),
             static_cast<float>(s.p.z - lowest[2]),
             static_cast<float>(highest1 - s.p.z),
             static_cast<float>(agree[0] / std::max(1, count[0])),
             static_cast<float>(agree[1] / n1),
             static_cast<float>(down1 / n1),
             static_cast<float>(count[1]),
             static_cast<float>(below),
             static_cast<float>(above),
             static_cast<float>(s.p.z - sumZ1 / n1),
             // added for Олежка (the trees before it look at the 14 above only)
             static_cast<float>(s.p.z),
             static_cast<float>(overModel),
             static_cast<float>(agree[2] / n2),
             static_cast<float>(down2 / n2),
             static_cast<float>(down2 * kCell * kCell),
             static_cast<float>(-sumNz1 / n1),
             static_cast<float>(minDot0),
             static_cast<float>(radial),
             static_cast<float>(height),
             static_cast<float>(halfDiag)};
    }
  });
  return out;
}

namespace {
struct LearnedNode {
  int feature;  // -1: a leaf
  float threshold;
  uint32_t left, right;  // a feature at most the threshold goes left
  float value;
};
#include "learned_supports_model.inc"
#include "oleg_model.inc"

// the sum of the trees: a regressor's value, a classifier's log-odds
template <size_t R, size_t N>
double treesSum(double base, const uint32_t (&roots)[R], const LearnedNode (&nodes)[N], const std::array<float, kCandidateFeatures>& f) {
  double raw = base;
  for (uint32_t r : roots) {
    uint32_t k = r;
    while (nodes[k].feature >= 0) k = f[static_cast<size_t>(nodes[k].feature)] <= nodes[k].threshold ? nodes[k].left : nodes[k].right;
    raw += nodes[k].value;
  }
  return raw;
}
double sigmoid(double x) { return 1 / (1 + std::exp(-x)); }
}  // namespace

LearnedSet learnedSet(const std::string& name) {
  return name == "wheels" ? LearnedSet::Wheels : name == "oleg" ? LearnedSet::Oleg : LearnedSet::Other;
}

double learnedScore(LearnedSet set, const std::array<float, kCandidateFeatures>& f) {
  switch (set) {
    case LearnedSet::Wheels: return sigmoid(treesSum(kWheelsBase, kWheelsRoots, kWheelsNodes, f));
    case LearnedSet::Other: return sigmoid(treesSum(kOtherBase, kOtherRoots, kOtherNodes, f));
    case LearnedSet::Oleg: break;
  }
  return sigmoid(treesSum(kOlegPointBase, kOlegPointRoots, kOlegPointNodes, f));
}

std::array<double, kOlegValues> olegValues(const std::array<float, kCandidateFeatures>& f) {
  return {learnedScore(LearnedSet::Oleg, f), treesSum(kOlegContactBase, kOlegContactRoots, kOlegContactNodes, f),
          treesSum(kOlegTipBase, kOlegTipRoots, kOlegTipNodes, f),
          treesSum(kOlegTipLengthBase, kOlegTipLengthRoots, kOlegTipLengthNodes, f),
          sigmoid(treesSum(kOlegBreakBase, kOlegBreakRoots, kOlegBreakNodes, f)),
          treesSum(kOlegBreakDBase, kOlegBreakDRoots, kOlegBreakDNodes, f)};
}

SupportSize olegSize(const std::array<float, kCandidateFeatures>& f, SupportSize base) {
  // what people use stays within these, mm: the trees hardly leave them, the bounds only guard
  constexpr double kContact[2] = {0.1, 0.6}, kTip[2] = {0.3, 2.0}, kTipLength[2] = {0.5, 4.0}, kBreak[2] = {0.2, 0.6};
  const std::array<double, kOlegValues> v = olegValues(f);
  base.contactD = std::clamp(v[1], kContact[0], kContact[1]);
  base.tipD = std::clamp(v[2], kTip[0], kTip[1]);
  base.columnD = base.tipD;  // the column of Lychee is as thick as the tip
  base.tipLength = std::clamp(v[3], kTipLength[0], kTipLength[1]);
  base.breakD = v[4] >= 0.5 ? std::clamp(v[5], kBreak[0], kBreak[1]) : 0;
  return base;
}

OlegCheck olegCheck() {
  OlegCheck c;
  std::copy(std::begin(kOlegCheckFeatures), std::end(kOlegCheckFeatures), c.features.begin());
  std::copy(std::begin(kOlegCheckScores), std::end(kOlegCheckScores), c.expected.begin());
  return c;
}

namespace {

// Whether a circle `d` wide around p on the surface (normal n), `under` mm below it, lies inside the model: false by an edge.
bool footprintInside(const TriGrid& grid, const Vec3& p, const Vec3& n, double d, double under = 0.05) {
  constexpr int kDirs = 8;
  const Vec3 a = normalized(cross(n, std::fabs(n.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0})), b = cross(n, a);
  for (int k = 0; k < kDirs; ++k) {
    const double t = 2 * kPi * k / kDirs;
    if (!grid.inside(p + (a * std::cos(t) + b * std::sin(t)) * (d / 2) - n * under)) return false;
  }
  return true;
}

// A contact by an edge breaks it off with the support. The place nearest to p (it stays, when it is good) with the most
// solid around a contact `contactD` wide, not higher than `rise` mm above p: p and n become that place. False when there
// is none (a rib, a sharp corner): p and n stay.
bool moveOffEdge(const Mesh& model, const TriGrid& grid, Vec3& p, Vec3& n, double contactD, double rise) {
  constexpr double kUnder = 0.15;   // mm: a texture or a bend shallower than this is not an edge
  constexpr double kReach = 0.8, kStep = 0.1, kSnap = 0.3;  // mm: how far to look, how densely, and from how far onto the surface
  constexpr int kDirs = 12;
  const Vec3 a = normalized(cross(n, std::fabs(n.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0})), b = cross(n, a);
  constexpr double kRoom[] = {0.1, 0.2, 0.3};  // mm of solid on every side of the contact, the last one is enough
  constexpr int kEnough = 3;
  const auto roomAt = [&](const Vec3& at, const Vec3& up) {
    int k = 0;
    while (k < kEnough && footprintInside(grid, at, up, contactD + 2 * kRoom[k], kUnder)) ++k;
    return k;
  };
  const Vec3 from = p, fromN = n;
  int most = roomAt(p, n);
  for (int r = 1; most < kEnough && r * kStep < kReach + 1e-9; ++r)
    for (int k = 0; most < kEnough && k < kDirs; ++k) {
      const double t = 2 * kPi * k / kDirs;
      const Vec3 q = from + (a * std::cos(t) + b * std::sin(t)) * (r * kStep);
      if (!grid.inside(q - fromN * kUnder)) continue;  // past the edge: the cheap test first
      double best = kSnap;
      bool found = false;
      Vec3 hit, hn;
      grid.around(q, kSnap, [&](uint32_t i) { found |= nearer(model, model.t[i], q, -std::cos(kCandidateMaxAngle * kDeg), best, hit, hn); });
      if (!found || hit.z > from.z + rise) continue;
      if (const int room = roomAt(hit, hn); room > most) {
        most = room;
        p = hit;
        n = hn;
      }
    }
  return most > 0;
}

// The normal of the underside around p rather than of the one face p is on: an island starts at a corner or a rim, where
// that face may be a sliver turned any way. Rays up from just below, each face weighed by its area; `n` when none meets it.
Vec3 normalAround(const TriGrid& grid, const Vec3& p, const Vec3& n) {
  constexpr double kRadius = 0.4, kReach = 0.5;  // mm across, and up or down from p
  constexpr int kRings = 3, kDirs = 12;
  constexpr double kSteepest = 0.1;  // a face steeper than this (its normal's z) weighs no more than one at it
  Vec3 sum;
  for (int r = 0; r <= kRings; ++r)
    for (int k = 0; k < (r ? kDirs : 1); ++k) {
      const double a = 2 * kPi * k / kDirs, d = kRadius * r / kRings;
      double hz = 0;
      int tri = -1;
      if (!grid.vertical(p.x + d * std::cos(a), p.y + d * std::sin(a), p.z - kReach, +1, hz, &tri) || hz > p.z + kReach) continue;
      const Vec3 f = grid.normal(tri);
      if (f.z < 0) sum = sum + f * ((r ? r : 1.0 / kDirs) / std::max(kSteepest, -f.z));  // an outer ray stands for more
    }
  return length(sum) > 1e-9 ? normalized(sum) : n;
}

// The widest break ball up to `breakD` whose footprint (a circle of its width on the surface at p, just under it)
// stays inside the model, so that no part of the ball hangs past an edge; 0 when none wider than the contact fits.
double fitBreak(const TriGrid& grid, const Vec3& p, const Vec3& n, double breakD, double contactD) {
  constexpr double kShrink = 0.8;
  for (double d = breakD; d > contactD; d *= kShrink)
    if (footprintInside(grid, p, n, d)) return d;
  return 0;
}

}  // namespace

double fittingBreakD(const Mesh& model, const Vec3& p, const Vec3& n, double breakD, double contactD) {
  return fitBreak(TriGrid(model, 2.0), p, n, breakD, contactD);
}

std::vector<SupportPoint> learnedSupportPoints(const Mesh& model, const LearnedOptions& o, const AutoSupportPreset& preset,
                                               const SupportCatalog& cat, double layerHeight, SupportControl* ctl) {
  AutoSupportPreset islandsOnly = preset;
  islandsOnly.overhangs = islandsOnly.stabilization = false;
  std::vector<SupportPoint> pts = findSupportPoints(model, islandsOnly, cat, layerHeight, ctl);
  if (ctl && ctl->cancel) return {};
  const std::vector<SupportCandidate> cs = supportCandidates(model);
  std::vector<double> score(cs.size());
  parallelFor(cs.size(), 1024, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) score[i] = learnedScore(o.set, cs[i].f);
  });
  std::vector<uint32_t> order;
  for (uint32_t i = 0; i < cs.size(); ++i)
    if (score[i] >= o.threshold) order.push_back(i);
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return score[a] > score[b]; });
  const TriGrid grid(model, 2.0);
  if (o.set == LearnedSet::Oleg)
    for (SupportPoint& p : pts) {
      p.n = normalAround(grid, p.p, p.n);
      constexpr double kIslandRise = 0.1;  // mm: an island has to be held from its first layers on
      moveOffEdge(model, grid, p.p, p.n, p.size.contactD, kIslandRise);
    }
  PointSet taken(2.0);
  for (const SupportPoint& p : pts) taken.add(p.p);
  for (uint32_t i : order) {
    if (taken.near(cs[i].p, o.spacing)) continue;
    SupportSize size = o.set == LearnedSet::Oleg ? olegSize(cs[i].f, o.size) : o.size;
    Vec3 p = cs[i].p, n = cs[i].n;
    if (o.set == LearnedSet::Oleg) {
      constexpr double kRise = 0.5;  // mm
      if (!moveOffEdge(model, grid, p, n, size.contactD, kRise) || taken.near(p, o.spacing)) continue;
    }
    taken.add(p);
    if (size.breakD > size.contactD) size.breakD = fitBreak(grid, p, n, size.breakD, size.contactD);
    pts.push_back({p, n, SupportKind::Overhang, size});
  }
  // stabilization (when the preset has it) where the learned points left the faces looking down bare: a smooth slope
  // the model rates low everywhere (an upside-down cone) would else hang on its islands alone
  if (preset.stabilization) {
    AutoSupportPreset stabOnly = preset;
    stabOnly.islands = stabOnly.overhangs = stabOnly.secondary = false;
    for (const SupportPoint& p : findSupportPoints(model, stabOnly, cat, layerHeight, ctl)) {
      if (taken.near(p.p, preset.stabilizationDensity)) continue;
      taken.add(p.p);
      pts.push_back(p);
    }
    if (ctl && ctl->cancel) return {};
  }
  return pts;
}

}  // namespace rs
