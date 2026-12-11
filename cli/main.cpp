// rs_cli: command line front end for the slicing core.
//   rs_cli slice <model>... -o out.goo [options]
//   rs_cli info  <file.goo>
//   rs_cli layer <file.goo> <index> <out.pgm>
//   rs_cli box   <sx> <sy> <sz> <out.stl>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "rs/calibration.h"
#include "rs/catalog.h"
#include "rs/ctb.h"
#include "rs/goo_reader.h"
#include "rs/job.h"
#include "rs/lychee_project.h"
#include "rs/supports.h"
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
      "      --rotate <rx,ry,rz>     degrees, applied to every model (all three are needed)\n"
      "      --scale <factor>\n"
      "      --gap <mm>              spacing between several models (default 5)\n"
      "      --threads <n>\n"
      "  rs_cli printers [--catalog <file.json>]\n"
      "  rs_cli calib -o out.goo|out.ctb [--printer <id>] [--cols n] [--rows n] [--first <s>] [--step <s>]\n"
      "      [--size <mm>] [--gap <mm>] [--height <mm>]   exposure matrix: a brick per time, one print\n"
      "  rs_cli lys   <file.lys>         objects of a Lychee project and their supports\n"
      "  rs_cli lyseval <list.txt> <out.csv> [<supports.json> <preset id> | learned wheels|other|oleg <threshold> <spacing>]\n"
      "      our auto-support points against the supports in Lychee projects (list: one .lys path a line, UTF-8)\n"
      "  rs_cli lysdump <list.txt> <out prefix>   face areas and tips by angle, for fitting presets\n"
      "  rs_cli lyscand <list.txt> <out prefix>   labelled support candidates, for training the learned placement\n"
      "  rs_cli lyslinks <list.txt> <out prefix> [<preset id>]  braces and joined supports (people's, or ours)\n"
      "  rs_cli lysgate <list.txt> <preset id> <min F1> [<supports.json>]   fails below that matched F1 (lyseval)\n"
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

// The whole text must be a number, or the option is refused.
static double numArg(const std::string& opt, const char* text) {
  char* end = nullptr;
  const double v = std::strtod(text, &end);
  if (end == text || *end) {
    std::fprintf(stderr, "error: bad value for %s: %s\n", opt.c_str(), text);
    std::exit(1);
  }
  return v;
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
    else if (a == "--layer-height") job.print.layerHeight = numArg(a, val());
    else if (a == "--exposure") job.print.exposure = numArg(a, val());
    else if (a == "--bottom-exposure") job.print.bottomExposure = numArg(a, val());
    else if (a == "--bottom-layers") job.print.bottomLayers = static_cast<int>(numArg(a, val()));
    else if (a == "--transition") job.print.transitionLayers = static_cast<int>(numArg(a, val()));
    else if (a == "--aa") job.print.antiAlias = static_cast<int>(numArg(a, val()));
    else if (a == "--gray") job.print.grayLevels = static_cast<int>(numArg(a, val()));
    else if (a == "--offset") job.print.contourOffset = numArg(a, val());
    else if (a == "--foot") job.print.footShrink = numArg(a, val());
    else if (a == "--foot-fade") job.print.footFade = static_cast<int>(numArg(a, val()));
    else if (a == "--scale") scale = numArg(a, val());
    else if (a == "--gap") gap = numArg(a, val());
    else if (a == "--threads") ctl.threads = static_cast<int>(numArg(a, val()));
    else if (a == "--rotate") {
      const char* const orig = val();
      const char* t = orig;
      char* e;
      double* r[3] = {&rot.x, &rot.y, &rot.z};
      for (int k = 0; k < 3; ++k) {
        *r[k] = std::strtod(t, &e);
        if (e == t || *e != (k < 2 ? ',' : 0)) {
          std::fprintf(stderr, "error: bad value for --rotate: %s (need x,y,z)\n", orig);
          return 1;
        }
        t = e + 1;
      }
    }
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
    else if (a == "--cols") spec.columns = static_cast<int>(numArg(a, val()));
    else if (a == "--rows") spec.rows = static_cast<int>(numArg(a, val()));
    else if (a == "--first") spec.firstExposure = numArg(a, val());
    else if (a == "--step") spec.step = numArg(a, val());
    else if (a == "--size") spec.brickSize = numArg(a, val());
    else if (a == "--gap") spec.gap = numArg(a, val());
    else if (a == "--height") spec.height = numArg(a, val());
    else if (a == "--layer-height") print.layerHeight = numArg(a, val());
    else if (a == "--bottom-exposure") print.bottomExposure = numArg(a, val());
    else if (a == "--bottom-layers") print.bottomLayers = static_cast<int>(numArg(a, val()));
    else if (a == "--aa") print.antiAlias = static_cast<int>(numArg(a, val()));
    else if (a == "--gray") print.grayLevels = static_cast<int>(numArg(a, val()));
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

std::filesystem::path u8Path(const std::string& utf8) { return std::filesystem::u8path(utf8); }

// The models with supports of every Lychee project in `list` (one UTF-8 path a line), placed as the program places
// them (see the lychee test in test_core.cpp). Projects whose path starts a line of `doneCsv` are skipped (a long run
// goes on where it stopped), as are models under kMinTris triangles (logos, test cylinders) and further copies of a
// mesh in the same project.
template <class Visit>
bool forEachLycheeModel(const char* list, const char* doneCsv, Visit visit) {
  constexpr size_t kMinTris = 5000;
  std::ifstream in(u8Path(list));
  if (!in) {
    std::fprintf(stderr, "error: cannot open %s\n", list);
    return false;
  }
  std::vector<std::string> done;
  {
    std::ifstream d(u8Path(doneCsv));
    for (std::string l; std::getline(d, l);)
      if (l.size() > 1 && l[0] == '"') done.push_back(l.substr(1, l.find('"', 1) - 1));
    std::sort(done.begin(), done.end());
  }
  std::string path;
  while (std::getline(in, path)) {
    if (path.rfind("\xEF\xBB\xBF", 0) == 0) path.erase(0, 3);
    if (!path.empty() && path.back() == '\r') path.pop_back();
    if (path.empty() || std::binary_search(done.begin(), done.end(), path)) continue;
    LycheeProject p;
    std::string err;
    if (!loadLycheeProject(path, p, err)) {
      std::fprintf(stderr, "skip %s: %s\n", path.c_str(), err.c_str());
      continue;
    }
    std::vector<int> seen;
    for (const LycheeObject& o : p.objects) {
      if (o.supports.empty() || o.mesh < 0 || o.mesh >= static_cast<int>(p.meshes.size()) ||
          p.meshes[static_cast<size_t>(o.mesh)].t.size() < kMinTris ||
          std::find(seen.begin(), seen.end(), o.mesh) != seen.end())
        continue;
      seen.push_back(o.mesh);
      Placement pl;
      pl.rotationDeg = o.rotationDeg;
      pl.scale = o.scale;
      Mesh m = p.meshes[static_cast<size_t>(o.mesh)].placed(pl);
      const Vec3 shift{o.position.x, o.position.y, o.position.z - m.bounds().mn.z};
      m.translate(shift);
      visit(path, o, m, lycheeSupports(o, shift));
    }
  }
  return true;
}

// What people do in Lychee, for fitting presets: per model (`<out>_models.csv`) the area of the faces in 5-degree
// bins of their angle from straight down and the number of tips that leave the model in each bin; per tip
// (`<out>_tips.csv`) that angle, its height, the distance to the nearest other tip and its size.
int cmdLysDump(const char* list, const std::string& out) {
  constexpr int kBins = 36;  // 5 degrees each, 0 = looking straight down, 180 = straight up
  const std::string modelsCsv = out + "_models.csv", tipsCsv = out + "_tips.csv";
  const bool fresh = !std::filesystem::exists(u8Path(modelsCsv));
  std::ofstream models(u8Path(modelsCsv), std::ios::app), tips(u8Path(tipsCsv), std::ios::app);
  if (fresh) {
    models << "file,object,tris,sx,sy,sz,lift,tips,braces,onModel,mini";
    for (int b = 0; b < kBins; ++b) models << ",area" << b * 5;
    for (int b = 0; b < kBins; ++b) models << ",tips" << b * 5;
    models << "\n";
    tips << "file,object,angle,z,nearest,contactD,tipD,tipLength,onModel\n";
  }
  auto bin = [](const Vec3& dir) {  // dir: unit, the way the surface looks
    const double a = std::acos(std::clamp(-dir.z, -1.0, 1.0)) * 180 / 3.14159265358979323846;
    return std::clamp(static_cast<int>(a / 5), 0, kBins - 1);
  };
  return forEachLycheeModel(list, modelsCsv.c_str(), [&](const std::string& path, const LycheeObject& o, const Mesh& m,
                                                           const std::vector<Support>& sup) {
    std::array<double, kBins> area{};
    for (const Tri& t : m.t) {
      const Vec3 &a = m.v[t.a], &b = m.v[t.b], &c = m.v[t.c];
      const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
      const Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
      const double l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
      if (l > 1e-12) area[static_cast<size_t>(bin({n.x / l, n.y / l, n.z / l}))] += l / 2;
    }
    std::array<int, kBins> count{};
    std::vector<const Support*> ts;
    int braces = 0, onModel = 0, mini = 0;
    for (const Support& s : sup) {
      braces += s.brace;
      if (s.brace) continue;
      ts.push_back(&s);
      onModel += s.onModel;
    }
    for (const LycheeSupport& l : o.supports) mini += l.mini;
    const Box bb = m.bounds();
    std::string name = o.name;
    std::replace(name.begin(), name.end(), '"', '\'');
    const std::string key = "\"" + path + "\",\"" + name + "\"";
    for (const Support* s : ts) {
      // the tip leaves the model along the surface normal: its direction is the way the face looks
      const Vec3 d{s->tipJoin.x - s->tip.x, s->tipJoin.y - s->tip.y, s->tipJoin.z - s->tip.z};
      const double l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
      const int b = l > 1e-9 ? bin({d.x / l, d.y / l, d.z / l}) : 0;
      ++count[static_cast<size_t>(b)];
      double nearest = 1e9;
      for (const Support* q : ts)
        if (q != s)
          nearest = std::min(nearest, std::sqrt((s->tip.x - q->tip.x) * (s->tip.x - q->tip.x) +
                                                (s->tip.y - q->tip.y) * (s->tip.y - q->tip.y) +
                                                (s->tip.z - q->tip.z) * (s->tip.z - q->tip.z)));
      char row[256];
      std::snprintf(row, sizeof row, ",%d,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n", b * 5, s->tip.z - bb.mn.z, nearest,
                    s->size.contactD, s->size.tipD, s->size.tipLength, s->onModel ? 1 : 0);
      tips << key << row;
    }
    char head[256];
    std::snprintf(head, sizeof head, ",%zu,%.2f,%.2f,%.2f,%.2f,%zu,%d,%d,%d", m.t.size(), bb.mx.x - bb.mn.x,
                  bb.mx.y - bb.mn.y, bb.mx.z - bb.mn.z, bb.mn.z, ts.size(), braces, onModel, mini);
    models << key << head;
    for (double a : area) models << ',' << a;
    for (int c : count) models << ',' << c;
    models << "\n";
    models.flush();
    tips.flush();
  }) ? 0 : 1;
}

// Training data for the learned placement: the candidate points of every model with their features and whether a
// tip of the people's supports stands within kLabelR of them, with the size of the nearest one (`<out>_cand.csv`; negatives are kept one in
// kKeepNegative, so the file stays small), and which model is which (`<out>_cmodels.csv`).
int cmdLysCand(const char* list, const std::string& out) {
  constexpr double kLabelR = 0.5;
  constexpr uint32_t kKeepNegative = 10;
  const std::string candCsv = out + "_cand.csv", modelsCsv = out + "_cmodels.csv";
  const bool fresh = !std::filesystem::exists(u8Path(modelsCsv));
  std::ofstream cand(u8Path(candCsv), std::ios::app), models(u8Path(modelsCsv), std::ios::app);
  int id = 0;
  if (fresh) {
    cand << "model,label";
    for (int i = 0; i < kCandidateFeatures; ++i) cand << ",f" << i;
    cand << ",contactD,tipD,tipLength,baseD,onModel,breakD\n";
    models << "file,object,model,tris,tips,candidates,positives\n";
  } else {
    std::ifstream d(u8Path(modelsCsv));
    for (std::string l; std::getline(d, l);) ++id;
    --id;  // the header
  }
  return forEachLycheeModel(list, modelsCsv.c_str(), [&](const std::string& path, const LycheeObject& o, const Mesh& m,
                                                          const std::vector<Support>& sup) {
    std::vector<const Support*> tips;
    for (const Support& s : sup)
      if (!s.brace) tips.push_back(&s);
    std::sort(tips.begin(), tips.end(), [](const Support* a, const Support* b) { return a->tip.x < b->tip.x; });
    const std::vector<SupportCandidate> cs = supportCandidates(m);
    size_t positives = 0;
    std::ostringstream rows;
    for (size_t i = 0; i < cs.size(); ++i) {
      const Vec3& p = cs[i].p;
      const Support* nearest = nullptr;  // the closest tip within kLabelR: its size is what the size model learns
      double best = kLabelR;
      auto it = std::lower_bound(tips.begin(), tips.end(), p.x - kLabelR, [](const Support* a, double x) { return a->tip.x < x; });
      for (; it != tips.end() && (*it)->tip.x <= p.x + kLabelR; ++it)
        if (const double d = length((*it)->tip - p); d <= best) {
          best = d;
          nearest = *it;
        }
      positives += nearest != nullptr;
      if (!nearest && (i * 2654435761u) % kKeepNegative != 0) continue;
      rows << id << ',' << (nearest ? 1 : 0);
      for (float f : cs[i].f) rows << ',' << f;
      if (nearest)
        rows << ',' << nearest->size.contactD << ',' << nearest->size.tipD << ',' << nearest->size.tipLength << ','
             << nearest->size.baseD << ',' << (nearest->onModel ? 1 : 0) << ',' << nearest->size.breakD << '\n';
      else
        rows << ",,,,,,\n";
    }
    cand << rows.str();
    std::string name = o.name;
    std::replace(name.begin(), name.end(), '"', '\'');
    models << '"' << path << "\",\"" << name << "\"," << id << ',' << m.t.size() << ',' << tips.size() << ','
           << cs.size() << ',' << positives << '\n';
    cand.flush();
    models.flush();
    std::fprintf(stderr, "%d %s | %s: %zu candidates, %zu by a tip of %zu\n", id, path.c_str(), o.name.c_str(), cs.size(),
                 positives, tips.size());
    ++id;
  }) ? 0 : 1;
}

// How people tie supports together in Lychee, for fitting the auto placement: every brace and every support standing on
// the column of another one (joined into a tree) of every model, with the column(s) it is on (`<out>_links.csv`), and per
// model how many columns, braces and joined supports it has (`<out>_lmodels.csv`). With `presetId`, the same of the
// supports our auto placement (that preset of the built-in catalog) makes for the model instead.
int cmdLysLinks(const char* list, const std::string& out, const char* presetId) {
  const SupportCatalog cat = defaultSupportCatalog();
  const AutoSupportPreset* preset = presetId ? cat.preset(presetId) : nullptr;
  if (presetId && !preset) {
    std::fprintf(stderr, "error: no preset %s\n", presetId);
    return 1;
  }
  const std::string linksCsv = out + "_links.csv", modelsCsv = out + "_lmodels.csv";
  const bool fresh = !std::filesystem::exists(u8Path(modelsCsv));
  std::ofstream links(u8Path(linksCsv), std::ios::app), models(u8Path(modelsCsv), std::ios::app);
  if (fresh) {
    links << "file,object,kind,a,b,zlo,zhi,horiz,d,tipDist,aOnPlate,bOnPlate,aTop,bTop\n";
    models << "file,object,tris,sz,supports,onPlate,onModel,joined,braces\n";
  }
  return forEachLycheeModel(list, modelsCsv.c_str(), [&](const std::string& path, const LycheeObject& o, const Mesh& m,
                                                          const std::vector<Support>& people) {
    constexpr double kLayer = 0.05;
    const std::vector<Support> sup = preset ? autoSupport(m, *preset, cat, kLayer) : people;
    auto host = [&](const Vec3& p, size_t self) {  // the column p is on, else -1
      for (size_t k = 0; k < sup.size(); ++k)
        if (k != self && !sup[k].brace && onColumn(p, sup[k])) return static_cast<long>(k);
      return -1L;
    };
    std::string name = o.name;
    std::replace(name.begin(), name.end(), '"', '\'');
    const std::string key = '"' + path + "\",\"" + name + '"';
    int columns = 0, onPlate = 0, onModel = 0, joined = 0, braces = 0;
    std::ostringstream rows;
    for (size_t k = 0; k < sup.size(); ++k) {
      const Support& s = sup[k];
      long a = -1, b = -1;
      if (s.brace) {
        ++braces;
        a = host(s.tip, k);
        b = host(s.base, k);
      } else {
        ++columns;
        if (!s.onModel && !s.joined) {
          ++onPlate;
          continue;
        }
        b = host(s.base, k);
        if (b < 0) {
          ++onModel;
          continue;
        }
        ++joined;
        a = static_cast<long>(k);
      }
      const Vec3 lo = s.tip.z < s.base.z ? s.tip : s.base, hi = s.tip.z < s.base.z ? s.base : s.tip;
      auto plate = [&](long i) { return i >= 0 && !sup[static_cast<size_t>(i)].onModel && !sup[static_cast<size_t>(i)].joined ? 1 : 0; };
      auto top = [&](long i) { return i >= 0 ? sup[static_cast<size_t>(i)].knee.z : -1.0; };  // where its column ends
      char row[256];
      std::snprintf(row, sizeof row, ",%s,%ld,%ld,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f\n", s.brace ? "brace" : "joined", a, b,
                    lo.z, hi.z, std::hypot(s.tip.x - s.base.x, s.tip.y - s.base.y), s.size.tipD,
                    a >= 0 && b >= 0 ? length(sup[static_cast<size_t>(a)].tip - sup[static_cast<size_t>(b)].tip) : -1.0,
                    plate(a), plate(b), top(a), top(b));
      rows << key << row;
    }
    links << rows.str();
    models << key << ',' << m.t.size() << ',' << m.bounds().mx.z << ',' << columns << ',' << onPlate << ',' << onModel
           << ',' << joined << ',' << braces << '\n';
    links.flush();
    models.flush();
    std::fprintf(stderr, "%s | %s: %d columns, %d joined, %d braces\n", path.c_str(), o.name.c_str(), columns, joined,
                 braces);
  }) ? 0 : 1;
}

// Our auto-support points against the supports people placed in Lychee projects: for every model, how many of their
// tips have one of our points within 1 and 2 mm (recall) and how many of ours have one of theirs (precision). The
// preset is Default, or `presetId` from the supports file `catalog`; with `learned`, the learned placement (islands
// by the preset). Appends to `csv`; adds the tips, our points and the matched pairs of all models to `totals`.
struct EvalTotals {
  size_t theirs = 0, ours = 0, matched = 0;
};
int cmdLysEval(const char* list, const char* csv, const char* catalog, const char* presetId,
               const LearnedOptions* learned = nullptr, EvalTotals* totals = nullptr) {
  constexpr double kLayer = 0.05;
  SupportCatalog cat = defaultSupportCatalog();
  std::string err;
  if (catalog && !loadSupportCatalog(catalog, cat, err)) {
    std::fprintf(stderr, "error: %s\n", err.c_str());
    return 1;
  }
  const AutoSupportPreset* found = presetId ? cat.preset(presetId) : &cat.presets.front();
  if (!found) {
    std::fprintf(stderr, "error: no preset %s\n", presetId);
    return 1;
  }
  const AutoSupportPreset preset = *found;
  const bool fresh = !std::filesystem::exists(u8Path(csv));
  std::ofstream out(u8Path(csv), std::ios::app);
  if (fresh) out << "file,object,tris,height,theirs,ours,recall1,precision1,recall2,precision2,contactD,seconds,matched1,sizeErr\n";
  return forEachLycheeModel(list, csv, [&](const std::string& path, const LycheeObject& o, const Mesh& m,
                                           const std::vector<Support>& sup) {
      const auto t0 = std::chrono::steady_clock::now();
      std::vector<Vec3> theirs, ours;
      std::vector<double> theirD, ourD;
      double contact = 0;
      for (const Support& s : sup)
        if (!s.brace) {
          theirs.push_back(s.tip);
          theirD.push_back(s.size.contactD);
          contact += s.size.contactD;
        }
      for (const SupportPoint& q : learned ? learnedSupportPoints(m, *learned, preset, cat, kLayer)
                                           : findSupportPoints(m, preset, cat, kLayer)) {
        ours.push_back(q.p);
        ourD.push_back(q.size.contactD);
      }
      // one to one: the closest pairs within kMatchR first, each point in one pair at most (a cluster counts once)
      constexpr double kMatchR = 1;
      std::vector<std::tuple<double, uint32_t, uint32_t>> pairs;
      for (uint32_t i = 0; i < theirs.size(); ++i)
        for (uint32_t j = 0; j < ours.size(); ++j)
          if (const double d = length(theirs[i] - ours[j]); d <= kMatchR) pairs.emplace_back(d, i, j);
      std::sort(pairs.begin(), pairs.end());
      std::vector<char> usedT(theirs.size()), usedO(ours.size());
      size_t matched = 0;
      double sizeErr = 0;
      for (const auto& [d, i, j] : pairs)
        if (!usedT[i] && !usedO[j]) {
          usedT[i] = usedO[j] = 1;
          ++matched;
          sizeErr += std::abs(theirD[i] - ourD[j]);
        }
      if (totals) {
        totals->theirs += theirs.size();
        totals->ours += ours.size();
        totals->matched += matched;
      }
      auto near = [](const Vec3& a, const std::vector<Vec3>& b, double r) {
        for (const Vec3& q : b)
          if ((a.x - q.x) * (a.x - q.x) + (a.y - q.y) * (a.y - q.y) + (a.z - q.z) * (a.z - q.z) <= r * r) return true;
        return false;
      };
      auto share = [&](const std::vector<Vec3>& a, const std::vector<Vec3>& b, double r) {
        size_t k = 0;
        for (const Vec3& q : a) k += near(q, b, r);
        return a.empty() ? 0.0 : static_cast<double>(k) / static_cast<double>(a.size());
      };
      const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      std::string name = o.name;
      std::replace(name.begin(), name.end(), '"', '\'');
      char row[512];
      std::snprintf(row, sizeof row, ",\"%s\",%zu,%.2f,%zu,%zu,%.3f,%.3f,%.3f,%.3f,%.3f,%.1f,%zu,%.3f\n", name.c_str(),
                    m.t.size(), m.bounds().mx.z, theirs.size(), ours.size(), share(theirs, ours, 1),
                    share(ours, theirs, 1), share(theirs, ours, 2), share(ours, theirs, 2),
                    theirs.empty() ? 0.0 : contact / theirs.size(), secs, matched, matched ? sizeErr / matched : 0.0);
      out << '"' << path << '"' << row;
      out.flush();
      std::fprintf(stderr, "%s | %s: theirs %zu ours %zu, %.1f s\n", path.c_str(), o.name.c_str(), theirs.size(),
                   ours.size(), secs);
  }) ? 0 : 1;
}

// The guard of a learned placement: the F1 of the one-to-one matching (as in lyseval) of `presetId` over all models of
// the projects in `list` must be `minF1` or more.
int cmdLysGate(const char* list, const char* presetId, double minF1, const char* catalog) {
  const std::filesystem::path csv =
      std::filesystem::temp_directory_path() / ("rs_lysgate_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".csv");
  EvalTotals t;
  const int rc = cmdLysEval(list, csv.string().c_str(), catalog, presetId, nullptr, &t);
  std::error_code ec;
  std::filesystem::remove(csv, ec);
  if (rc != 0) return rc;
  const double f1 = t.theirs + t.ours ? 2.0 * static_cast<double>(t.matched) / static_cast<double>(t.theirs + t.ours) : 0;
  std::printf("%s: matched F1 %.4f (at least %.4f), theirs %zu, ours %zu, matched %zu\n", presetId, f1, minF1, t.theirs,
              t.ours, t.matched);
  return t.theirs > 0 && f1 >= minF1 ? 0 : 1;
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
  if (cmd == "lyseval" && argc >= 8 && std::string(argv[4]) == "learned") {
    LearnedOptions o;
    o.set = learnedSet(argv[5]);
    o.threshold = numArg("<threshold>", argv[6]);
    o.spacing = numArg("<spacing>", argv[7]);
    return cmdLysEval(argv[2], argv[3], nullptr, nullptr, &o);
  }
  if (cmd == "lyseval" && argc >= 4)
    return cmdLysEval(argv[2], argv[3], argc >= 6 ? argv[4] : nullptr, argc >= 6 ? argv[5] : nullptr);
  if (cmd == "lysdump" && argc >= 4) return cmdLysDump(argv[2], argv[3]);
  if (cmd == "lyscand" && argc >= 4) return cmdLysCand(argv[2], argv[3]);
  if (cmd == "lyslinks" && argc >= 4) return cmdLysLinks(argv[2], argv[3], argc >= 5 ? argv[4] : nullptr);
  if (cmd == "lysgate" && argc >= 5) return cmdLysGate(argv[2], argv[3], numArg("<min F1>", argv[4]), argc >= 6 ? argv[5] : nullptr);
  if (cmd == "lys" && argc >= 3) {  // what a Lychee project holds: per object its triangles and supports
    LycheeProject p;
    std::string err;
    if (!loadLycheeProject(argv[2], p, err)) {
      std::fprintf(stderr, "error: %s\n", err.c_str());
      return 1;
    }
    if (!p.sceneError.empty()) std::printf("scene: %s\n", p.sceneError.c_str());
    for (const LycheeObject& o : p.objects) {
      int braces = 0, onModel = 0, mini = 0;
      double contact = 0, tip = 0;
      for (const LycheeSupport& s : o.supports) {
        braces += s.brace;
        onModel += s.onModel;
        mini += s.mini;
        contact += s.contactD;
        tip += s.tipD;
      }
      const double n = static_cast<double>(std::max<size_t>(1, o.supports.size()));
      const size_t tris = o.mesh >= 0 && o.mesh < static_cast<int>(p.meshes.size()) ? p.meshes[o.mesh].t.size() : 0;
      std::printf("%s\ttris %zu\tsupports %zu\tbraces %d\tonModel %d\tmini %d\tcontactD %.2f\ttipD %.2f\n", o.name.c_str(),
                  tris, o.supports.size(), braces, onModel, mini, contact / n, tip / n);
    }
    return 0;
  }
  if (cmd == "info" && argc >= 3) return cmdInfo(argv[2]);
  if (cmd == "layer" && argc >= 5) return cmdLayer(argv[2], static_cast<int>(numArg("<index>", argv[3])), argv[4]);
  if (cmd == "box" && argc >= 6) {
    std::string err;
    Mesh m = Mesh::makeBox(numArg("<sx>", argv[2]), numArg("<sy>", argv[3]), numArg("<sz>", argv[4]));
    if (!saveSTL(argv[5], m, err)) {
      std::fprintf(stderr, "error: %s\n", err.c_str());
      return 1;
    }
    return 0;
  }
  usage();
  return 1;
}
