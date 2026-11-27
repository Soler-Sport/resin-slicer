#include "rs/catalog.h"
#include "fs_path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "json.h"

namespace rs {

namespace {

void readPrint(const Json& j, PrintProfile& p) {
  p.layerHeight = j.num("layerHeight", p.layerHeight);
  p.bottomLayers = static_cast<int>(j.num("bottomLayers", p.bottomLayers));
  p.transitionLayers = static_cast<int>(j.num("transitionLayers", p.transitionLayers));
  p.transitionExclusiveEnd = j.boolean("transitionExclusiveEnd", p.transitionExclusiveEnd);
  p.exposure = j.num("exposure", p.exposure);
  p.bottomExposure = j.num("bottomExposure", p.bottomExposure);
  p.pwm = p.bottomPwm = static_cast<int>(j.num("pwm", p.pwm));
  if (const Json* lo = j.find("lightOff"); lo && lo->type == Json::Arr && lo->a.size() >= 2) {
    p.lightOffDelay = lo->a[0].n;
    p.bottomLightOffDelay = lo->a[1].n;
  }
  p.antiAlias = static_cast<int>(j.num("antiAlias", p.antiAlias));
  p.grayLevels = static_cast<int>(j.num("grayLevels", p.grayLevels));
  p.grayScale = j.boolean("grayScale", p.grayScale);
  p.grayScaleMin = static_cast<int>(j.num("grayScaleMin", p.grayScaleMin));
  p.grayScaleMax = static_cast<int>(j.num("grayScaleMax", p.grayScaleMax));
  p.contourOffset = j.num("contourOffset", p.contourOffset);
  p.footShrink = j.num("footShrink", p.footShrink);
  p.footFade = static_cast<int>(j.num("footFade", p.footFade));
  auto pair = [&](const char* key, double& a, double& b) {
    const Json* v = j.find(key);
    if (v && v->type == Json::Arr && v->a.size() >= 2) {
      a = v->a[0].n;
      b = v->a[1].n;
    }
  };
  pair("lift", p.liftHeight, p.liftSpeed);
  pair("lift2", p.liftHeight2, p.liftSpeed2);
  pair("retractSpeed", p.retractSpeed, p.retractSpeed2);
  if (const Json* w = j.find("waits"); w && w->type == Json::Arr && w->a.size() >= 3) {
    p.waitAfterCure = w->a[0].n;
    p.waitAfterLift = w->a[1].n;
    p.waitBeforeCure = w->a[2].n;
  }
  // The catalog gives one set of values; bottom layers use the same motion profile.
  p.bottomLiftHeight = p.liftHeight;
  p.bottomLiftSpeed = p.liftSpeed;
  p.bottomLiftHeight2 = p.liftHeight2;
  p.bottomLiftSpeed2 = p.liftSpeed2;
  p.bottomRetractSpeed = p.retractSpeed;
  p.bottomRetractSpeed2 = p.retractSpeed2;
  p.bottomWaitAfterCure = p.waitAfterCure;
  p.bottomWaitAfterLift = p.waitAfterLift;
  p.bottomWaitBeforeCure = p.waitBeforeCure;
}

bool readEntry(const Json& j, CatalogEntry& e, std::string& err) {
  PrinterProfile& p = e.printer;
  p.id = j.str("id", "");
  if (p.id.empty()) {
    err = "printer entry without id";
    return false;
  }
  p.name = j.str("name", p.id);
  p.machineType = j.str("machineType", p.name);
  p.vendor = j.str("vendor", "");
  p.protocol = j.str("protocol", "");
  const std::string fmt = j.str("format", "goo5.1");
  if (fmt == "goo5.1") p.format = FileFormat::Goo51;
  else if (fmt == "ctb5") p.format = FileFormat::Ctb5;
  else {
    err = "printer '" + p.id + "': unsupported format '" + fmt + "'";
    return false;
  }
  if (const Json* r = j.find("resolution"); r && r->type == Json::Arr && r->a.size() >= 2) {
    p.xres = static_cast<int>(r->a[0].n);
    p.yres = static_cast<int>(r->a[1].n);
  }
  if (const Json* s = j.find("size"); s && s->type == Json::Arr && s->a.size() >= 3) {
    p.sizeX = s->a[0].n;
    p.sizeY = s->a[1].n;
    p.sizeZ = s->a[2].n;
  }
  if (const Json* m = j.find("mirror"); m && m->type == Json::Arr && m->a.size() >= 2) {
    p.mirrorX = m->a[0].b;
    p.mirrorY = m->a[1].b;
  }
  if (const Json* fl = j.find("flip"); fl && fl->type == Json::Arr && fl->a.size() >= 2) {  // geometric flips
    p.flipImageX = fl->a[0].b;
    p.flipImageY = fl->a[1].b;
  }
  if (const Json* a = j.find("buildArea"); a && a->type == Json::Obj) {
    p.area.enabled = a->boolean("enabled", p.area.enabled);
    if (const Json* o = a->find("offsets"); o && o->type == Json::Arr && o->a.size() >= 4) {
      p.area.left = o->a[0].n;
      p.area.right = o->a[1].n;
      p.area.back = o->a[2].n;
      p.area.front = o->a[3].n;
    }
  }
  if (const Json* o = j.find("originShift"); o && o->type == Json::Arr && o->a.size() >= 2) {
    p.originShiftX = o->a[0].n;
    p.originShiftY = o->a[1].n;
  }
  if (const Json* c = j.find("ctb")) {  // container constants, defaults are the 12K values
    CtbConsts& k = p.ctb;
    if (const Json* pv = c->find("preview"); pv && pv->type == Json::Arr && pv->a.size() >= 2) {
      k.previewWidth = static_cast<int>(pv->a[0].n);
      k.previewHeight = static_cast<int>(pv->a[1].n);
    }
    k.restAfterRetract = c->num("restAfterRetract", k.restAfterRetract);
    k.restAfterRetract2 = c->num("restAfterRetract2", k.restAfterRetract2);
    k.restBeforeLift = c->num("restBeforeLift", k.restBeforeLift);
    k.antiAliasLevel = static_cast<uint32_t>(c->num("antiAliasLevel", k.antiAliasLevel));
    k.unknown8 = static_cast<uint32_t>(c->num("unknown8", k.unknown8));
    k.settingsUnknown6 = static_cast<uint32_t>(c->num("unknown6", k.settingsUnknown6));
    k.pad3to6 = static_cast<uint32_t>(c->num("pad3to6", k.pad3to6));
    k.projectorType = static_cast<uint32_t>(c->num("projectorType", k.projectorType));
  }
  p.layerOverheadSec = j.num("layerOverhead", p.layerOverheadSec);
  p.estimateIgnoresMotion = j.boolean("estimateIgnoresMotion", p.estimateIgnoresMotion);
  p.film = j.str("film", "nfep") == "acf" ? FilmType::Acf : FilmType::Nfep;
  p.filmLimitKgf = j.num("filmLimit", p.filmLimitKgf);
  p.partitions = static_cast<int>(j.num("partitions", 1));
  p.pixelBitWidth = static_cast<int>(j.num("pixelBits", 3));
  if (p.xres <= 0 || p.yres <= 0 || p.sizeX <= 0 || p.sizeY <= 0 || p.partitions < 1 || p.xres % p.partitions != 0) {
    err = "printer '" + p.id + "': invalid resolution, size or partition count";
    return false;
  }
  if (p.format == FileFormat::Goo51 && (p.pixelBitWidth < 1 || p.pixelBitWidth > 3)) {
    err = "printer '" + p.id + "': Goo v5.1 supports 1..3 bit gray";
    return false;
  }
  if (const Json* pj = j.find("print")) readPrint(*pj, e.print);
  if (const Json* rj = j.find("resin")) {
    e.resin.name = rj->str("name", e.resin.name);
    e.resin.type = rj->str("type", e.resin.type);
    e.resin.density = rj->num("density", e.resin.density);
  }
  return true;
}

}  // namespace

bool Catalog::loadText(const std::string& text, std::string& err) {
  Json root;
  if (!parseJson(text, root, err)) return false;
  const Json* arr = root.find("printers");
  if (!arr || arr->type != Json::Arr) {
    err = "catalog must contain a \"printers\" array";
    return false;
  }
  std::vector<CatalogEntry> parsed;
  for (const Json& j : arr->a) {
    CatalogEntry e;
    if (!readEntry(j, e, err)) return false;
    parsed.push_back(std::move(e));
  }
  for (CatalogEntry& e : parsed) {
    bool replaced = false;
    for (CatalogEntry& old : entries_)
      if (old.printer.id == e.printer.id) {
        old = e;
        replaced = true;
      }
    if (!replaced) entries_.push_back(std::move(e));
  }
  return true;
}

bool Catalog::loadFile(const std::string& path, std::string& err) {
  std::ifstream f(rs::fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return loadText(ss.str(), err);
}

bool Catalog::loadDirectory(const std::string& dir, std::string& err) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    err = "printer folder not found: " + dir;
    return false;
  }
  std::vector<fs::path> files;
  for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
    std::string ext = e.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (e.is_regular_file() && ext == ".json") files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  bool ok = true;
  std::string errors;
  for (const fs::path& p : files) {
    std::string fileErr;
    if (!loadFile(p.string(), fileErr)) {
      ok = false;
      errors += p.filename().string() + ": " + fileErr + "\n";
    }
  }
  if (!ok) err = errors;
  return ok;
}

void Catalog::add(const CatalogEntry& e) {
  for (CatalogEntry& old : entries_)
    if (old.printer.id == e.printer.id) {
      old = e;
      return;
    }
  entries_.push_back(e);
}

bool Catalog::remove(const std::string& id) {
  for (auto it = entries_.begin(); it != entries_.end(); ++it)
    if (it->printer.id == id) {
      entries_.erase(it);
      return true;
    }
  return false;
}

const CatalogEntry* Catalog::find(const std::string& id) const {
  for (const CatalogEntry& e : entries_)
    if (e.printer.id == id) return &e;
  return nullptr;
}

}  // namespace rs
