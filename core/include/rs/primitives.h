// Parametric primitive solids for quick test prints and calibration models.
#pragma once

#include <vector>

#include "rs/mesh.h"

namespace rs {

// The values are stored (settings primitive/<n>/, --primitive n,...): append new kinds, do not reorder.
enum class PrimitiveKind { Cube, Cylinder, Cone, Pyramid, Sphere, Torus };

inline constexpr int kPrimitiveKindCount = 6;

// Bounding-box size in mm (sx along X, sy along Y, sz along Z), resting on z = 0 and centred in XY.
// Cube: a cuboid sx x sy x sz. Cylinder / Cone: elliptical base sx x sy. Pyramid: rectangular base sx x sy.
// Sphere: an ellipsoid. Torus: outer diameter sx (= sy), tube diameter sz (clamped below sx).
// The result is a closed, outward-oriented mesh with a positive volume.
Mesh makePrimitive(PrimitiveKind kind, double sx, double sy, double sz);

// A closed outline of a flat shape, in mm (the first point is not repeated at the end; either direction).
using Outline = std::vector<Vec2>;

// The shape given by closed outlines, extruded to `height` mm: resting on z = 0, centred in XY, closed and outward
// facing. An outline inside another is a hole of it, one inside that a part again, and so on (even-odd), so the
// outlines of letters go in as they come from a font. Outlines with fewer than three points or no area are dropped;
// empty when nothing is left or height <= 0.
Mesh extrudeOutlines(const std::vector<Outline>& outlines, double height);

}  // namespace rs
