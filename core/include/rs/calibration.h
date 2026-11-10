// Calibration prints. The exposure matrix is a plate of small bricks of which every one gets a different exposure time,
// all in one print: the layers of the bricks are exposed one after another at the same height, and after each
// exposure the bricks that have had their time are masked out of the next one. A brick then shows whether its time was
// too short (soft, shrunken, falls apart) or too long (the small holes in it close up, the edges spread out).
#pragma once

#include <string>
#include <vector>

#include "rs/job.h"
#include "rs/slicer.h"

namespace rs {

struct ExposureMatrixSpec {
  int columns = 4, rows = 2;  // bricks on the plate
  double firstExposure = 2.0;  // s: the shortest time
  double step = 0.5;           // s: each next brick (reading order, row after row) gets this much more
  double brickSize = 14;       // mm, the side of a square brick
  double gap = 4;              // mm between bricks
  double height = 3;           // mm of the bricks above their solid bottom (the bottom layers of the profile)
};

// The time of brick k (0 based, row after row from the front left).
inline double exposureMatrixTime(const ExposureMatrixSpec& s, int k) { return s.firstExposure + s.step * k; }

// "2", "2.5", "2.55": the time as written on its brick.
std::string exposureLabel(double seconds);

// One brick centred on the origin: a square with four holes of 0.4 .. 1.0 mm (they close up when the exposure is too
// long) and the time written as holes through it in seven-segment digits. `solid`: the bare square (the bottom layers).
// Outer boundaries run counter-clockwise, holes clockwise; holes do not overlap.
std::vector<Contour> exposureBrick(double size, const std::string& label, bool solid);

// Writes the print for the printer and print profile given (the profile's layer height, bottom layers, bottom exposure,
// lift and waits are used; the normal exposure is replaced by the times of the matrix, and its transition layers and
// edge compensation are left out). The bricks are centred on the usable area of the plate. False, with `err`, when the
// matrix does not fit the plate or the printer cannot be written.
bool sliceExposureMatrix(const ExposureMatrixSpec& spec, const PrinterProfile& printer, const PrintProfile& print,
                         const ResinProfile& resin, const std::string& outPath, SliceReport* report, std::string& err);

}  // namespace rs
