#include "AppState.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace {

QSettings makeSettings() { return QSettings("ResinSlicer", "ResinSlicer"); }

QString printKey(const std::string& id, const char* name) {
  return QString("print/%1/%2").arg(QString::fromStdString(id), name);
}

}  // namespace

bool AppState::selectPrinter(const std::string& id) {
  const rs::CatalogEntry* e = catalog.find(id);
  if (!e) return false;
  printerId = id;
  printer = e->printer;
  print = e->print;
  resin = e->resin;
  return true;
}

void AppState::load() {
  // User catalogs: next to the executable and in the application data folder.
  std::string err;
  for (const QString& dir : {QCoreApplication::applicationDirPath(),
                             QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)}) {
    const QString f = QDir(dir).filePath("printers.json");
    if (QFileInfo::exists(f)) catalog.loadFile(f.toStdString(), err);
  }

  QSettings s = makeSettings();
  const std::string saved = s.value("printer/id", QString::fromStdString(printerId)).toString().toStdString();
  if (!selectPrinter(saved)) selectPrinter("elegoo-jupiter-2");

  rs::PrintProfile& q = print;
  const std::string id = printerId;
  q.layerHeight = s.value(printKey(id, "layerHeight"), q.layerHeight).toDouble();
  q.bottomLayers = s.value(printKey(id, "bottomLayers"), q.bottomLayers).toInt();
  q.transitionLayers = s.value(printKey(id, "transitionLayers"), q.transitionLayers).toInt();
  q.exposure = s.value(printKey(id, "exposure"), q.exposure).toDouble();
  q.bottomExposure = s.value(printKey(id, "bottomExposure"), q.bottomExposure).toDouble();
  q.liftHeight = s.value(printKey(id, "liftHeight"), q.liftHeight).toDouble();
  q.liftSpeed = s.value(printKey(id, "liftSpeed"), q.liftSpeed).toDouble();
  q.liftHeight2 = s.value(printKey(id, "liftHeight2"), q.liftHeight2).toDouble();
  q.liftSpeed2 = s.value(printKey(id, "liftSpeed2"), q.liftSpeed2).toDouble();
  q.retractSpeed = s.value(printKey(id, "retractSpeed"), q.retractSpeed).toDouble();
  q.retractSpeed2 = s.value(printKey(id, "retractSpeed2"), q.retractSpeed2).toDouble();
  q.bottomLiftHeight = q.liftHeight;
  q.bottomLiftSpeed = q.liftSpeed;
  q.bottomLiftHeight2 = q.liftHeight2;
  q.bottomLiftSpeed2 = q.liftSpeed2;
  q.bottomRetractSpeed = q.retractSpeed;
  q.bottomRetractSpeed2 = q.retractSpeed2;
  q.antiAlias = s.value(printKey(id, "antiAlias"), q.antiAlias).toInt();

  resin.name = s.value(printKey(id, "resinName"), QString::fromStdString(resin.name)).toString().toStdString();
  resin.density = s.value(printKey(id, "resinDensity"), resin.density).toDouble();
  resin.pricePerLiter = s.value(printKey(id, "resinPrice"), resin.pricePerLiter).toDouble();

  lastDir = s.value("app/lastDir").toString();
}

void AppState::save() const {
  QSettings s = makeSettings();
  s.setValue("printer/id", QString::fromStdString(printerId));
  const rs::PrintProfile& q = print;
  const std::string id = printerId;
  s.setValue(printKey(id, "layerHeight"), q.layerHeight);
  s.setValue(printKey(id, "bottomLayers"), q.bottomLayers);
  s.setValue(printKey(id, "transitionLayers"), q.transitionLayers);
  s.setValue(printKey(id, "exposure"), q.exposure);
  s.setValue(printKey(id, "bottomExposure"), q.bottomExposure);
  s.setValue(printKey(id, "liftHeight"), q.liftHeight);
  s.setValue(printKey(id, "liftSpeed"), q.liftSpeed);
  s.setValue(printKey(id, "liftHeight2"), q.liftHeight2);
  s.setValue(printKey(id, "liftSpeed2"), q.liftSpeed2);
  s.setValue(printKey(id, "retractSpeed"), q.retractSpeed);
  s.setValue(printKey(id, "retractSpeed2"), q.retractSpeed2);
  s.setValue(printKey(id, "antiAlias"), q.antiAlias);
  s.setValue(printKey(id, "resinName"), QString::fromStdString(resin.name));
  s.setValue(printKey(id, "resinDensity"), resin.density);
  s.setValue(printKey(id, "resinPrice"), resin.pricePerLiter);
  s.setValue("app/lastDir", lastDir);
}
