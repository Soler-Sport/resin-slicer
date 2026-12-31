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
  // The extended repair. mm: the vertices of open edges closer than this are welded together, which sews up the
  // cracks between pieces of a surface before any hole is closed (0: only the vertices that coincide).
  double stitch = 0;
  // mm: the parts that fit in a box with a diagonal shorter than this are removed, as the dust of a scan (0: none).
  double minPartSize = 0;
};

struct RepairReport {
  MeshCheck before, after;
  int duplicatesRemoved = 0;
  int facesFlipped = 0;
  int shellsTurned = 0;  // parts that were inside out as a whole
  int holesFilled = 0;
  int shellsRemoved = 0;
  int verticesStitched = 0;  // vertices of open edges welded onto others (stitch)
  int partsRemoved = 0;      // parts smaller than minPartSize
};

// Welds coinciding vertices, removes repeated triangles, then does what the options ask. A closed part lying
// inside another one and facing inwards is a cavity and stays so. Parts that pass through each other are left as
// they are: the non-zero fill rule of the slicer already unites them.
Mesh repairMesh(const Mesh& mesh, RepairReport* report = nullptr, const RepairOptions& options = {});

// A lattice left standing in the cavity and grown into its wall, so that thin walls do not sag or crack. Its open
// space is one piece in every cavity, so the resin leaves through the same drain hole. Braced: upright posts and
// braces between them at 45 degrees or steeper, every part of it rests on what is below, so it prints without
// supports. Cubic: rods along the three axes, its level rods hang between the posts as bridges. Posts: the upright
// posts alone, the lightest and the easiest to drain. (The values are stored in settings: new kinds go at the end.)
enum class InfillKind { None, Braced, Cubic, Posts };

struct HollowOptions {
  double wall = 2.0;     // mm
  double voxel = 0;      // cell of the working grid, mm; 0 = a third of the wall (and of the infill rods)
  long long maxCells = 24000000;  // the cell grows when the grid would be larger
  InfillKind infill = InfillKind::None;
  double infillCell = 8;  // mm: from post to post
  // mm: from one level where the braces or the level rods meet the posts to the next; 0 = as infillCell. For the
  // braces it sets their slope (equal to the cell: 45 degrees), and it is never less than the cell there, so that
  // they stay 45 degrees or steeper and print without supports.
  double infillCellZ = 0;
  double infillThickness = 1.2;     // mm: of the upright posts, at most 0.45 of the cell
  double infillBraceThickness = 0;  // mm: of the braces and the level rods, 0 = as the posts; at most 0.45 of a step
};

// Ready-made steps and rods of an infill. Custom is any other set.
enum class InfillPreset { Light, Medium, Strong, Custom };
// Sets the steps and the rods of the preset (Custom leaves them as they are); the kind of the infill stays.
void applyInfillPreset(HollowOptions& options, InfillPreset preset);
// The preset whose steps and rods these options have, Custom when none.
InfillPreset infillPresetOf(const HollowOptions& options);

struct HollowReport {
  double voxel = 0;         // the cell really used
  int cavities = 0;
  double cavityVolume = 0;  // mm³, without the infill
  // the rods of the infill really made, mm (0 without): thicker than asked when the grid had to be coarse, as thin
  // rods would break into bits floating in the cavity. The posts, then the braces or level rods (0 for posts only).
  double infillThickness = 0;
  double infillBraceThickness = 0;
  int infillPockets = 0;  // bits of a cavity the infill cut off from the rest; they are made solid, not to trap resin
};

struct HollowControl {
  std::atomic<bool> cancel{false};
  std::atomic<int> percent{0};
};

// The inner surface of a closed solid hollowed with the given wall: closed shells facing into the cavity, which
// make the cavity empty when appended to the solid. Empty when the walls leave no room for a cavity or on cancel.
Mesh hollowShell(const Mesh& solid, const HollowOptions& options, HollowReport* report = nullptr,
                 HollowControl* control = nullptr);

// The wrap ("покрытие внешней поверхности"): one closed surface around the outside of a mesh that may be broken.
// Gaps and holes narrower than `gap` are closed over, parts passing through each other are united, and whatever the
// outside cannot reach is filled: parts inside other parts, cavities, inside-out pieces. Elsewhere the surface
// follows the mesh within about a cell of the grid; details smaller than a cell are smoothed away, and so are
// sheets thinner than a cell, which have no inside. Corners that go inwards (the inner corner of an L) fill in with a
// rounding of half the gap, as the narrow gaps do.
struct WrapOptions {
  double gap = 1.0;     // mm: the widest gap that is closed over
  double voxel = 0;     // cell of the working grid, mm; 0 = a quarter of the gap
  long long maxCells = 24000000;  // the cell grows when the grid would be larger (and the gap with it, see below)
  bool closeHoles = true;  // close the holes first, as repairMesh does: a wider one would let the outside in
};

struct WrapReport {
  double voxel = 0;  // the cell really used
  double gap = 0;    // the gap really closed: never less than two cells
  int holesFilled = 0;  // closed first (closeHoles)
};

// Empty for an empty mesh or on cancel; `control` gives the progress as for hollowShell.
Mesh wrapMesh(const Mesh& mesh, const WrapOptions& options = {}, WrapReport* report = nullptr,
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
