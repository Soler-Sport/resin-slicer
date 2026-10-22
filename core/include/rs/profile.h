// Printer / print / resin profiles and the per-layer parameter schedule.
#pragma once

#include <cstdint>
#include <string>

namespace rs {

struct PrinterProfile {
  std::string name = "ELEGOO Jupiter 2";
  std::string machineType = "ELEGOO Jupiter 2";
  int xres = 15120, yres = 6230;
  double sizeX = 302.4, sizeY = 161.98, sizeZ = 300.0;  // mm
  bool mirrorX = true, mirrorY = false;                  // flags written to the file header
  int partitions = 2;                                    // image sections per layer (columns)
  int pixelBitWidth = 3;                                 // gray quantisation used by the file format
  bool flipImageX = false, flipImageY = false;           // geometric flips applied while rasterising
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
  int antiAlias = 1;  // 1 = binary mask, 2/4/8 = sub-scanline supersampling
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
// Seconds a layer takes: exposure + waits + all lift/retract moves.
double estimateLayerSeconds(const LayerParams& lp);

}  // namespace rs
