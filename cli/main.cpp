// rs_cli: command line front end for the slicing core.
//   rs_cli slice <model>... -o out.goo [options]
//   rs_cli info  <file.goo>
//   rs_cli layer <file.goo> <index> <out.pgm>
//   rs_cli box   <sx> <sy> <sz> <out.stl>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "rs/calibration.h"
#include "rs/catalog.h"
#include "rs/ctb.h"
#include "rs/goo_reader.h"
#include "rs/job.h"
#include "rs/mesh_io.h"

using namespace rs;

namespace {

std::string g_exeDir;  // folder of the executable; the printer files ship next to it in "printers"

// The printer list comes from files: the folder given by --printers-dir, else RS_PRINTERS_DIR, else
// "<exe folder>/printers"; --catalog files are added on top.
bool loadCatalog(Catalog& catalog, int argc, char** argv, std::string& err) {
  std::string dir = g_exeDir + "/printers";
  if (const char* env = std::getenv("RS_PRINTERS_DIR")) dir = env;
  for (int i = 2; i + 1 < argc; ++i)
    if (std::string(argv[i]) == "--printers-dir") dir = argv[i + 1];
  std::string dirErr;
  if (!catalog.loadDirectory(dir, dirErr)) err += dirErr;
  for (int i = 2; i + 1 < argc; ++i)
    if (std::string(argv[i]) == "--catalog" && !catalog.loadFile(argv[i + 1], err)) return false;
  if (catalog.entries().empty()) {
    err += "no printers found (looked in " + dir + ")";
    return false;
  }
  return true;
}

void usage() {
  std::puts(
      "usage:\n"
      "  rs_cli slice <model>... -o out.goo|out.ctb [options]\n"
      "      --printer <id>          printer from the catalog (default: the first one, see 'printers')\n"
      "      --printers-dir <dir>    folder with printer files (default: <exe folder>/printers)\n"
      "      --catalog <file.json>   extra printers (same schema as the shipped files)\n"
      "      --layer-height <mm>     (default from the printer profile)\n"
      "      --exposure <s>          normal layers\n"
      "      --bottom-exposure <s>\n"
      "      --bottom-layers <n>\n"
      "      --transition <n>        exposure ramp layers\n"
      "      --aa <1|2>              1 = binary mask, 2 = exact gray coverage\n"
      "  rs_cli printers [--catalog <file.json>]\n"
      "      --rotate <rx,ry,rz>     degrees, applied to every model\n"
      "      --scale <factor>\n"
      "      --gap <mm>              spacing between several models (default 5)\n"
      "      --threads <n>\n"
      "  rs_cli calib -o out.goo|out.ctb [--printer <id>] [--cols n] [--rows n] [--first <s>] [--step <s>]\n"
      "      [--size <mm>] [--gap <mm>] [--height <mm>]   exposure matrix: a brick per time, one print\n"
      "  rs_cli info  <file.goo>\n"
      "  rs_cli layer <file.goo> <index> <out.pgm>\n"
      "  rs_cli box   <sx> <sy> <sz> <out.stl>");
}

bool isCtb(const char* path) {
  const std::string p = path;
  return p.size() > 4 && (p.compare(p.size() - 4, 4, ".ctb") == 0 || p.compare(p.size() - 4, 4, ".CTB") == 0);
}

int cmdInfoCtb(const char* path) {
  CtbInfo c;
  std::string err;
  if (!readCtbInfo(path, c, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  std::printf("file         : %s\n", path);
  std::printf("format       : CTB v%u, crc %s, signature %s\n", c.version, c.crcOk ? "OK" : "MISMATCH",
              c.signatureOk ? "OK" : "MISMATCH");
  std::printf("printer      : %s\n", c.machineName.c_str());
  std::printf("image        : %u x %u px, display %.2f x %.2f x %.2f mm\n", c.xres, c.yres, c.displayW, c.displayH, c.machineZ);
  std::printf("layers       : %u x %.3f mm, bottom %u, transition %u\n", c.layerCount, c.layerHeight, c.bottomLayers, c.transition);
  std::printf("exposure     : %.2f s (bottom %.2f s)\n", c.exposure, c.bottomExposure);
  std::printf("estimate     : %u s, %.2f ml, %.2f g\n", c.printSeconds, c.milliliters, c.grams);
  return c.crcOk && c.signatureOk ? 0 : 2;
}

int cmdLayerCtb(const char* path, int index, const char* outPath) {
  CtbInfo c;
  std::string err;
  std::vector<uint8_t> lv;
  if (!readCtbInfo(path, c, err) || !readCtbLayer(path, c, static_cast<uint32_t>(index), lv, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  std::ofstream f(outPath, std::ios::binary);
  f << "P5\n" << c.xres << " " << c.yres << "\n255\n";
  std::vector<uint8_t> row(c.xres);
  for (uint32_t y = 0; y < c.yres; ++y) {
    for (uint32_t x = 0; x < c.xres; ++x) row[x] = static_cast<uint8_t>(lv[static_cast<size_t>(y) * c.xres + x] * 255 / 127);
    f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
  }
  return f ? 0 : 1;
}

int cmdInfo(const char* path) {
  if (isCtb(path)) return cmdInfoCtb(path);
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
  if (isCtb(path)) return cmdLayerCtb(path, index, outPath);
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
  Catalog catalog;
  std::string cerr_;
  if (!loadCatalog(catalog, argc, argv, cerr_)) {
    std::fprintf(stderr, "error: %s\n", cerr_.c_str());
    return 1;
  }
  std::string printerId = catalog.entries().front().printer.id;
  for (int i = 2; i + 1 < argc; ++i)  // catalog options first: they decide the profile defaults
    if (std::string(argv[i]) == "--printer") printerId = argv[i + 1];
  const CatalogEntry* entry = catalog.find(printerId);
  if (!entry) {
    std::fprintf(stderr, "error: unknown printer '%s' (see: rs_cli printers)\n", printerId.c_str());
    return 1;
  }
  job.printer = entry->printer;
  job.print = entry->print;
  job.resin = entry->resin;
  Vec3 rot;
  double scale = 1, gap = 5;
  JobControl ctl;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    auto val = [&]() -> const char* { return i + 1 < argc ? argv[++i] : (usage(), std::exit(1), "") ; };
    if (a == "-o") out = val();
    else if (a == "--printer" || a == "--catalog" || a == "--printers-dir") val();  // handled above
    else if (a == "--layer-height") job.print.layerHeight = std::atof(val());
    else if (a == "--exposure") job.print.exposure = std::atof(val());
    else if (a == "--bottom-exposure") job.print.bottomExposure = std::atof(val());
    else if (a == "--bottom-layers") job.print.bottomLayers = std::atoi(val());
    else if (a == "--transition") job.print.transitionLayers = std::atoi(val());
    else if (a == "--aa") job.print.antiAlias = std::atoi(val());
    else if (a == "--gray") job.print.grayLevels = std::atoi(val());
    else if (a == "--offset") job.print.contourOffset = std::atof(val());
    else if (a == "--foot") job.print.footShrink = std::atof(val());
    else if (a == "--foot-fade") job.print.footFade = std::atoi(val());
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

  {  // the printer decides the format, not the name: say so when the name says something else
    const std::string ext = job.printer.fileExtension();
    std::string low = out;
    for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (low.size() < ext.size() || low.compare(low.size() - ext.size(), ext.size(), ext) != 0)
      std::fprintf(stderr, "warning: printer %s writes %s files; %s is written in that format\n", job.printer.id.c_str(),
                   ext.c_str(), out.c_str());
  }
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

int cmdCalib(int argc, char** argv) {
  Catalog catalog;
  std::string cerr_;
  if (!loadCatalog(catalog, argc, argv, cerr_)) {
    std::fprintf(stderr, "error: %s\n", cerr_.c_str());
    return 1;
  }
  std::string printerId = catalog.entries().front().printer.id, out;
  for (int i = 2; i + 1 < argc; ++i)
    if (std::string(argv[i]) == "--printer") printerId = argv[i + 1];
  const CatalogEntry* entry = catalog.find(printerId);
  if (!entry) {
    std::fprintf(stderr, "error: unknown printer '%s' (see: rs_cli printers)\n", printerId.c_str());
    return 1;
  }
  PrintProfile print = entry->print;
  ExposureMatrixSpec spec;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    auto val = [&]() -> const char* { return i + 1 < argc ? argv[++i] : (usage(), std::exit(1), ""); };
    if (a == "-o") out = val();
    else if (a == "--printer" || a == "--catalog" || a == "--printers-dir") val();
    else if (a == "--cols") spec.columns = std::atoi(val());
    else if (a == "--rows") spec.rows = std::atoi(val());
    else if (a == "--first") spec.firstExposure = std::atof(val());
    else if (a == "--step") spec.step = std::atof(val());
    else if (a == "--size") spec.brickSize = std::atof(val());
    else if (a == "--gap") spec.gap = std::atof(val());
    else if (a == "--height") spec.height = std::atof(val());
    else if (a == "--layer-height") print.layerHeight = std::atof(val());
    else if (a == "--bottom-exposure") print.bottomExposure = std::atof(val());
    else if (a == "--bottom-layers") print.bottomLayers = std::atoi(val());
    else if (a == "--aa") print.antiAlias = std::atoi(val());
    else if (a == "--gray") print.grayLevels = std::atoi(val());
    else {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      return 1;
    }
  }
  if (out.empty()) {
    usage();
    return 1;
  }
  std::string err;
  SliceReport report;
  if (!sliceExposureMatrix(spec, entry->printer, print, entry->resin, out, &report, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  std::printf("wrote %s: %d bricks, times %s .. %s s, %d layers, estimated print time %.0f min\n", out.c_str(),
              spec.columns * spec.rows, exposureLabel(spec.firstExposure).c_str(),
              exposureLabel(exposureMatrixTime(spec, spec.columns * spec.rows - 1)).c_str(), report.layerCount,
              report.printSeconds / 60.0);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage();
    return 1;
  }
  g_exeDir = std::filesystem::absolute(argv[0]).parent_path().string();
  const std::string cmd = argv[1];
  if (cmd == "slice") return cmdSlice(argc, argv);
  if (cmd == "calib") return cmdCalib(argc, argv);
  if (cmd == "printers") {
    Catalog c;
    std::string e;
    if (!loadCatalog(c, argc, argv, e)) {
      std::fprintf(stderr, "error: %s\n", e.c_str());
      return 1;
    }
    for (const CatalogEntry& e : c.entries())
      std::printf("%-26s %-24s %-5s %5d x %-5d %6.1f x %.1f x %.0f mm\n", e.printer.id.c_str(), e.printer.name.c_str(),
                  e.printer.fileExtension() + 1, e.printer.xres, e.printer.yres, e.printer.sizeX, e.printer.sizeY,
                  e.printer.sizeZ);
    return 0;
  }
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
