// Tools that change the solid itself: checking and repairing a mesh, hollowing it and drain holes.
#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "rs/mesh.h"

namespace rs {

// What is wrong with a mesh, counted after welding vertices that coincide.
struct MeshCheck {
  int triangles = 0;
  int shells = 0;        // connected parts
  int openEdges = 0;     // edges of one triangle only
  int holes = 0;         // closed loops of open edges
  int badEdges = 0;      // edges of three or more triangles
  int flippedEdges = 0;  // edges whose two triangles face opposite ways
  int duplicates = 0;    // triangles repeating another one
  int excessShells = 0;  // parts wholly inside another part and facing outwards: they add nothing to the print
  // pairs of triangles that pass through each other (findSelfIntersections); -1: not looked for, as checkMesh does not
  int selfIntersections = -1;
  bool ok() const { return openEdges == 0 && badEdges == 0 && flippedEdges == 0 && duplicates == 0; }
};
MeshCheck checkMesh(const Mesh& mesh);

// The triangles of a mesh that pass through other triangles of it: a fold, or parts pushed into each other. Neighbours
// along an edge never count, nor does touching (a corner or an edge on a face, faces lying on each other). The slicer
// unites what crosses, so a print does not need them gone; they show where a boolean or a hollowing may stumble.
struct SelfIntersections {
  size_t pairs = 0;                 // crossing pairs of triangles
  std::vector<uint32_t> triangles;  // the triangles in them, sorted, as indices into mesh.t
};
// Empty when `cancel` is set while it runs.
SelfIntersections findSelfIntersections(const Mesh& mesh, const std::atomic<bool>* cancel = nullptr);

struct RepairOptions {
  bool orient = true;        // make each part face one way and outwards
  bool closeHoles = true;    // close the holes (needs the faces turned first, so it implies `orient`)
  bool removeExcess = false; // remove the parts counted as excessShells
};

struct RepairReport {
  MeshCheck before, after;
  int duplicatesRemoved = 0;
  int facesFlipped = 0;
  int shellsTurned = 0;  // parts that were inside out as a whole
  int holesFilled = 0;
  int shellsRemoved = 0;
};

// Welds coinciding vertices, removes repeated triangles, then does what the options ask. A closed part lying
// inside another one and facing inwards is a cavity and stays so. Parts that pass through each other are left as
// they are: the non-zero fill rule of the slicer already unites them.
Mesh repairMesh(const Mesh& mesh, RepairReport* report = nullptr, const RepairOptions& options = {});

struct HollowOptions {
  double wall = 2.0;     // mm
  double voxel = 0;      // cell of the working grid, mm; 0 = a third of the wall
  long long maxCells = 24000000;  // the cell grows when the grid would be larger
};

struct HollowReport {
  double voxel = 0;         // the cell really used
  int cavities = 0;
  double cavityVolume = 0;  // mm³
};

struct HollowControl {
  std::atomic<bool> cancel{false};
  std::atomic<int> percent{0};
};

// The inner surface of a closed solid hollowed with the given wall: closed shells facing into the cavity, which
// make the cavity empty when appended to the solid. Empty when the walls leave no room for a cavity or on cancel.
Mesh hollowShell(const Mesh& solid, const HollowOptions& options, HollowReport* report = nullptr,
                 HollowControl* control = nullptr);

// A drain hole, in the coordinates of its model: it goes from `center` on the surface along `axis` (unit, into the
// model) for `depth`.
struct DrainHole {
  Vec3 center, axis{0, 0, 1};
  double radius = 1.5, depth = 5;
};

// The closed cylinder removed from every layer. It starts a little outside the surface, so that a curved surface
// is opened over the whole circle.
Mesh holeCutter(const DrainHole& hole);

}  // namespace rs
