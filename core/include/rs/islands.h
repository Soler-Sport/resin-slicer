// The island search of the sliced plate: parts of a layer that rest on nothing of the layer below. Such a part is
// cured on the film with nothing to hold it to the print, so it sticks to the film or drifts off in the vat. The first
// layer rests on the plate. The search goes over the layers as they will be exposed (the supports, the raft and the
// edge compensation in, the drain holes out), so an island it reports is one the file would have.
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <vector>

#include "rs/mesh.h"
#include "rs/slicer.h"

namespace rs {

struct LayerIsland {
  int layer = 0;       // 0 based, as MeshSlicer counts them
  double area = 0;     // mm²
  Vec2 center;         // the centre of its pixels, mm
  Vec2 mn, mx;         // the box around its pixels, mm
  double resting = 0;  // mm² of it over the layer below (less than IslandSearch::minRest)
};

struct IslandSearch {
  double pixel = 0.05;  // the grid of the search, mm (the printer's pixel to see what the file holds)
  double minArea = 0;   // smaller islands are not reported, mm²
  // A part rests on the layer below when at least this much of it (mm²) lies over it; 0: a single pixel is enough.
  double minRest = 0;
  int threads = 0;  // 0 = hardware concurrency
};

struct IslandControl {
  std::atomic<bool> cancel{false};
  std::function<void(int done, int total)> progress;  // layers searched, from worker threads (serialised)
};

// One layer as it will be exposed: its contours, and what is taken out of it (may stay empty). Called from several
// worker threads at once.
using LayerContours = std::function<void(int layer, std::vector<Contour>& solid, std::vector<Contour>& cut)>;

// The islands of layers 1 .. layerCount - 1 within `bounds` (XY, mm), by layer and then in row order. Empty on cancel.
std::vector<LayerIsland> findLayerIslands(const LayerContours& layers, int layerCount, const Box& bounds,
                                          const IslandSearch& o = {}, IslandControl* ctl = nullptr);
// The same over a mesh cut at `layerHeight`, without compensation or holes.
std::vector<LayerIsland> findLayerIslands(const Mesh& mesh, double layerHeight, const IslandSearch& o = {},
                                          IslandControl* ctl = nullptr);

// The step under it, on the set runs of two layers in row order (runs of a row do not overlap): the parts of `layer`
// (8-connected) with fewer than max(1, minRestPixels) pixels over a set pixel of `below`.
struct PixelRun {
  int y = 0, x0 = 0, x1 = 0;  // x1 included
};
struct RunIsland {
  std::vector<size_t> runs;  // indices into `layer`, in row order
  long long pixels = 0, resting = 0;
};
std::vector<RunIsland> islandsOfRuns(const std::vector<PixelRun>& below, const std::vector<PixelRun>& layer,
                                     long long minRestPixels = 0);

}  // namespace rs
