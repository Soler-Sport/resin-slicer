#include "AppState.h"
#include "Lang.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDirIterator>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSettings>

#include "ScaleXCore.h"
#include "Settings.h"
#include <QStandardPaths>
#include <algorithm>

#include "rs/chitubox_machines.h"

namespace {

QSettings makeSettings() { return appSettings(); }

QString printKey(const std::string& id, const char* name) {
  return QString("print/%1/%2").arg(QString::fromStdString(id), name);
}

// RS_USER_DIR moves the user data (profiles, user printers) elsewhere: automated checks must not touch the real ones.
QString dataDir() {
  const QString env = qEnvironmentVariable("RS_USER_DIR");
  return env.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : env;
}
QString profilesPath() { return QDir(dataDir()).filePath("profiles.json"); }
QString printersPath() { return QDir(dataDir()).filePath("printers.json"); }

// The folder with the shipped printer files: next to the executable unless RS_PRINTERS_DIR says otherwise.
QString shippedPrintersDir() {
  const QString env = qEnvironmentVariable("RS_PRINTERS_DIR");
  if (!env.isEmpty()) return env;
  return QDir(QCoreApplication::applicationDirPath()).filePath("printers");
}

QJsonObject readObject(const QString& path, QString* err = nullptr) {
  QFile f(path);
  if (!f.exists()) return {};
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = lang::tr("Не удалось открыть %1").arg(path);
    return {};
  }
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if (!doc.isObject()) {
    if (err) *err = lang::tr("Ошибка разбора %1: %2").arg(path, pe.errorString());
    return {};
  }
  return doc.object();
}

// Written to a temporary file that replaces the old one only when it is whole: a crash or a full disk in the
// middle leaves the old file as it was.
bool writeObject(const QString& path, const QJsonObject& o) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly)) return false;
  return f.write(QJsonDocument(o).toJson()) >= 0 && f.commit();
}

// The file a change is written into: false when it is there but cannot be read, so that the change is not
// written over it (that would keep the change and lose everything else the file held).
bool readForUpdate(const QString& path, QJsonObject& root) {
  QString err;
  root = readObject(path, &err);
  if (err.isEmpty()) return true;
  qWarning("%s: not changed, it cannot be read (%s)", qPrintable(path), qPrintable(err));
  return false;
}

QJsonArray pair(double a, double b) { return QJsonArray{a, b}; }

QJsonObject printToJson(const rs::PrintProfile& p) {
  return QJsonObject{
      {"layerHeight", p.layerHeight}, {"bottomLayers", p.bottomLayers}, {"transitionLayers", p.transitionLayers},
      {"transitionExclusiveEnd", p.transitionExclusiveEnd}, {"exposure", p.exposure},
      {"bottomExposure", p.bottomExposure}, {"delayIsWaitTime", p.delayIsWaitTime},
      {"lightOffDelay", p.lightOffDelay}, {"bottomLightOffDelay", p.bottomLightOffDelay},
      {"waitAfterCure", p.waitAfterCure}, {"waitAfterLift", p.waitAfterLift}, {"waitBeforeCure", p.waitBeforeCure},
      {"bottomWaitAfterCure", p.bottomWaitAfterCure}, {"bottomWaitAfterLift", p.bottomWaitAfterLift},
      {"bottomWaitBeforeCure", p.bottomWaitBeforeCure},
      {"liftHeight", p.liftHeight}, {"liftSpeed", p.liftSpeed}, {"liftHeight2", p.liftHeight2}, {"liftSpeed2", p.liftSpeed2},
      {"bottomLiftHeight", p.bottomLiftHeight}, {"bottomLiftSpeed", p.bottomLiftSpeed},
      {"bottomLiftHeight2", p.bottomLiftHeight2}, {"bottomLiftSpeed2", p.bottomLiftSpeed2},
      {"retractSpeed", p.retractSpeed}, {"retractSpeed2", p.retractSpeed2},
      {"bottomRetractSpeed", p.bottomRetractSpeed}, {"bottomRetractSpeed2", p.bottomRetractSpeed2},
      {"pwm", p.pwm}, {"bottomPwm", p.bottomPwm}, {"antiAlias", p.antiAlias},
      {"grayLevels", p.grayLevels}, {"contourOffset", p.contourOffset}, {"footShrink", p.footShrink},
      {"footFade", p.footFade}, {"grayScale", p.grayScale}, {"grayScaleMin", p.grayScaleMin},
      {"grayScaleMax", p.grayScaleMax}};
}

void printFromJson(const QJsonObject& o, rs::PrintProfile& p) {
  auto num = [&](const char* k, double d) { return o.contains(k) ? o.value(k).toDouble(d) : d; };
  auto boolean = [&](const char* k, bool d) { return o.contains(k) ? o.value(k).toBool(d) : d; };
  p.layerHeight = num("layerHeight", p.layerHeight);
  p.bottomLayers = static_cast<int>(num("bottomLayers", p.bottomLayers));
  p.transitionLayers = static_cast<int>(num("transitionLayers", p.transitionLayers));
  p.transitionExclusiveEnd = boolean("transitionExclusiveEnd", p.transitionExclusiveEnd);
  p.exposure = num("exposure", p.exposure);
  p.bottomExposure = num("bottomExposure", p.bottomExposure);
  p.delayIsWaitTime = boolean("delayIsWaitTime", p.delayIsWaitTime);
  p.lightOffDelay = num("lightOffDelay", p.lightOffDelay);
  p.bottomLightOffDelay = num("bottomLightOffDelay", p.bottomLightOffDelay);
  p.waitAfterCure = num("waitAfterCure", p.waitAfterCure);
  p.waitAfterLift = num("waitAfterLift", p.waitAfterLift);
  p.waitBeforeCure = num("waitBeforeCure", p.waitBeforeCure);
  p.bottomWaitAfterCure = num("bottomWaitAfterCure", p.bottomWaitAfterCure);
  p.bottomWaitAfterLift = num("bottomWaitAfterLift", p.bottomWaitAfterLift);
  p.bottomWaitBeforeCure = num("bottomWaitBeforeCure", p.bottomWaitBeforeCure);
  p.liftHeight = num("liftHeight", p.liftHeight);
  p.liftSpeed = num("liftSpeed", p.liftSpeed);
  p.liftHeight2 = num("liftHeight2", p.liftHeight2);
  p.liftSpeed2 = num("liftSpeed2", p.liftSpeed2);
  p.bottomLiftHeight = num("bottomLiftHeight", p.bottomLiftHeight);
  p.bottomLiftSpeed = num("bottomLiftSpeed", p.bottomLiftSpeed);
  p.bottomLiftHeight2 = num("bottomLiftHeight2", p.bottomLiftHeight2);
  p.bottomLiftSpeed2 = num("bottomLiftSpeed2", p.bottomLiftSpeed2);
  p.retractSpeed = num("retractSpeed", p.retractSpeed);
  p.retractSpeed2 = num("retractSpeed2", p.retractSpeed2);
  p.bottomRetractSpeed = num("bottomRetractSpeed", p.bottomRetractSpeed);
  p.bottomRetractSpeed2 = num("bottomRetractSpeed2", p.bottomRetractSpeed2);
  p.pwm = static_cast<int>(num("pwm", p.pwm));
  p.bottomPwm = static_cast<int>(num("bottomPwm", p.bottomPwm));
  p.antiAlias = static_cast<int>(num("antiAlias", p.antiAlias));
  p.grayLevels = static_cast<int>(num("grayLevels", p.grayLevels));
  p.grayScale = boolean("grayScale", p.grayScale);
  p.grayScaleMin = static_cast<int>(num("grayScaleMin", p.grayScaleMin));
  p.grayScaleMax = static_cast<int>(num("grayScaleMax", p.grayScaleMax));
  p.contourOffset = num("contourOffset", p.contourOffset);
  p.footShrink = num("footShrink", p.footShrink);
  p.footFade = static_cast<int>(num("footFade", p.footFade));
}

QJsonObject resinToJson(const rs::ResinProfile& r) {
  return QJsonObject{{"name", QString::fromStdString(r.name)}, {"type", QString::fromStdString(r.type)},
                     {"density", r.density}, {"pricePerLiter", r.pricePerLiter},
                     {"currency", QString::fromStdString(r.currency)}};
}

void resinFromJson(const QJsonObject& o, rs::ResinProfile& r) {
  if (o.contains("name")) r.name = o.value("name").toString().toStdString();
  if (o.contains("type")) r.type = o.value("type").toString().toStdString();
  r.density = o.contains("density") ? o.value("density").toDouble(r.density) : r.density;
  r.pricePerLiter = o.contains("pricePerLiter") ? o.value("pricePerLiter").toDouble(r.pricePerLiter) : r.pricePerLiter;
  if (o.contains("currency")) r.currency = o.value("currency").toString().toStdString();
}

// A printer in the schema of the printer catalog (see rs::Catalog); the print block holds the default profile.
QJsonObject entryToJson(const rs::CatalogEntry& e) {
  const rs::PrinterProfile& p = e.printer;
  const rs::PrintProfile& d = e.print;
  QJsonObject print{{"layerHeight", d.layerHeight}, {"bottomLayers", d.bottomLayers},
                    {"transitionLayers", d.transitionLayers}, {"transitionExclusiveEnd", d.transitionExclusiveEnd},
                    {"exposure", d.exposure}, {"bottomExposure", d.bottomExposure},
                    {"lightOff", pair(d.lightOffDelay, d.bottomLightOffDelay)}, {"antiAlias", d.antiAlias},
                    {"grayLevels", d.grayLevels}, {"grayScale", d.grayScale}, {"grayScaleMin", d.grayScaleMin},
                    {"grayScaleMax", d.grayScaleMax}, {"contourOffset", d.contourOffset}, {"footShrink", d.footShrink},
                    {"footFade", d.footFade}, {"lift", pair(d.liftHeight, d.liftSpeed)}, {"lift2", pair(d.liftHeight2, d.liftSpeed2)},
                    {"retractSpeed", pair(d.retractSpeed, d.retractSpeed2)},
                    {"waits", QJsonArray{d.waitAfterCure, d.waitAfterLift, d.waitBeforeCure}}, {"pwm", d.pwm}};
  QJsonObject ctb{{"preview", QJsonArray{p.ctb.previewWidth, p.ctb.previewHeight}},
                  {"restAfterRetract", p.ctb.restAfterRetract}, {"restAfterRetract2", p.ctb.restAfterRetract2},
                  {"restBeforeLift", p.ctb.restBeforeLift}, {"antiAliasLevel", static_cast<double>(p.ctb.antiAliasLevel)},
                  {"unknown8", static_cast<double>(p.ctb.unknown8)},
                  {"unknown6", static_cast<double>(p.ctb.settingsUnknown6)}, {"pad3to6", static_cast<double>(p.ctb.pad3to6)},
                  {"projectorType", static_cast<double>(p.ctb.projectorType)}};
  QJsonObject o{{"id", QString::fromStdString(p.id)}, {"name", QString::fromStdString(p.name)},
                {"machineType", QString::fromStdString(p.machineType)}, {"vendor", QString::fromStdString(p.vendor)},
                {"protocol", QString::fromStdString(p.protocol)},
                {"format", p.format == rs::FileFormat::Ctb5 ? "ctb5" : "goo5.1"},
                {"resolution", QJsonArray{p.xres, p.yres}}, {"size", QJsonArray{p.sizeX, p.sizeY, p.sizeZ}},
                {"mirror", QJsonArray{p.mirrorX, p.mirrorY}}, {"flip", QJsonArray{p.flipImageX, p.flipImageY}},
                {"buildArea", QJsonObject{{"enabled", p.area.enabled},
                                          {"offsets", QJsonArray{p.area.left, p.area.right, p.area.back, p.area.front}}}},
                {"partitions", p.partitions}, {"pixelBits", p.pixelBitWidth},
                {"originShift", pair(p.originShiftX, p.originShiftY)}, {"layerOverhead", p.layerOverheadSec},
                {"estimateIgnoresMotion", p.estimateIgnoresMotion},
                {"film", p.film == rs::FilmType::Acf ? "acf" : "nfep"}, {"filmLimit", p.filmLimitKgf},
                {"ctb", ctb}, {"print", print},
                {"resin", QJsonObject{{"name", QString::fromStdString(e.resin.name)},
                                      {"type", QString::fromStdString(e.resin.type)}, {"density", e.resin.density}}}};
  return o;
}

// Inserts or replaces a printer in the user's printers.json.
void writeUserPrinter(const rs::CatalogEntry& e) {
  QJsonObject root;
  if (!readForUpdate(printersPath(), root)) return;
  QJsonArray arr = root.value("printers").toArray();
  const QString id = QString::fromStdString(e.printer.id);
  bool replaced = false;
  for (int i = 0; i < arr.size(); ++i)
    if (arr[i].toObject().value("id").toString() == id) {
      arr[i] = entryToJson(e);
      replaced = true;
    }
  if (!replaced) arr.append(entryToJson(e));
  root["printers"] = arr;
  writeObject(printersPath(), root);
}

// Files saved before the rows of the Saturn images were corrected carry flip [false, false], which overrides the
// fixed shipped entry and prints mirrored. Once, such entries take the flip of the shipped printer of the same machine
// type; a choice made in the settings after that stays.
void repairSavedFlips(const rs::Catalog& shipped) {
  QSettings s = makeSettings();
  if (s.value("printers/flipsRepaired").toBool()) return;
  s.setValue("printers/flipsRepaired", true);
  QJsonObject root;
  if (!readForUpdate(printersPath(), root)) return;
  QJsonArray arr = root.value("printers").toArray();
  bool changed = false;
  for (int i = 0; i < arr.size(); ++i) {
    QJsonObject o = arr[i].toObject();
    const QJsonArray flip = o.value("flip").toArray();
    if (flip.size() >= 2 && (flip[0].toBool() || flip[1].toBool())) continue;  // set by hand
    for (const rs::CatalogEntry& e : shipped.entries())
      if (e.printer.machineType == o.value("machineType").toString().toStdString() &&
          (e.printer.flipImageX || e.printer.flipImageY)) {
        o["flip"] = QJsonArray{e.printer.flipImageX, e.printer.flipImageY};
        arr[i] = o;
        changed = true;
        break;
      }
  }
  if (!changed) return;
  root["printers"] = arr;
  writeObject(printersPath(), root);
}

// The second correction moved the flip to the columns (X) after a CHITUBOX slice, but a print on the 12K with it came
// out turned half round: the rows (Y) were right. Copies saved with [true, false] take the flip of the shipped printer
// of the same machine type, once.
void repairSavedFlipAxis(const rs::Catalog& shipped) {
  QSettings s = makeSettings();
  if (s.value("printers/flipRowsRepaired").toBool()) return;
  s.setValue("printers/flipRowsRepaired", true);
  QJsonObject root;
  if (!readForUpdate(printersPath(), root)) return;
  QJsonArray arr = root.value("printers").toArray();
  bool changed = false;
  for (int i = 0; i < arr.size(); ++i) {
    QJsonObject o = arr[i].toObject();
    const QJsonArray flip = o.value("flip").toArray();
    if (flip.size() < 2 || !flip[0].toBool() || flip[1].toBool()) continue;
    for (const rs::CatalogEntry& e : shipped.entries())
      if (e.printer.machineType == o.value("machineType").toString().toStdString() && !e.printer.flipImageX &&
          e.printer.flipImageY) {
        o["flip"] = QJsonArray{false, true};
        arr[i] = o;
        changed = true;
        break;
      }
  }
  if (!changed) return;
  root["printers"] = arr;
  writeObject(printersPath(), root);
}

// The printers converted from CHITUBOX machine files, shipped with the program (data/printers/chitubox).
QString chituboxMachinesPath() { return QDir(shippedPrintersDir()).filePath("chitubox/machines.json"); }

bool sameType(const std::string& a, const std::string& b) {
  return QString::fromStdString(a).compare(QString::fromStdString(b), Qt::CaseInsensitive) == 0;
}

void eraseUserPrinter(const std::string& id) {
  QJsonObject root;
  if (!readForUpdate(printersPath(), root)) return;
  QJsonArray kept;
  for (const QJsonValue& v : root.value("printers").toArray())
    if (v.toObject().value("id").toString() != QString::fromStdString(id)) kept.append(v);
  root["printers"] = kept;
  writeObject(printersPath(), root);
}

// Values saved by older versions (one set of print parameters per printer in QSettings).
void applyLegacy(rs::PrintProfile& q, rs::ResinProfile& r, const std::string& id) {
  const QSettings s = appSettings();
  auto key = [&](const char* n) { return printKey(id, n); };
  if (!s.contains(key("layerHeight"))) return;
  q.layerHeight = s.value(key("layerHeight"), q.layerHeight).toDouble();
  q.bottomLayers = s.value(key("bottomLayers"), q.bottomLayers).toInt();
  q.transitionLayers = s.value(key("transitionLayers"), q.transitionLayers).toInt();
  q.exposure = s.value(key("exposure"), q.exposure).toDouble();
  q.bottomExposure = s.value(key("bottomExposure"), q.bottomExposure).toDouble();
  q.liftHeight = s.value(key("liftHeight"), q.liftHeight).toDouble();
  q.liftSpeed = s.value(key("liftSpeed"), q.liftSpeed).toDouble();
  q.liftHeight2 = s.value(key("liftHeight2"), q.liftHeight2).toDouble();
  q.liftSpeed2 = s.value(key("liftSpeed2"), q.liftSpeed2).toDouble();
  q.retractSpeed = s.value(key("retractSpeed"), q.retractSpeed).toDouble();
  q.retractSpeed2 = s.value(key("retractSpeed2"), q.retractSpeed2).toDouble();
  q.bottomLiftHeight = q.liftHeight;
  q.bottomLiftSpeed = q.liftSpeed;
  q.bottomLiftHeight2 = q.liftHeight2;
  q.bottomLiftSpeed2 = q.liftSpeed2;
  q.bottomRetractSpeed = q.retractSpeed;
  q.bottomRetractSpeed2 = q.retractSpeed2;
  q.antiAlias = s.value(key("antiAlias"), q.antiAlias).toInt();
  r.name = s.value(key("resinName"), QString::fromStdString(r.name)).toString().toStdString();
  r.density = s.value(key("resinDensity"), r.density).toDouble();
  r.pricePerLiter = s.value(key("resinPrice"), r.pricePerLiter).toDouble();
}

NamedProfile profileFromJson(const QJsonObject& o, const rs::CatalogEntry* base, const rs::PrintProfile& fallbackPrint,
                             const rs::ResinProfile& fallbackResin) {
  NamedProfile np;
  np.name = o.value("name").toString(lang::tr("Профиль"));
  np.print = base ? base->print : fallbackPrint;
  np.resin = base ? base->resin : fallbackResin;
  printFromJson(o.value("print").toObject(), np.print);
  resinFromJson(o.value("resin").toObject(), np.resin);
  return np;
}

QJsonObject profileToJson(const NamedProfile& p) {
  return QJsonObject{{"name", p.name}, {"print", printToJson(p.print)}, {"resin", resinToJson(p.resin)}};
}

}  // namespace

QString userDataDir() { return dataDir(); }

bool AppState::exportChituboxMachines(const QStringList& dirs, const QString& out, QString* report) {
  rs::Catalog shipped, imported;
  std::string err;
  shipped.loadDirectory(shippedPrintersDir().toStdString(), err);
  QSet<QString> skipped;  // the same machine is in both installations
  int files = 0;
  QStringList errors;
  for (const QString& d : dirs) {
    const rs::ChituboxImport r = rs::importChituboxMachines(d.toStdString(), imported, shipped);
    files += r.files;
    for (const std::string& m : r.unsupported) skipped.insert(QString::fromStdString(m).toLower());
    for (const std::string& e : r.errors) errors << QString::fromStdString(e);
  }
  QJsonArray arr;
  for (const rs::CatalogEntry& e : imported.entries()) arr.append(entryToJson(e));
  const bool ok = files > 0 && writeObject(out, QJsonObject{{"unsupported", static_cast<int>(skipped.size())}, {"printers", arr}});
  if (report)
    *report = QString("%1 files, %2 printers, %3 in other formats, %4 broken\n%5")
                  .arg(files).arg(arr.size()).arg(skipped.size()).arg(errors.size()).arg(errors.join('\n'));
  return ok;
}

bool AppState::isCustomPrinter(const std::string& id) { return id.rfind("user-", 0) == 0; }

bool AppState::isBuiltIn(const std::string& id) const { return shipped.find(id) || imported.find(id); }

void AppState::saveProfiles() const {
  if (profiles.empty()) return;
  QJsonObject root;
  if (!readForUpdate(profilesPath(), root)) return;
  QJsonObject all = root.value("printers").toObject();
  QJsonArray items;
  for (const NamedProfile& p : profiles) items.append(profileToJson(p));
  all[QString::fromStdString(printerId)] = QJsonObject{{"current", profileIndex}, {"items", items}};
  root["version"] = 1;
  root["printers"] = all;
  writeObject(profilesPath(), root);
}

bool AppState::selectPrinter(const std::string& id) {
  const rs::CatalogEntry* e = catalog.find(id);
  if (!e) return false;
  if (!profiles.empty()) {  // keep the edits made to the printer being left
    profiles[static_cast<size_t>(profileIndex)].print = print;
    profiles[static_cast<size_t>(profileIndex)].resin = resin;
    saveProfiles();
  }
  const rs::CatalogEntry entry = *e;  // the catalog may be edited below
  printerId = id;
  printer = entry.printer;

  const QJsonObject mine = readObject(profilesPath()).value("printers").toObject().value(QString::fromStdString(id)).toObject();
  profiles.clear();
  for (const QJsonValue& v : mine.value("items").toArray()) profiles.push_back(profileFromJson(v.toObject(), &entry, entry.print, entry.resin));
  bool created = false;
  if (profiles.empty()) {
    NamedProfile d;
    d.name = lang::tr("Стандартный");
    d.print = entry.print;
    d.resin = entry.resin;
    applyLegacy(d.print, d.resin, id);
    profiles.push_back(d);
    profileIndex = 0;
    created = true;
  } else {
    profileIndex = std::clamp(mine.value("current").toInt(0), 0, static_cast<int>(profiles.size()) - 1);
  }
  print = profiles[static_cast<size_t>(profileIndex)].print;
  resin = profiles[static_cast<size_t>(profileIndex)].resin;
  if (created) saveProfiles();
  return true;
}

void AppState::applyProfile(int i) {
  if (profiles.empty()) return;
  i = std::clamp(i, 0, static_cast<int>(profiles.size()) - 1);
  profiles[static_cast<size_t>(profileIndex)].print = print;  // keep edits of the profile being left
  profiles[static_cast<size_t>(profileIndex)].resin = resin;
  profileIndex = i;
  print = profiles[static_cast<size_t>(i)].print;
  resin = profiles[static_cast<size_t>(i)].resin;
  saveProfiles();
}

int AppState::addProfile(const QString& name) {
  profiles[static_cast<size_t>(profileIndex)].print = print;
  profiles[static_cast<size_t>(profileIndex)].resin = resin;
  NamedProfile p = profiles[static_cast<size_t>(profileIndex)];
  p.name = name;
  profiles.push_back(p);
  profileIndex = static_cast<int>(profiles.size()) - 1;
  saveProfiles();
  return profileIndex;
}

bool AppState::removeProfile(int i) {
  if (profiles.size() < 2 || i < 0 || i >= static_cast<int>(profiles.size())) return false;
  if (i != profileIndex) {  // keep the edits of the active profile
    profiles[static_cast<size_t>(profileIndex)].print = print;
    profiles[static_cast<size_t>(profileIndex)].resin = resin;
  }
  profiles.erase(profiles.begin() + i);
  if (i < profileIndex) --profileIndex;
  profileIndex = std::clamp(profileIndex, 0, static_cast<int>(profiles.size()) - 1);
  print = profiles[static_cast<size_t>(profileIndex)].print;
  resin = profiles[static_cast<size_t>(profileIndex)].resin;
  saveProfiles();
  return true;
}

void AppState::renameProfile(int i, const QString& name) {
  if (i < 0 || i >= static_cast<int>(profiles.size()) || name.trimmed().isEmpty()) return;
  profiles[static_cast<size_t>(i)].name = name.trimmed();
  saveProfiles();
}

void AppState::resetProfile(int i) {
  const rs::CatalogEntry* e = catalog.find(printerId);
  if (!e || i < 0 || i >= static_cast<int>(profiles.size())) return;
  profiles[static_cast<size_t>(i)].print = e->print;
  profiles[static_cast<size_t>(i)].resin = e->resin;
  if (i == profileIndex) {
    print = e->print;
    resin = e->resin;
  }
  saveProfiles();
}

bool AppState::exportProfiles(const QString& path, int index, QString* err) const {
  QJsonArray arr;
  for (int i = 0; i < static_cast<int>(profiles.size()); ++i) {
    if (index >= 0 && i != index) continue;
    NamedProfile p = profiles[static_cast<size_t>(i)];
    if (i == profileIndex) {  // include unsaved edits of the active one
      p.print = print;
      p.resin = resin;
    }
    arr.append(profileToJson(p));
  }
  QJsonObject root{{"version", 1}, {"printer", QString::fromStdString(printerId)}, {"profiles", arr}};
  if (!writeObject(path, root)) {
    if (err) *err = lang::tr("Не удалось записать %1").arg(path);
    return false;
  }
  return true;
}

int AppState::importProfiles(const QString& path, QString* err) {
  QString readErr;
  const QJsonObject root = readObject(path, &readErr);
  const QJsonArray arr = root.value("profiles").toArray();
  if (arr.isEmpty()) {
    if (err) *err = readErr.isEmpty() ? lang::tr("В файле нет профилей: %1").arg(path) : readErr;
    return -1;
  }
  profiles[static_cast<size_t>(profileIndex)].print = print;
  profiles[static_cast<size_t>(profileIndex)].resin = resin;
  const rs::CatalogEntry* base = catalog.find(printerId);
  int added = 0;
  for (const QJsonValue& v : arr) {
    NamedProfile p = profileFromJson(v.toObject(), base, print, resin);
    const QString name = p.name;
    for (int n = 2; std::any_of(profiles.begin(), profiles.end(), [&](const NamedProfile& q) { return q.name == p.name; }); ++n)
      p.name = QString("%1 (%2)").arg(name).arg(n);
    profiles.push_back(p);
    ++added;
  }
  saveProfiles();
  return added;
}

void AppState::saveCurrentPrinter() {
  const rs::CatalogEntry* base = catalog.find(printerId);
  rs::CatalogEntry e;
  e.printer = printer;
  e.print = base ? base->print : print;
  e.resin = base ? base->resin : resin;
  catalog.add(e);
  writeUserPrinter(e);
}

void AppState::resetPrinter(const std::string& id) {
  const rs::CatalogEntry* stock = shipped.find(id);
  if (!stock) stock = imported.find(id);  // a machine converted from CHITUBOX: the values of its file
  if (!stock) return;
  eraseUserPrinter(id);
  catalog.add(*stock);
  if (id == printerId) printer = stock->printer;
}

std::string AppState::addPrinterFrom(const std::string& baseId, const QString& name) {
  const rs::CatalogEntry* b = catalog.find(baseId);
  if (!b) return {};
  rs::CatalogEntry e = *b;
  QString slug;
  for (const QChar c : name.toLower()) slug += (c.isLetterOrNumber() && c.unicode() < 128) ? c : QChar('-');
  slug = slug.simplified().replace(' ', '-');
  if (slug.isEmpty()) slug = "printer";
  std::string id = ("user-" + slug).toStdString();
  for (int n = 2; catalog.find(id); ++n) id = QString("user-%1-%2").arg(slug).arg(n).toStdString();
  e.printer.id = id;
  e.printer.name = name.toStdString();
  catalog.add(e);
  writeUserPrinter(e);
  addToMyPrinters(id);
  return id;
}

void AppState::addToMyPrinters(const std::string& id) {
  const QString q = QString::fromStdString(id);
  if (catalog.find(id) && !myPrinters.contains(q)) myPrinters << q;
}

bool AppState::removePrinter(const std::string& id) {
  const QString q = QString::fromStdString(id);
  if (!myPrinters.contains(q) || myPrinters.size() <= 1) return false;
  myPrinters.removeAll(q);
  if (isCustomPrinter(id)) {
    catalog.remove(id);
    eraseUserPrinter(id);
    QJsonObject root;
    if (readForUpdate(profilesPath(), root)) {
      QJsonObject all = root.value("printers").toObject();
      all.remove(q);
      root["printers"] = all;
      writeObject(profilesPath(), root);
    }
  }
  return true;
}

void AppState::load() {
  // The printer list is data: shipped files first, then the user's own (next to the program and in the
  // application data folder, same schema; an entry with a known id replaces the shipped one).
  std::string err;
  const QString dir = shippedPrintersDir();
  if (!shipped.loadDirectory(dir.toStdString(), err))
    startupError = lang::tr("Каталог принтеров: %1").arg(QString::fromStdString(err).trimmed());
  catalog = shipped;
  repairSavedFlips(shipped);
  repairSavedFlipAxis(shipped);
  // Printers converted from CHITUBOX machine files, shipped with the program; a machine type the calibrated files above
  // already have is left to them.
  {
    const QString file = chituboxMachinesPath();
    rs::Catalog all;
    std::string fileErr;
    imported = rs::Catalog();
    importSkipped = 0;
    if (QFileInfo::exists(file)) {
      if (all.loadFile(file.toStdString(), fileErr)) importSkipped = readObject(file).value("unsupported").toInt();
      else startupError += QString::fromUtf8("\n%1: %2").arg(file, QString::fromStdString(fileErr));
    }
    for (const rs::CatalogEntry& e : all.entries()) {
      const bool calibrated = std::any_of(shipped.entries().begin(), shipped.entries().end(), [&](const rs::CatalogEntry& s) {
        return sameType(s.printer.machineType, e.printer.machineType);
      });
      if (calibrated || catalog.find(e.printer.id)) continue;
      imported.add(e);
      catalog.add(e);
    }
  }
  for (const QString& d : {QCoreApplication::applicationDirPath(), dataDir()}) {
    const QString f = QDir(d).filePath("printers.json");
    std::string fileErr;
    if (QFileInfo::exists(f) && !catalog.loadFile(f.toStdString(), fileErr))
      startupError += QString::fromUtf8("\n%1: %2").arg(f, QString::fromStdString(fileErr));
  }

  QSettings s = makeSettings();
  lastDir = s.value("app/lastDir").toString();
  if (catalog.entries().empty()) {
    if (startupError.isEmpty()) startupError = lang::tr("Каталог принтеров пуст: %1").arg(dir);
    return;
  }

  myPrinters = s.value("printers/mine").toStringList();
  const std::string saved = s.value("printer/id").toString().toStdString();
  if (!selectPrinter(saved)) selectPrinter(catalog.entries().front().printer.id);

  QStringList valid;
  for (const QString& id : myPrinters)
    if (catalog.find(id.toStdString()) && !valid.contains(id)) valid << id;
  if (valid.isEmpty())
    for (const rs::CatalogEntry& e : shipped.entries()) valid << QString::fromStdString(e.printer.id);
  const QString cur = QString::fromStdString(printerId);
  if (!valid.contains(cur)) valid.prepend(cur);
  myPrinters = valid;
}

QString AppState::outputTemplate() { return makeSettings().value("output/name", kOutputTemplateDefault).toString(); }

QString AppState::outputName(const QString& model, int models, const QString& templ) const {
  const QDateTime now = QDateTime::currentDateTime();
  const QString profile = profiles.empty() ? QString() : profiles[static_cast<size_t>(profileIndex)].name;
  const std::pair<const char*, QString> fields[] = {
      {"{model}", model},     {"{printer}", QString::fromStdString(printer.name)},
      {"{profile}", profile}, {"{resin}", QString::fromStdString(resin.name)},
      {"{models}", QString::number(models)}, {"{date}", now.toString("yyyy-MM-dd")},
      {"{time}", now.toString("HH-mm")}};
  QString name = templ;
  for (const auto& [key, value] : fields) name.replace(QLatin1String(key), value);
  name = sx::sanitizeUploadName(name);
  return name.isEmpty() ? model : name;
}

QString AppState::outputDir() const {
  const QString fixed = makeSettings().value("output/dir").toString();
  if (!fixed.isEmpty()) return fixed;
  return lastDir.isEmpty() ? QDir::homePath() : lastDir;
}

void AppState::save() {
  QSettings s = makeSettings();
  s.setValue("printer/id", QString::fromStdString(printerId));
  s.setValue("printers/mine", myPrinters);
  s.setValue("app/lastDir", lastDir);
  if (!profiles.empty()) {
    profiles[static_cast<size_t>(profileIndex)].print = print;
    profiles[static_cast<size_t>(profileIndex)].resin = resin;
    saveProfiles();
  }
}
