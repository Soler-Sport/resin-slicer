// Cuts a triangle mesh with horizontal planes and returns closed contours per layer.
#pragma once

#include <cstdint>
#include <vector>

#include "rs/mesh.h"

namespace rs {

// Closed polygon in mm (platform coordinates). Winding is consistent with the mesh surface:
// outer boundaries and holes have opposite orientation, so a non-zero fill rule gives the cross section.
using Contour = std::vector<Vec2>;

struct SliceStats {
  int openChains = 0;  // chains that never closed (non-watertight mesh)
};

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
