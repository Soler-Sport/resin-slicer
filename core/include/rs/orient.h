// Auto-orientation: the turn of a model that suits a resin print best, from three measures of every direction that
// could be up (the area to support, the largest layer and the height).
#pragma once

#include <atomic>

#include "rs/mesh.h"

namespace rs {

struct OrientOptions {
  // Faces tilted from the vertical by less than this print on their own (AutoSupportPreset::ignoreOverhangUnder).
  double overhangAngle = 40;
  // How much each measure counts, each against what it typically is over all directions (1: as much as the others).
  double weightSupports = 1;  // the area under the faces that need supports, seen from below
  double weightSection = 1;   // the largest layer: how hard the print pulls on the film
  double weightHeight = 0.5;  // the height: how many layers, how long the print takes
  int directions = 240;       // directions tried over the whole sphere before the best one is refined
};

// What one direction gives, as `up` would stand.
struct OrientScore {
  // mm²: the faces that look down steeper than overhangAngle, projected on the plate (those a little less steep in
  // part), and 4 mm² for every lowest point (a corner or a tip pointing down)
  double supportArea = 0;
  double maxSection = 0;  // mm², the largest of 64 cross-sections across the height
  double height = 0;      // mm
};
OrientScore orientScore(const Mesh& mesh, const Vec3& up, double overhangAngle);

struct OrientResult {
  Vec3 up{0, 0, 1};  // the direction of the mesh, as it stands, that the turn makes +Z
  Mat3 rotation;     // the turn: the shortest one taking `up` to +Z (identity when it stays as it is)
  OrientScore before, after;
  bool turned = false;  // false when no direction is clearly better than the way it stands
};
// Returns the model as it stands (`turned` false) when cancelled.
OrientResult autoOrient(const Mesh& mesh, const OrientOptions& o = {}, const std::atomic<bool>* cancel = nullptr);

// The shortest turn that takes the unit vector `from` to `to` (a half turn about a perpendicular axis when they are
// opposite).
Mat3 rotationBetween(const Vec3& from, const Vec3& to);

}  // namespace rs
