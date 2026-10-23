// Parametric primitive solids for quick test prints and calibration models.
#pragma once

#include "rs/mesh.h"

namespace rs {

enum class PrimitiveKind { Box, Cylinder, Cone, Pyramid, Sphere, Torus };

inline constexpr int kPrimitiveKindCount = 6;

// Bounding-box size in mm (sx along X, sy along Y, sz along Z), resting on z = 0 and centred in XY.
// Box: a cuboid. Cylinder / Cone: elliptical base sx x sy. Pyramid: rectangular base sx x sy.
// Sphere: an ellipsoid. Torus: outer diameter sx (= sy), tube diameter sz (clamped below sx).
// The result is a closed, outward-oriented mesh with a positive volume.
Mesh makePrimitive(PrimitiveKind kind, double sx, double sy, double sz);

}  // namespace rs
