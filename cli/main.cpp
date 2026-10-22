// rs_cli: command line front end for the slicing core.
//   rs_cli slice <model>... -o out.goo [options]
//   rs_cli info  <file.goo>
//   rs_cli layer <file.goo> <index> <out.pgm>
//   rs_cli box   <sx> <sy> <sz> <out.stl>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "rs/goo_reader.h"
#include "rs/job.h"
#include "rs/mesh_io.h"

using namespace rs;

namespace {

void usage() {
  std::puts(
      "usage:\n"
      "  rs_cli slice <model>... -o out.goo [options]\n"
      "      --layer-height <mm>     (default 0.05)\n"
      "      --exposure <s>          normal layers (default 3)\n"
      "      --bottom-exposure <s>   (default 36)\n"
      "      --bottom-layers <n>     (default 4)\n"
      "      --transition <n>        exposure ramp layers (default 10)\n"
      "      --aa <1|2|4|8>          1 = binary mask, others = anti-aliased (default 1)\n"
      "      --rotate <rx,ry,rz>     degrees, applied to every model\n"
      "      --scale <factor>\n"
      "      --gap <mm>              spacing between several models (default 5)\n"
      "      --threads <n>\n"
      "  rs_cli info  <file.goo>\n"
      "  rs_cli layer <file.goo> <index> <out.pgm>\n"
      "  rs_cli box   <sx> <sy> <sz> <out.stl>");
}

int cmdInfo(const char* path) {
  GooInfo g;
  std::string err;
  if (!readGooInfo(path, g, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  std::printf("file         : %s (%llu bytes)\n", path, static_cast<unsigned long long>(g.fileSize));
  std::printf("format       : Goo %s, md5 %s\n", g.version.c_str(), g.md5Ok ? "OK" : "MISMATCH");
  std::printf("software     : %s %s (%s)\n", g.software.c_str(), g.softwareVersion.c_str(), g.created.c_str());
  std::printf("printer      : %s / %s, profile '%s'\n", g.machineName.c_str(), g.machineType.c_str(), g.profileName.c_str());
  std::printf("image        : %d x %d px in %d section(s), %d-bit gray, mirror x=%d y=%d\n", g.xres, g.yres, g.partitions,
              g.pixelBitWidth, g.mirrorX, g.mirrorY);
  std::printf("display      : %.2f x %.2f x %.2f mm\n", g.dispW, g.dispH, g.dispZ);
  std::printf("layers       : %u x %.3f mm, bottom %u, transition %d\n", g.layerCount, g.layerHeight, g.bottomLayers,
              g.transition);
  std::printf("exposure     : %.2f s (bottom %.2f s)\n", g.exposure, g.bottomExposure);
  std::printf("estimate     : %u s, %.1f mm3, %.2f g\n", g.printSeconds, g.volume, g.grams);
  return g.md5Ok ? 0 : 2;
}

int cmdLayer(const char* path, int index, const char* outPath) {
  GooInfo g;
  std::string err;
  std::vector<uint8_t> lv;
  if (!readGooInfo(path, g, err) || !readGooLayer(path, g, static_cast<uint32_t>(index), lv, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  const int maxLevel = (1 << g.pixelBitWidth) - 1;
  std::ofstream f(outPath, std::ios::binary);
  f << "P5\n" << g.xres << " " << g.yres << "\n255\n";
  std::vector<uint8_t> row(static_cast<size_t>(g.xres));
  for (int y = 0; y < g.yres; ++y) {
    for (int x = 0; x < g.xres; ++x) row[static_cast<size_t>(x)] = static_cast<uint8_t>(lv[static_cast<size_t>(y) * g.xres + x] * 255 / maxLevel);
    f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
  }
  return f ? 0 : 1;
}

int cmdSlice(int argc, char** argv) {
  std::vector<std::string> models;
  std::string out;
  SliceJobInput job;
  job.printer = jupiter2Printer();
  job.print = defaultPrintProfile();
  job.resin = defaultResin();
  Vec3 rot;
  double scale = 1, gap = 5;
  JobControl ctl;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    auto val = [&]() -> const char* { return i + 1 < argc ? argv[++i] : (usage(), std::exit(1), "") ; };
    if (a == "-o") out = val();
    else if (a == "--layer-height") job.print.layerHeight = std::atof(val());
    else if (a == "--exposure") job.print.exposure = std::atof(val());
    else if (a == "--bottom-exposure") job.print.bottomExposure = std::atof(val());
    else if (a == "--bottom-layers") job.print.bottomLayers = std::atoi(val());
    else if (a == "--transition") job.print.transitionLayers = std::atoi(val());
    else if (a == "--aa") job.print.antiAlias = std::atoi(val());
    else if (a == "--scale") scale = std::atof(val());
    else if (a == "--gap") gap = std::atof(val());
    else if (a == "--threads") ctl.threads = std::atoi(val());
    else if (a == "--rotate") std::sscanf(val(), "%lf,%lf,%lf", &rot.x, &rot.y, &rot.z);
    else if (!a.empty() && a[0] == '-') {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      return 1;
    } else models.push_back(a);
  }
  if (models.empty() || out.empty()) {
    usage();
    return 1;
  }
  std::vector<Mesh> meshes;
  for (const std::string& path : models) {
    Mesh m;
    std::string err;
    if (!loadMesh(path, m, err)) {
      std::fprintf(stderr, "error: %s\n", err.c_str());
      return 1;
    }
    Placement pl;
    pl.rotationDeg = rot;
    pl.scale = {scale, scale, scale};
    meshes.push_back(m.placed(pl));
    std::printf("loaded %s: %zu triangles\n", path.c_str(), m.t.size());
  }
  SliceReport rep;
  arrangeOnPlatform(meshes, job.printer, gap, &rep.warnings);
  for (const Mesh& m : meshes) job.mesh.append(m);

  ctl.progress = [](int done, int total) {
    if (done == total || done % 25 == 0) std::printf("\rlayers %d/%d", done, total), std::fflush(stdout);
  };
  const auto t0 = std::chrono::steady_clock::now();
  std::string err;
  SliceReport report;
  if (!sliceToGoo(job, out, &ctl, &report, err)) {
    std::fprintf(stderr, "\nerror: %s\n", err.c_str());
    return 1;
  }
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("\nwrote %s in %.1f s\n", out.c_str(), secs);
  std::printf("layers %d, volume %.1f mm3, resin %.2f g, estimated print time %.0f min\n", report.layerCount,
              report.volumeMm3, report.grams, report.printSeconds / 60.0);
  for (const auto& w : rep.warnings) std::printf("warning: %s\n", w.c_str());
  for (const auto& w : report.warnings) std::printf("warning: %s\n", w.c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage();
    return 1;
  }
  const std::string cmd = argv[1];
  if (cmd == "slice") return cmdSlice(argc, argv);
  if (cmd == "info" && argc >= 3) return cmdInfo(argv[2]);
  if (cmd == "layer" && argc >= 5) return cmdLayer(argv[2], std::atoi(argv[3]), argv[4]);
  if (cmd == "box" && argc >= 6) {
    std::string err;
    Mesh m = Mesh::makeBox(std::atof(argv[2]), std::atof(argv[3]), std::atof(argv[4]));
    if (!saveSTL(argv[5], m, err)) {
      std::fprintf(stderr, "error: %s\n", err.c_str());
      return 1;
    }
    return 0;
  }
  usage();
  return 1;
}
