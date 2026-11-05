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

// Drops every mesh onto the platform (z = 0) and tiles them with `gap` mm between bounding boxes,
// centred around the platform origin. A lone mesh is simply centred.
void arrangeOnPlatform(std::vector<Mesh>& meshes, const PrinterProfile& printer, double gap,
                       std::vector<std::string>* warnings = nullptr);

}  // namespace rs
