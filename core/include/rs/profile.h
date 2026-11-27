// Printer / print / resin profiles and the per-layer parameter schedule.
#pragma once

#include <cstdint>
#include <string>

namespace rs {

enum class FileFormat { Goo51, Ctb5 };

// The film at the bottom of the vat: it sets how hard a cured layer pulls on it when the plate lifts.
enum class FilmType { Nfep, Acf };

// The part of the plate the printer may use, set in from its edges ("Build Area Offset" of the reference), mm:
// left, right, back, front. Off, the whole plate is used. Only placement and the checks use it; the image is not cut.
struct BuildArea {
  bool enabled = false;
  double left = 0, right = 0, back = 0, front = 0;
};

// Constants of the CTB container that the printer ignores or that depend on the model rather
// than on the job. Defaults come from a file written for the ELEGOO Saturn 4 Ultra.
struct CtbConsts {
  double restAfterRetract = 4.0, restAfterRetract2 = 4.0, restBeforeLift = 1.0;
  double four1 = 4.0, four2 = 4.0;
  uint32_t projectorType = 1, unknown3 = 1, unknown8 = 1;
  uint32_t settingsUnknown6 = 0x45ac014cu;
  uint32_t pad3to6 = 2;  // four settings words that are 2 in 12K files and 0 in 16K files
  uint32_t headerUnknown7 = 42;
  uint8_t antiAliasFlag = 7;
  uint32_t antiAliasLevel = 1;
  int previewWidth = 367, previewHeight = 404;
};

struct PrinterProfile {
  std::string id = "elegoo-jupiter-2";
  std::string name = "ELEGOO Jupiter 2";
  std::string machineType = "ELEGOO Jupiter 2";
  std::string vendor = "ELEGOO";
  std::string protocol = "el3d5";                        // network driver
  FileFormat format = FileFormat::Goo51;
  int xres = 15120, yres = 6230;
  double sizeX = 302.4, sizeY = 161.98, sizeZ = 300.0;  // mm
  bool mirrorX = true, mirrorY = false;                  // flags written to the file header
  int partitions = 2;                                    // image sections per layer (columns)
  int pixelBitWidth = 3;                                 // gray quantisation used by the file format
  bool flipImageX = false, flipImageY = false;           // geometric flips applied while rasterising
  BuildArea area;
  // The usable rectangle in platform coordinates (the middle of the plate is 0, 0).
  void usableArea(double& x0, double& y0, double& x1, double& y1) const {
    const bool on = area.enabled;
    x0 = -sizeX / 2 + (on ? area.left : 0);
    x1 = sizeX / 2 - (on ? area.right : 0);
    y0 = -sizeY / 2 + (on ? area.front : 0);
    y1 = sizeY / 2 - (on ? area.back : 0);
  }
  // Whether the XY extent fits the usable rectangle.
  bool fitsArea(double minX, double minY, double maxX, double maxY) const {
    double x0, y0, x1, y1;
    usableArea(x0, y0, x1, y1);
    return minX >= x0 - 1e-9 && maxX <= x1 + 1e-9 && minY >= y0 - 1e-9 && maxY <= y1 + 1e-9;
  }
  // The vendor slicer places the model origin at pixel offset (+shiftX, +shiftY) from the image centre.
  double originShiftX = 0, originShiftY = 0;
  // Print-time estimate calibrated against the vendor slicer: a fixed per-layer overhead on top of the
  // modelled moves, or (when the file's lift values are placeholders) on top of the exposure alone.
  double layerOverheadSec = 0;
  bool estimateIgnoresMotion = false;
  FilmType film = FilmType::Nfep;
  double filmLimitKgf = 15;  // the peel force the film is trusted with: above it the slice gets a warning
  CtbConsts ctb;

  const char* fileExtension() const { return format == FileFormat::Ctb5 ? ".ctb" : ".goo"; }
};

// Figures reported in the file header.
struct JobStats {
  uint32_t printSeconds = 0;
  float volumeMm3 = 0, grams = 0, cost = 0;
};

struct ResinProfile {
  std::string name = "Normal";
  std::string type;
  uint8_t color[3] = {0, 0, 0};
  double density = 1.15;       // g/ml
  double tackiness = 0.0;
  double pricePerLiter = 0.0;
  std::string currency = "$";
};

struct PrintProfile {
  std::string name = "Normal";
  double layerHeight = 0.05;
  int bottomLayers = 4;
  int transitionLayers = 10;
  double exposure = 3.0, bottomExposure = 36.0;
  bool delayIsWaitTime = true;
  double lightOffDelay = 0, bottomLightOffDelay = 0;
  double waitAfterCure = 0, waitAfterLift = 1, waitBeforeCure = 1;
  double bottomWaitAfterCure = 0, bottomWaitAfterLift = 1, bottomWaitBeforeCure = 1;
  // Two-stage lift (mm, mm/min). Retract height of stage 1 is lift - layerHeight so the
  // platform finishes one layer higher than it started.
  double liftHeight = 4.5, liftSpeed = 60, liftHeight2 = 4.5, liftSpeed2 = 280;
  double bottomLiftHeight = 4.5, bottomLiftSpeed = 60, bottomLiftHeight2 = 4.5, bottomLiftSpeed2 = 280;
  double retractSpeed = 280, retractSpeed2 = 60;
  double bottomRetractSpeed = 280, bottomRetractSpeed2 = 60;
  int pwm = 255, bottomPwm = 255;
  int antiAlias = 1;  // 1 = binary mask, >1 = exact area coverage (gray levels)
  int grayLevels = 0;  // with anti-aliasing: 0 = every level the format has, N >= 2 = N levels (2, 4, 8, 16)
  // gray scale (as Gray Scale Level of CHITUBOX): the anti-aliasing levels of the edge mapped into
  // grayScaleMin..grayScaleMax of 255
  bool grayScale = false;
  int grayScaleMin = 159, grayScaleMax = 255;
  // Exposure ramp over the transition layers: k/T (reaches the normal value on the last transition
  // layer) or k/(T+1) (one more step, as the Saturn slicer does).
  bool transitionExclusiveEnd = false;
  // Compensation of the light bleeding past the mask (mm). contourOffset moves the edge of every layer (positive grows
  // the part, negative shrinks it). footShrink pulls the edge in further on the bottom layers, which are exposed longest
  // and spread into an "elephant foot"; over the next footFade layers the extra shrink fades out linearly.
  double contourOffset = 0;
  double footShrink = 0;
  int footFade = 0;
};

struct LayerParams {
  double exposure = 0, lightOff = 0;
  double waitAfterCure = 0, waitAfterLift = 0, waitBeforeCure = 0;
  double liftHeight = 0, liftSpeed = 0, liftHeight2 = 0, liftSpeed2 = 0;
  double retractHeight = 0, retractSpeed = 0, retractHeight2 = 0, retractSpeed2 = 0;
  int pwm = 255;
};

PrinterProfile jupiter2Printer();
PrintProfile defaultPrintProfile();
ResinProfile defaultResin();

// Parameters for layer `index` (0 based): bottom layers, then a linear exposure ramp over the
// transition layers, then normal layers.
LayerParams layerParams(const PrintProfile& p, int index);
// How far the edge of layer `index` (0 based) is moved, mm: contourOffset less the foot shrink of that layer.
double layerOffset(const PrintProfile& p, int index);
// Seconds a layer takes: exposure + waits + all lift/retract moves.
double estimateLayerSeconds(const LayerParams& lp);
// Whole-job estimate for `layerCount` layers, including the printer's calibrated per-layer overhead.
double estimateJobSeconds(const PrintProfile& p, const PrinterProfile& printer, int layerCount);
// A rough peel force (kgf) of a layer curing `areaMm2` on the film: what the film carries when the plate lifts.
double filmPeelKgf(FilmType film, double areaMm2);

}  // namespace rs
