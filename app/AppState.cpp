#include "AppState.h"

#include <QSettings>

namespace {
QSettings makeSettings() { return QSettings("ResinSlicer", "ResinSlicer"); }
}  // namespace

void AppState::load() {
  QSettings s = makeSettings();
  rs::PrinterProfile& p = printer;
  p.name = s.value("printer/name", QString::fromStdString(p.name)).toString().toStdString();
  p.machineType = s.value("printer/type", QString::fromStdString(p.machineType)).toString().toStdString();
  p.xres = s.value("printer/xres", p.xres).toInt();
  p.yres = s.value("printer/yres", p.yres).toInt();
  p.sizeX = s.value("printer/sizeX", p.sizeX).toDouble();
  p.sizeY = s.value("printer/sizeY", p.sizeY).toDouble();
  p.sizeZ = s.value("printer/sizeZ", p.sizeZ).toDouble();
  p.mirrorX = s.value("printer/mirrorX", p.mirrorX).toBool();
  p.mirrorY = s.value("printer/mirrorY", p.mirrorY).toBool();
  p.partitions = s.value("printer/partitions", p.partitions).toInt();
  p.pixelBitWidth = s.value("printer/pixelBitWidth", p.pixelBitWidth).toInt();
  p.flipImageX = s.value("printer/flipImageX", p.flipImageX).toBool();
  p.flipImageY = s.value("printer/flipImageY", p.flipImageY).toBool();

  rs::PrintProfile& q = print;
  q.layerHeight = s.value("print/layerHeight", q.layerHeight).toDouble();
  q.bottomLayers = s.value("print/bottomLayers", q.bottomLayers).toInt();
  q.transitionLayers = s.value("print/transitionLayers", q.transitionLayers).toInt();
  q.exposure = s.value("print/exposure", q.exposure).toDouble();
  q.bottomExposure = s.value("print/bottomExposure", q.bottomExposure).toDouble();
  q.liftHeight = s.value("print/liftHeight", q.liftHeight).toDouble();
  q.liftSpeed = s.value("print/liftSpeed", q.liftSpeed).toDouble();
  q.liftHeight2 = s.value("print/liftHeight2", q.liftHeight2).toDouble();
  q.liftSpeed2 = s.value("print/liftSpeed2", q.liftSpeed2).toDouble();
  q.retractSpeed = s.value("print/retractSpeed", q.retractSpeed).toDouble();
  q.retractSpeed2 = s.value("print/retractSpeed2", q.retractSpeed2).toDouble();
  q.bottomLiftHeight = q.liftHeight;
  q.bottomLiftSpeed = q.liftSpeed;
  q.bottomLiftHeight2 = q.liftHeight2;
  q.bottomLiftSpeed2 = q.liftSpeed2;
  q.bottomRetractSpeed = q.retractSpeed;
  q.bottomRetractSpeed2 = q.retractSpeed2;
  q.antiAlias = s.value("print/antiAlias", q.antiAlias).toInt();

  resin.name = s.value("resin/name", QString::fromStdString(resin.name)).toString().toStdString();
  resin.density = s.value("resin/density", resin.density).toDouble();
  resin.pricePerLiter = s.value("resin/price", resin.pricePerLiter).toDouble();

  lastDir = s.value("app/lastDir").toString();
}

void AppState::save() const {
  QSettings s = makeSettings();
  const rs::PrinterProfile& p = printer;
  s.setValue("printer/name", QString::fromStdString(p.name));
  s.setValue("printer/type", QString::fromStdString(p.machineType));
  s.setValue("printer/xres", p.xres);
  s.setValue("printer/yres", p.yres);
  s.setValue("printer/sizeX", p.sizeX);
  s.setValue("printer/sizeY", p.sizeY);
  s.setValue("printer/sizeZ", p.sizeZ);
  s.setValue("printer/mirrorX", p.mirrorX);
  s.setValue("printer/mirrorY", p.mirrorY);
  s.setValue("printer/partitions", p.partitions);
  s.setValue("printer/pixelBitWidth", p.pixelBitWidth);
  s.setValue("printer/flipImageX", p.flipImageX);
  s.setValue("printer/flipImageY", p.flipImageY);

  const rs::PrintProfile& q = print;
  s.setValue("print/layerHeight", q.layerHeight);
  s.setValue("print/bottomLayers", q.bottomLayers);
  s.setValue("print/transitionLayers", q.transitionLayers);
  s.setValue("print/exposure", q.exposure);
  s.setValue("print/bottomExposure", q.bottomExposure);
  s.setValue("print/liftHeight", q.liftHeight);
  s.setValue("print/liftSpeed", q.liftSpeed);
  s.setValue("print/liftHeight2", q.liftHeight2);
  s.setValue("print/liftSpeed2", q.liftSpeed2);
  s.setValue("print/retractSpeed", q.retractSpeed);
  s.setValue("print/retractSpeed2", q.retractSpeed2);
  s.setValue("print/antiAlias", q.antiAlias);

  s.setValue("resin/name", QString::fromStdString(resin.name));
  s.setValue("resin/density", resin.density);
  s.setValue("resin/price", resin.pricePerLiter);

  s.setValue("app/lastDir", lastDir);
}
