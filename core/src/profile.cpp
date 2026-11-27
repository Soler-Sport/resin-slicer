#include "rs/profile.h"

#include <algorithm>

namespace rs {

PrinterProfile jupiter2Printer() { return PrinterProfile{}; }
PrintProfile defaultPrintProfile() { return PrintProfile{}; }
ResinProfile defaultResin() { return ResinProfile{}; }

LayerParams layerParams(const PrintProfile& p, int index) {
  LayerParams lp;
  const bool bottom = index < p.bottomLayers;
  if (bottom) {
    lp.exposure = p.bottomExposure;
    lp.lightOff = p.bottomLightOffDelay;
    lp.waitAfterCure = p.bottomWaitAfterCure;
    lp.waitAfterLift = p.bottomWaitAfterLift;
    lp.waitBeforeCure = p.bottomWaitBeforeCure;
    lp.liftHeight = p.bottomLiftHeight;
    lp.liftSpeed = p.bottomLiftSpeed;
    lp.liftHeight2 = p.bottomLiftHeight2;
    lp.liftSpeed2 = p.bottomLiftSpeed2;
    lp.retractHeight = std::max(0.0, p.bottomLiftHeight - p.layerHeight);
    lp.retractSpeed = p.bottomRetractSpeed;
    lp.retractHeight2 = p.bottomLiftHeight2;
    lp.retractSpeed2 = p.bottomRetractSpeed2;
    lp.pwm = p.bottomPwm;
    return lp;
  }
  lp.exposure = p.exposure;
  lp.lightOff = p.lightOffDelay;
  lp.waitAfterCure = p.waitAfterCure;
  lp.waitAfterLift = p.waitAfterLift;
  lp.waitBeforeCure = p.waitBeforeCure;
  lp.liftHeight = p.liftHeight;
  lp.liftSpeed = p.liftSpeed;
  lp.liftHeight2 = p.liftHeight2;
  lp.liftSpeed2 = p.liftSpeed2;
  lp.retractHeight = std::max(0.0, p.liftHeight - p.layerHeight);
  lp.retractSpeed = p.retractSpeed;
  lp.retractHeight2 = p.liftHeight2;
  lp.retractSpeed2 = p.retractSpeed2;
  lp.pwm = p.pwm;
  const int k = index - p.bottomLayers + 1;  // 1..transitionLayers
  if (p.transitionLayers > 0 && k >= 1 && k <= p.transitionLayers) {
    const double steps = p.transitionLayers + (p.transitionExclusiveEnd ? 1 : 0);
    lp.exposure = p.bottomExposure + (p.exposure - p.bottomExposure) * k / steps;
  }
  return lp;
}

double estimateLayerSeconds(const LayerParams& lp) {
  auto move = [](double mm, double mmPerMin) { return mmPerMin > 0 ? mm / mmPerMin * 60.0 : 0.0; };
  return lp.exposure + lp.waitAfterCure + lp.waitAfterLift + lp.waitBeforeCure + move(lp.liftHeight, lp.liftSpeed) +
         move(lp.liftHeight2, lp.liftSpeed2) + move(lp.retractHeight, lp.retractSpeed) +
         move(lp.retractHeight2, lp.retractSpeed2);
}

double estimateJobSeconds(const PrintProfile& p, const PrinterProfile& printer, int layerCount) {
  double total = 0;
  for (int i = 0; i < layerCount; ++i) {
    const LayerParams lp = layerParams(p, i);
    total += (printer.estimateIgnoresMotion ? lp.exposure : estimateLayerSeconds(lp)) + printer.layerOverheadSec;
  }
  return total;
}

double filmPeelKgf(FilmType film, double areaMm2) {
  // The force to tear a cured layer off the film grows with its area. Rough values, kgf per cm² of the layer:
  // nFEP lets go of the whole area at once; ACF peels from the edge and needs about half.
  // shortcut: one constant per film, no resin or lift speed; refine from measurements on our printers
  constexpr double kNfepKgfPerCm2 = 0.12, kAcfKgfPerCm2 = 0.06;
  const double perCm2 = film == FilmType::Acf ? kAcfKgfPerCm2 : kNfepKgfPerCm2;
  return std::max(0.0, areaMm2) / 100.0 * perCm2;
}

double layerOffset(const PrintProfile& p, int index) {
  double shrink = 0;
  if (p.footShrink > 0) {
    if (index < p.bottomLayers) shrink = p.footShrink;
    else if (p.footFade > 0 && index < p.bottomLayers + p.footFade)
      shrink = p.footShrink * (1.0 - static_cast<double>(index - p.bottomLayers + 1) / (p.footFade + 1));
  }
  return p.contourOffset - shrink;
}

}  // namespace rs
