#include "rs/catalog.h"

#include <fstream>
#include <sstream>

#include "json.h"

namespace rs {

const char* builtInCatalogJson() {
  return R"JSON({
  "printers": [
    {
      "id": "elegoo-jupiter-2",
      "name": "ELEGOO Jupiter 2",
      "machineType": "ELEGOO Jupiter 2",
      "vendor": "ELEGOO",
      "protocol": "el3d5",
      "format": "goo5.1",
      "resolution": [15120, 6230],
      "size": [302.4, 161.98, 300],
      "mirror": [true, false],
      "partitions": 2,
      "pixelBits": 3,
      "originShift": [0, 0],
      "layerOverhead": 5.46,
      "print": {
        "layerHeight": 0.05, "bottomLayers": 4, "transitionLayers": 10,
        "exposure": 3.0, "bottomExposure": 36.0,
        "lift": [4.5, 60], "lift2": [4.5, 280], "retractSpeed": [280, 60],
        "waits": [0, 1, 1], "antiAlias": 1, "pwm": 255
      },
      "resin": { "name": "Normal", "density": 1.15 }
    },
    {
      "id": "elegoo-saturn-4-ultra-16k",
      "name": "ELEGOO Saturn 4 Ultra 16K",
      "machineType": "ELEGOO Saturn 4 Ultra 16K",
      "vendor": "ELEGOO",
      "protocol": "sdcp3",
      "format": "ctb5",
      "resolution": [15120, 6230],
      "size": [211.68, 118.37, 220],
      "mirror": [false, false],
      "partitions": 1,
      "pixelBits": 7,
      "originShift": [0.5, 0.5],
      "layerOverhead": 9.93,
      "estimateIgnoresMotion": true,
      "ctb": {
        "preview": [236, 282], "restAfterRetract": 0, "restAfterRetract2": 0, "restBeforeLift": 0,
        "antiAliasLevel": 2, "unknown8": 2, "unknown6": 1166251255, "pad3to6": 0
      },
      "print": {
        "layerHeight": 0.03, "bottomLayers": 4, "transitionLayers": 12, "transitionExclusiveEnd": true,
        "exposure": 2.8, "bottomExposure": 27.0, "lightOff": [3.0, 28.0],
        "lift": [0.02, 0.05], "lift2": [0, 0], "retractSpeed": [0.05, 0],
        "waits": [0, 0, 0], "antiAlias": 2, "pwm": 255
      },
      "resin": { "name": "8K ABS", "type": "ABS", "density": 1.25 }
    },
    {
      "id": "elegoo-saturn-4-ultra",
      "name": "ELEGOO Saturn 4 Ultra 12K",
      "machineType": "ELEGOO Saturn 4 Ultra",
      "vendor": "ELEGOO",
      "protocol": "sdcp3",
      "format": "ctb5",
      "resolution": [11520, 5120],
      "size": [218.88, 122.88, 220],
      "mirror": [false, false],
      "partitions": 1,
      "pixelBits": 7,
      "originShift": [0.5, -0.5],
      "layerOverhead": 9.93,
      "estimateIgnoresMotion": true,
      "print": {
        "layerHeight": 0.03, "bottomLayers": 3, "transitionLayers": 12, "transitionExclusiveEnd": true,
        "exposure": 2.9, "bottomExposure": 29.0,
        "lift": [0.03, 0.05], "lift2": [0, 0], "retractSpeed": [0.05, 0],
        "waits": [0, 1, 0], "antiAlias": 2, "pwm": 255
      },
      "resin": { "name": "8K ABS", "type": "ABS", "density": 1.25 }
    }
  ]
})JSON";
}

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
  }
  p.layerOverheadSec = j.num("layerOverhead", p.layerOverheadSec);
  p.estimateIgnoresMotion = j.boolean("estimateIgnoresMotion", p.estimateIgnoresMotion);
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
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return loadText(ss.str(), err);
}

Catalog Catalog::builtIn() {
  Catalog c;
  std::string err;
  c.loadText(builtInCatalogJson(), err);
  return c;
}

const CatalogEntry* Catalog::find(const std::string& id) const {
  for (const CatalogEntry& e : entries_)
    if (e.printer.id == id) return &e;
  return nullptr;
}

}  // namespace rs
