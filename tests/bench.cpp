// Timing of the heavy stages on a large model: rs_bench [rows, 700 = about 1 million triangles].
// Not a test: it is run by hand to compare speed before and after a change.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "rs/job.h"
#include "rs/mesh_io.h"
#include "rs/meshtools.h"
#include "rs/preview.h"
#include "rs/slicer.h"
#include "rs/supports.h"

using namespace rs;

namespace {

// A closed, bumpy ball standing `lift` mm above the plate: overhangs and small features all over.
Mesh bumpyBall(int rows, double lift) {
  constexpr double kPi = 3.14159265358979323846;
  const int cols = rows * 2;
  Mesh m;
  auto at = [&](double th, double ph) {
    const double r = 40 * (1 + 0.08 * std::sin(7 * th) * std::cos(9 * ph) + 0.03 * std::sin(23 * th) * std::sin(19 * ph));
    return Vec3{r * std::sin(th) * std::cos(ph), r * std::sin(th) * std::sin(ph), r * std::cos(th) + 45 + lift};
  };
  m.v.push_back(at(0, 0));
  for (int i = 1; i < rows; ++i)
    for (int j = 0; j < cols; ++j) m.v.push_back(at(kPi * i / rows, 2 * kPi * j / cols));
  m.v.push_back(at(kPi, 0));
  const uint32_t top = 0, bottom = static_cast<uint32_t>(m.v.size() - 1);
  auto id = [&](int i, int j) { return 1 + static_cast<uint32_t>((i - 1) * cols + (j % cols)); };
  for (int j = 0; j < cols; ++j) {
    m.t.push_back({top, id(1, j), id(1, j + 1)});
    m.t.push_back({bottom, id(rows - 1, j + 1), id(rows - 1, j)});
  }
  for (int i = 1; i + 1 < rows; ++i)
    for (int j = 0; j < cols; ++j) {
      m.t.push_back({id(i, j), id(i + 1, j), id(i + 1, j + 1)});
      m.t.push_back({id(i, j), id(i + 1, j + 1), id(i, j + 1)});
    }
  return m;
}

template <typename F>
void timed(const char* name, F&& f) {
  const auto t0 = std::chrono::steady_clock::now();
  f();
  const std::chrono::duration<double> d = std::chrono::steady_clock::now() - t0;
  std::printf("%-28s %8.2f s\n", name, d.count());
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  const int rows = argc > 1 ? std::atoi(argv[1]) : 700;
  const std::string dir = std::filesystem::temp_directory_path().string();
  const std::string stl = dir + "/rs_bench.stl", goo = dir + "/rs_bench.goo";
  std::printf("threads available: %u\n", std::thread::hardware_concurrency());

  Mesh model;
  timed("make model", [&] { model = bumpyBall(rows, 5); });
  std::printf("triangles: %zu\n", model.t.size());
  std::string err;
  timed("save STL", [&] { saveSTL(stl, model, err); });
  Mesh loaded;
  timed("load STL", [&] { loadMesh(stl, loaded, err); });
  std::printf("loaded triangles: %zu\n", loaded.t.size());

  Placement pl;
  pl.rotationDeg = {10, 20, 30};
  timed("place (move/turn a model)", [&] { volatile size_t n = model.placed(pl).v.size(); (void)n; });
  timed("volume and bounds", [&] { volatile double v = model.volume() + model.bounds().mx.z; (void)v; });
  timed("prepare layers (slicer)", [&] { MeshSlicer s(model, 0.05, MeshSlicer::layerCountFor(model.bounds().mx.z, 0.05)); });

  timed("film load estimate", [&] { layerAreas(model, 0.05); });

  timed("check mesh", [&] { checkMesh(model); });
  timed("repair mesh", [&] { repairMesh(model); });
  HollowOptions ho;
  ho.wall = 2;
  HollowReport hr;
  Mesh shell;
  timed("hollow (wall 2 mm)", [&] { shell = hollowShell(model, ho, &hr); });
  std::printf("  cell %.3f mm, cavity %.0f mm3, shell triangles %zu\n", hr.voxel, hr.cavityVolume, shell.t.size());

  const SupportCatalog cat = defaultSupportCatalog();
  const AutoSupportPreset preset = cat.presets.front();
  std::vector<SupportPoint> pts;
  timed("support points", [&] { pts = findSupportPoints(model, preset, cat, 0.05); });
  std::printf("  points: %zu\n", pts.size());
  std::vector<Support> supports;
  SupportReport sr;
  timed("build supports", [&] { supports = buildSupports(model, pts, preset, &sr); });
  std::printf("  supports: %d (pillars %d, tilted %d, on model %d)\n", sr.total(), sr.pillars, sr.tilted, sr.onModel);
  Mesh supMesh;
  timed("support geometry", [&] { supMesh = supportMesh(supports); });

  timed("preview picture", [&] { renderPreview565(model, 290); });
  SliceJobInput in;
  in.mesh = model;
  SliceReport rep;
  timed("slice to file (all layers)", [&] {
    if (!sliceToFile(in, goo, nullptr, &rep, err)) std::printf("  error: %s\n", err.c_str());
  });
  std::printf("  layers %d, volume %.0f mm3\n", rep.layerCount, rep.volumeMm3);

  std::error_code ec;
  std::filesystem::remove(stl, ec);
  std::filesystem::remove(goo, ec);
  return 0;
}
