// Boolean operations on closed solids: union, difference, intersection.
#pragma once

#include <atomic>

#include "rs/mesh.h"

namespace rs {

enum class BoolOp { Union, Difference, Intersection };

struct BoolReport {
  bool cancelled = false;  // `cancel` was set: the result is empty
  bool tooBig = false;  // refused: more triangles than `maxTriangles` (BSP splitting makes more of them)
  int triangles = 0;    // of the result
};

// a OP b for two closed solids whose triangles face outwards (run repairMesh first when unsure). The result is a
// welded mesh; where two surfaces touch exactly it may keep hairline cracks, which the slicer does not mind (it
// fills layers by the winding rule). Empty when nothing is left. Works on a binary space partition of both meshes,
// so it is meant for models of up to a few hundred thousand triangles together.
Mesh booleanMesh(const Mesh& a, const Mesh& b, BoolOp op, BoolReport* report = nullptr, size_t maxTriangles = 400000,
                 const std::atomic<bool>* cancel = nullptr);

}  // namespace rs
