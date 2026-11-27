#include "rs/calibration.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#include "rs/ctb.h"
#include "rs/goo_writer.h"
#include "rs/preview.h"
#include "rs/raster.h"
#include "rs/vuf.h"

namespace rs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kStroke = 0.5;   // mm, the thickness of a digit's strokes
constexpr double kDigitH = 3.6, kDigitW = 2.0, kDigitGap = 0.6;
constexpr double kMargin = 1.5;   // mm, free edge of a brick

Contour rectCw(double x0, double y0, double x1, double y1) { return {{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}}; }

// Segments of a seven-segment digit: a top, b upper right, c lower right, d bottom, e lower left, f upper left, g middle.
const char* kSegments[10] = {"abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg"};

// The holes of one character with its lower left corner at (x, y), scaled by k; the strokes abut but never overlap.
void character(char c, double x, double y, double k, std::vector<Contour>& out) {
  const double t = kStroke * k, w = kDigitW * k, h = kDigitH * k, mid = h / 2;
  if (c == '.') {
    out.push_back(rectCw(x, y, x + t, y + t));
    return;
  }
  if (c < '0' || c > '9') return;
  const std::string on = kSegments[c - '0'];
  auto has = [&](char s) { return on.find(s) != std::string::npos; };
  if (has('a')) out.push_back(rectCw(x, y + h - t, x + w, y + h));
  if (has('g')) out.push_back(rectCw(x, y + mid - t / 2, x + w, y + mid + t / 2));
  if (has('d')) out.push_back(rectCw(x, y, x + w, y + t));
  if (has('f')) out.push_back(rectCw(x, y + mid + t / 2, x + t, y + h - t));
  if (has('b')) out.push_back(rectCw(x + w - t, y + mid + t / 2, x + w, y + h - t));
  if (has('e')) out.push_back(rectCw(x, y + t, x + t, y + mid - t / 2));
  if (has('c')) out.push_back(rectCw(x + w - t, y + t, x + w, y + mid - t / 2));
}

double textWidth(const std::string& s) {
  double w = 0;
  for (size_t i = 0; i < s.size(); ++i) w += (s[i] == '.' ? kStroke : kDigitW) + (i + 1 < s.size() ? kDigitGap : 0);
  return w;
}

}  // namespace

std::string exposureLabel(double seconds) {
  char buf[32];
  if (std::fabs(seconds - std::round(seconds)) < 1e-6) std::snprintf(buf, sizeof buf, "%d", static_cast<int>(std::lround(seconds)));
  else if (std::fabs(seconds * 10 - std::round(seconds * 10)) < 1e-6) std::snprintf(buf, sizeof buf, "%.1f", seconds);
  else std::snprintf(buf, sizeof buf, "%.2f", seconds);
  return buf;
}

std::vector<Contour> exposureBrick(double size, const std::string& label, bool solid) {
  std::vector<Contour> out;
  const double half = size / 2;
  out.push_back({{-half, -half}, {half, -half}, {half, half}, {-half, half}});  // counter-clockwise
  if (solid) return out;
  // four holes along the top, clockwise
  static const double kHole[4] = {0.4, 0.6, 0.8, 1.0};
  const double spacing = (size - 2 * kMargin) / 4;
  for (int i = 0; i < 4; ++i) {
    const double cx = -half + kMargin + spacing * (i + 0.5), cy = half - 3.0, r = kHole[i] / 2;
    Contour c;
    for (int k = 0; k < 24; ++k) {
      const double a = -2 * kPi * k / 24;
      c.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
    }
    out.push_back(std::move(c));
  }
  // the time, centred in the lower part, smaller when the brick is too narrow for it
  const double wide = textWidth(label), k = std::min(1.0, (size - 2 * kMargin) / wide);
  double x = -wide * k / 2;
  const double y = -half + kMargin;
  for (char c : label) {
    character(c, x, y, k, out);
    x += ((c == '.' ? kStroke : kDigitW) + kDigitGap) * k;
  }
  return out;
}

bool sliceExposureMatrix(const ExposureMatrixSpec& spec, const PrinterProfile& pr, const PrintProfile& profile,
                         const ResinProfile& resin, const std::string& outPath, SliceReport* report, std::string& err) {
  const bool ctb = pr.format == FileFormat::Ctb5;
  if (pr.partitions < 1 || pr.xres % pr.partitions != 0) {
    err = "printer width is not divisible by the number of image sections";
    return false;
  }
  if (!ctb && (pr.pixelBitWidth < 1 || pr.pixelBitWidth > 3)) {
    err = "Goo v5.1 supports 1..3 bit gray";
    return false;
  }
  if (ctb && (pr.pixelBitWidth != 7 || pr.partitions != 1)) {
    err = "CTB v5 uses 7 bit gray and a single image section";
    return false;
  }
  if (profile.layerHeight <= 0) {
    err = "layer height must be positive";
    return false;
  }
  const int cols = spec.columns, rows = spec.rows, count = cols * rows;
  if (cols < 1 || rows < 1 || count > 64 || spec.brickSize < 8 || spec.brickSize > 100 || spec.gap < 0 ||
      spec.height <= 0 || spec.step < 0 || spec.firstExposure <= 0) {
    err = "the matrix is not valid (bricks 8..100 mm, at most 64 of them, a positive first time and height)";
    return false;
  }
  double ax0, ay0, ax1, ay1;
  pr.usableArea(ax0, ay0, ax1, ay1);
  const double width = cols * spec.brickSize + (cols - 1) * spec.gap, depth = rows * spec.brickSize + (rows - 1) * spec.gap;
  if (width > ax1 - ax0 + 1e-9 || depth > ay1 - ay0 + 1e-9) {
    err = "the bricks do not fit the plate: " + std::to_string(width) + " x " + std::to_string(depth) + " mm";
    return false;
  }
  const double h = profile.layerHeight;
  const int bottom = std::max(1, profile.bottomLayers), normal = std::max(1, static_cast<int>(std::lround(spec.height / h)));
  if ((bottom + normal) * h > pr.sizeZ) {
    err = "the bricks are taller than the printer's build height";
    return false;
  }

  // times and where the bricks stand
  std::vector<double> time(static_cast<size_t>(count));
  std::vector<Vec2> centre(static_cast<size_t>(count));
  for (int k = 0; k < count; ++k) {
    time[static_cast<size_t>(k)] = exposureMatrixTime(spec, k);
    const int col = k % cols, row = k / cols;
    centre[static_cast<size_t>(k)] = {(ax0 + ax1) / 2 - width / 2 + spec.brickSize / 2 + col * (spec.brickSize + spec.gap),
                                      (ay0 + ay1) / 2 - depth / 2 + spec.brickSize / 2 + row * (spec.brickSize + spec.gap)};
  }
  std::vector<double> times = time;  // the distinct times, ascending: one exposure of the layer for each
  std::sort(times.begin(), times.end());
  times.erase(std::unique(times.begin(), times.end(), [](double a, double b) { return std::fabs(a - b) < 1e-9; }), times.end());

  RasterSpec rs;
  rs.width = pr.xres;
  rs.height = pr.yres;
  rs.partitions = pr.partitions;
  rs.maxLevel = (1 << pr.pixelBitWidth) - 1;
  rs.aa = profile.antiAlias;
  rs.grayLevels = profile.grayLevels;
  setGrayScale(rs, profile.grayScale, profile.grayScaleMin, profile.grayScaleMax);
  rs.pxPerMmX = pr.xres / pr.sizeX;
  rs.pxPerMmY = pr.yres / pr.sizeY;
  rs.flipX = pr.flipImageX;
  rs.flipY = pr.flipImageY;
  rs.shiftX = pr.originShiftX;
  rs.shiftY = pr.originShiftY;
  const double pxAreaMm2 = (pr.sizeX / pr.xres) * (pr.sizeY / pr.yres);

  struct Image {
    std::vector<std::vector<uint8_t>> blocks;  // one finished block per image section
    double areaMm2 = 0, curedMm2 = 0;
  };
  // the layer with the bricks selected by `want`, solid or with their holes and times
  auto render = [&](const std::vector<char>& want, bool solid) {
    std::vector<Contour> contours;
    for (int k = 0; k < count; ++k) {
      if (!want[static_cast<size_t>(k)]) continue;
      for (Contour& c : exposureBrick(spec.brickSize, exposureLabel(time[static_cast<size_t>(k)]), solid)) {
        for (Vec2& p : c) p = {p.x + centre[static_cast<size_t>(k)].x, p.y + centre[static_cast<size_t>(k)].y};
        contours.push_back(std::move(c));
      }
    }
    std::vector<std::unique_ptr<RunEncoder>> encs;
    std::vector<RunEncoder*> ptrs;
    if (ctb) encs.push_back(std::make_unique<CtbRleEncoder>());
    else
      for (int p = 0; p < pr.partitions; ++p) encs.push_back(std::make_unique<VufEncoder>(pr.pixelBitWidth));
    for (auto& e : encs) ptrs.push_back(e.get());
    const RasterStats st = rasterizeToEncoders(contours, rs, ptrs, nullptr);
    Image img;
    for (auto& e : encs) img.blocks.push_back(e->finish());
    img.areaMm2 = static_cast<double>(st.nonzero) * pxAreaMm2;
    img.curedMm2 = static_cast<double>(st.levelSum) / rs.maxLevel * pxAreaMm2;
    return img;
  };
  const Image bottomImage = render(std::vector<char>(static_cast<size_t>(count), 1), true);
  std::vector<Image> sub;  // sub[j]: the bricks that still need light after the j-th distinct time
  for (double t : times) {
    std::vector<char> want(static_cast<size_t>(count), 0);
    for (int k = 0; k < count; ++k) want[static_cast<size_t>(k)] = time[static_cast<size_t>(k)] >= t - 1e-9;
    sub.push_back(render(want, false));
  }

  // the layers: the bottom ones as they are, then for every height one exposure per distinct time
  PrintProfile print = profile;
  print.transitionLayers = 0;
  print.bottomLayers = bottom;
  struct Step {
    LayerParams params;
    double z;
    const Image* image;
    bool moves;  // the platform goes up and down after this one (the per-layer overhead of the printer is spent here)
  };
  std::vector<Step> steps;
  for (int i = 0; i < bottom; ++i) steps.push_back({layerParams(print, i), (i + 1) * h, &bottomImage, true});
  const size_t n = times.size();
  for (int i = bottom; i < bottom + normal; ++i) {
    const LayerParams base = layerParams(print, i);
    for (size_t j = 0; j < n; ++j) {
      LayerParams lp = base;
      lp.exposure = times[j] - (j ? times[j - 1] : 0);
      if (j > 0) lp.waitBeforeCure = 0;  // the platform does not move between the exposures of a height
      if (j + 1 < n) {                   // ... and only moves after the last one
        lp.lightOff = lp.waitAfterCure = lp.waitAfterLift = 0;
        lp.liftHeight = lp.liftHeight2 = lp.retractHeight = lp.retractHeight2 = 0;
      }
      steps.push_back({lp, (i + 1) * h, &sub[j], j + 1 == n});
    }
  }

  SliceReport rep;
  const int layerCount = static_cast<int>(steps.size());
  rep.layerCount = layerCount;
  double seconds = 0;
  for (const Step& s : steps)
    seconds += (pr.estimateIgnoresMotion ? s.params.exposure : estimateLayerSeconds(s.params)) + (s.moves ? pr.layerOverheadSec : 0);
  rep.printSeconds = seconds;
  rep.volumeMm3 = bottomImage.curedMm2 * bottom * h + sub.front().curedMm2 * normal * h;
  rep.grams = rep.volumeMm3 / 1000.0 * resin.density;
  rep.cost = rep.volumeMm3 / 1e6 * resin.pricePerLiter;

  JobStats stats;
  stats.printSeconds = static_cast<uint32_t>(rep.printSeconds + 0.5);
  stats.volumeMm3 = static_cast<float>(rep.volumeMm3);
  stats.grams = static_cast<float>(rep.grams);
  stats.cost = static_cast<float>(rep.cost);

  // a picture of the bricks for the file
  Mesh preview;
  for (int k = 0; k < count; ++k) {
    Mesh b = Mesh::makeBox(spec.brickSize, spec.brickSize, (bottom + normal) * h);
    b.translate({centre[static_cast<size_t>(k)].x, centre[static_cast<size_t>(k)].y, 0});
    preview.append(b);
  }

  if (ctb) {
    CtbWriteInput cw;
    cw.layers.resize(steps.size());
    for (size_t i = 0; i < steps.size(); ++i) {
      CtbLayer& L = cw.layers[i];
      L.params = steps[i].params;
      L.z = static_cast<double>(static_cast<float>(steps[i].z));
      L.rle = steps[i].image->blocks[0];
      L.areaMm2 = static_cast<float>(steps[i].image->areaMm2);
    }
    cw.printer = pr;
    cw.print = print;
    cw.resin = resin;
    cw.stats = stats;
    renderPreviewRGB(preview, pr.ctb.previewWidth, pr.ctb.previewHeight, cw.previewRgb);
    if (!writeCtb5(outPath, cw, err)) return false;
  } else {
    GooWriteInput gw;
    gw.layers.resize(steps.size());
    for (size_t i = 0; i < steps.size(); ++i) {
      GooLayer& g = gw.layers[i];
      g.params = steps[i].params;
      g.z = steps[i].z;
      g.parts = steps[i].image->blocks;
    }
    gw.printer = pr;
    gw.print = print;
    gw.resin = resin;
    gw.stats = stats;
    gw.smallPreview565 = renderPreview565(preview, kSmallPreview);
    gw.bigPreview565 = renderPreview565(preview, kBigPreview);
    if (!writeGooV51(outPath, gw, err)) return false;
  }
  if (report) *report = rep;
  return true;
}

}  // namespace rs
