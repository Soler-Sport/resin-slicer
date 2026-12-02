// End-to-end slicing job: mesh -> layers -> raster -> Goo v5.1 file.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "rs/mesh.h"
#include "rs/profile.h"

namespace rs {

struct SliceJobInput {
  Mesh mesh;  // world coordinates: XY centred on the platform origin, z >= 0
  // When given, the layers are cut from these instead of `mesh` (which still gives the bounds and the previews):
  // each shape once, its contours then moved to every one of its XY offsets. Copies of a model are one shape.
  struct Shape {
    Mesh mesh;                  // at its height, XY as for an offset of 0
    std::vector<Vec2> offsets;  // where its copies stand
  };
  std::vector<Shape> shapes;
  Mesh cuts;  // closed solids taken out of every layer (drain holes), world coordinates
  PrinterProfile printer;
  PrintProfile print;
  ResinProfile resin;
  std::string softwareName = "resin_slicer";
  std::string softwareVersion = "0.1.0";
};

struct SliceReport {
  int layerCount = 0;
  double printSeconds = 0;
  double volumeMm3 = 0, grams = 0, cost = 0;
  int openChains = 0;
  // the layer that pulls hardest on the vat film: the largest cured area, and the force filmPeelKgf gives it
  int peakLayer = -1;
  double peakAreaMm2 = 0, peakKgf = 0;
  std::vector<float> layerAreaMm2;  // the cured area of every layer, for the load graph
  std::vector<std::string> warnings;
};

struct JobControl {
  std::atomic<bool> cancel{false};
  // Called from worker threads (serialised by the job); `done` counts finished layers.
  std::function<void(int done, int total)> progress;
  int threads = 0;  // 0 = hardware concurrency
};

// Slices and writes the file format selected by in.printer.format (Goo v5.1 or CTB v5).
bool sliceToFile(const SliceJobInput& in, const std::string& outPath, JobControl* ctl, SliceReport* report,
                 std::string& err);
inline bool sliceToGoo(const SliceJobInput& in, const std::string& outPath, JobControl* ctl, SliceReport* report,
                       std::string& err) {
  return sliceToFile(in, outPath, ctl, report, err);
}

// Center: rows along X, the set in the middle of the usable area. XSide: rows along X against its front (low Y)
// edge. YSide: columns along Y against its left (low X) edge. The set stays centred along the edge.
enum class ArrangeAlign { Center, XSide, YSide };

// Drops every mesh onto the platform (z = 0) and tiles them with `gap` mm between bounding boxes, placed by `align`.
void arrangeOnPlatform(std::vector<Mesh>& meshes, const PrinterProfile& printer, double gap,
                       std::vector<std::string>* warnings = nullptr, ArrangeAlign align = ArrangeAlign::Center);

}  // namespace rs
