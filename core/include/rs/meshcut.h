// Cutting a solid with a plane and taking it apart into its separate pieces.
#pragma once

#include <vector>

#include "rs/mesh.h"

namespace rs {

struct CutResult {
  Mesh above;  // the part on the side the normal points to
  Mesh below;
  int capLoops = 0;  // closed outlines the cut made on each side (rings with holes count as one)
};

// Cuts a closed solid with the plane through `point` with the given normal. Both parts are closed again by a flat
// cap; a cut through a hollow part leaves the cavity open in the cap. A part the plane does not touch comes out
// whole on its side. Triangles lying in the plane are replaced by the caps.
CutResult cutMesh(const Mesh& mesh, const Vec3& point, const Vec3& normal);

// The separate pieces of a mesh: groups of triangles that share vertices (after welding the coinciding ones).
// Largest first. A connected mesh comes back as one piece.
std::vector<Mesh> splitShells(const Mesh& mesh);

}  // namespace rs
