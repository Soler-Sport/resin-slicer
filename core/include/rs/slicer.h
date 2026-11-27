// Cuts a triangle mesh with horizontal planes and returns closed contours per layer.
#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "rs/mesh.h"

namespace rs {

// Closed polygon in mm (platform coordinates). Winding is consistent with the mesh surface:
// outer boundaries and holes have opposite orientation, so a non-zero fill rule gives the cross section.
using Contour = std::vector<Vec2>;

// Moves the edges of a layer sideways by `d` mm: positive grows the solid (outer boundaries go out, holes close up),
// negative shrinks it. Corners are mitred (at most three times d out), edges turned over by the move are collapsed, and
// a contour that shrinks to nothing or turns inside out is dropped. Meant for compensations of a few tenths of a
// millimetre; features thinner than 2 * |d| vanish. The side of the material comes from the layer itself: the contour
// of the largest area is an outer boundary.
void offsetContours(std::vector<Contour>& contours, double d);

struct SliceStats {
  int openChains = 0;  // chains that never closed (non-watertight mesh)
};

class MeshSlicer;

// The cured area of every layer, mm², from the contours and without a raster: quick enough to follow the scene as it
// changes. Shells that overlap count twice where they overlap (the raster of a real slice counts them once).
// Returns nothing when `cancel` is set while it runs.
std::vector<float> layerAreas(const Mesh& mesh, double layerHeight, const std::atomic<bool>* cancel = nullptr);

class MeshSlicer {
 public:
  // Layer i is cut at z = (i + 0.5) * layerHeight.
  MeshSlicer(const Mesh& mesh, double layerHeight, int layerCount);

  void slice(int layer, std::vector<Contour>& out, SliceStats* stats = nullptr) const;

  static int layerCountFor(double zMax, double layerHeight);

 private:
  const Mesh& mesh_;
  double h_;
  int n_;
  std::vector<uint32_t> start_;  // CSR offsets: triangles whose z-range touches each layer
  std::vector<uint32_t> tris_;
};

}  // namespace rs
