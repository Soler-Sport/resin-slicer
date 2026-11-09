#include "rs/chitubox_machines.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "fs_path.h"
#include "json.h"

namespace rs {

namespace {

size_t skipWs(const std::string& t, size_t i) {
  while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
  return i;
}

// From the opening quote to just past the closing one.
size_t skipString(const std::string& t, size_t i) {
  for (++i; i < t.size(); ++i) {
    if (t[i] == '\\') ++i;
    else if (t[i] == '"') return i + 1;
  }
  return t.size();
}

// Just past the value that starts at i (object, array, string or scalar).
size_t skipValue(const std::string& t, size_t i) {
  if (i >= t.size()) return i;
  if (t[i] == '"') return skipString(t, i);
  if (t[i] == '{' || t[i] == '[') {
    int depth = 0;
    while (i < t.size()) {
      const char c = t[i];
      if (c == '"') {
        i = skipString(t, i);
        continue;
      }
      if (c == '{' || c == '[') ++depth;
      if ((c == '}' || c == ']') && --depth == 0) return i + 1;
      ++i;
    }
    return i;
  }
  while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != ']' && !std::isspace(static_cast<unsigned char>(t[i]))) ++i;
  return i;
}

// The text of the value of a top-level key, found without parsing the rest: the files carry megabytes of support and
// "magic" settings that are not needed here.
bool topValue(const std::string& t, const std::string& key, std::string& out) {
  size_t i = skipWs(t, 0);
  if (i >= t.size() || t[i] != '{') return false;
  i = skipWs(t, i + 1);
  while (i < t.size() && t[i] == '"') {
    const size_t k = i;
    i = skipString(t, i);
    const std::string name = t.substr(k + 1, i - k - 2);
    i = skipWs(t, i);
    if (i >= t.size() || t[i] != ':') return false;
    i = skipWs(t, i + 1);
    const size_t v = i;
    i = skipValue(t, i);
    if (name == key) {
      out = t.substr(v, i - v);
      return true;
    }
    i = skipWs(t, i);
    if (i < t.size() && t[i] == ',') i = skipWs(t, i + 1);
  }
  return false;
}

// A setting is an object with "currentvalue", or a plain value.
const Json* field(const Json* o, const char* key) {
  if (!o || o->type != Json::Obj) return nullptr;
  const Json* v = o->find(key);
  if (v && v->type == Json::Obj)
    if (const Json* c = v->find("currentvalue")) return c;
  return v;
}
double num(const Json* o, const char* key, double def) {
  const Json* v = field(o, key);
  if (v && v->type == Json::Num) return v->n;
  if (v && v->type == Json::Bool) return v->b ? 1 : 0;
  return def;
}
bool flag(const Json* o, const char* key, bool def) {
  const Json* v = field(o, key);
  if (v && v->type == Json::Bool) return v->b;
  if (v && v->type == Json::Num) return v->n != 0;
  return def;
}
std::string text(const Json* o, const char* key) {
  const Json* v = field(o, key);
  return v && v->type == Json::Str ? v->s : std::string();
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string slug(const std::string& s) {
  std::string r;
  for (const char c : lower(s)) {
    if (std::isalnum(static_cast<unsigned char>(c))) r += c;
    else if (!r.empty() && r.back() != '-') r += '-';
  }
  while (!r.empty() && r.back() == '-') r.pop_back();
  return r.empty() ? "printer" : r;
}

// "CHITUBOX slicer(*.ctb);;CHITUBOX slicer(*.goo)" -> ctb, goo
std::vector<std::string> extensions(const std::string& s) {
  std::vector<std::string> r;
  for (size_t i = s.find("*."); i != std::string::npos; i = s.find("*.", i + 2)) {
    size_t e = i + 2;
    while (e < s.size() && std::isalnum(static_cast<unsigned char>(s[e]))) ++e;
    const std::string x = lower(s.substr(i + 2, e - i - 2));
    if (!x.empty() && std::find(r.begin(), r.end(), x) == r.end()) r.push_back(x);
  }
  return r;
}

bool hasType(const Catalog& c, const std::string& type) {
  const std::string t = lower(type);
  for (const CatalogEntry& e : c.entries())
    if (lower(e.printer.machineType) == t) return true;
  return false;
}

// One spelling per maker ("Elegoo" and "ELEGOO" are the same group): the catalog's own first, then the first seen.
std::string spelling(const std::string& vendor, const Catalog& known, const Catalog& out) {
  for (const Catalog* c : {&known, &out})
    for (const CatalogEntry& k : c->entries())
      if (lower(k.printer.vendor) == lower(vendor)) return k.printer.vendor;
  return vendor;
}

std::string utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.c_str()), s.size());
}

}  // namespace

bool readChituboxMachine(const std::string& raw, const std::string& folderVendor, CatalogEntry& out, std::string& why,
                         bool* unsupported) {
  if (unsupported) *unsupported = false;
  const std::string t = raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? raw.substr(3) : raw;
  std::string piText;
  Json pi;
  if (!topValue(t, "printerinfo", piText) || !parseJson(piText, pi, why) || pi.type != Json::Obj) {
    if (why.empty()) why = "no printerinfo";
    return false;
  }
  const std::string type = text(&pi, "machinetype");
  if (type.empty()) {
    why = "no machine type";
    return false;
  }
  // the first format the machine takes that we write
  const std::vector<std::string> exts = extensions(text(&pi, "output_slice_suffixs"));
  std::string fmt;
  for (const std::string& x : exts)
    if (x == "ctb" || x == "goo") {
      fmt = x;
      break;
    }
  if (fmt.empty()) {
    if (unsupported) *unsupported = true;
    why.clear();
    for (const std::string& x : exts) why += (why.empty() ? "" : ", ") + x;
    if (why.empty()) why = "no output format";
    return false;
  }

  CatalogEntry e;
  PrinterProfile& p = e.printer;
  p.id = "ctbx-" + slug(type);
  p.machineType = type;
  p.name = text(&pi, "machinename").empty() ? type : text(&pi, "machinename");
  // the folder names the maker reliably; the file's own field is wrong in some (ApexMaker's say "X1.cfg")
  p.vendor = folderVendor.empty() ? text(&pi, "vendor") : folderVendor;
  p.protocol.clear();
  p.xres = static_cast<int>(num(&pi, "resolutionx", 0));
  p.yres = static_cast<int>(num(&pi, "resolutiony", 0));
  p.sizeX = num(&pi, "machinewidth", 0);
  p.sizeY = num(&pi, "machinedepth", 0);
  p.sizeZ = num(&pi, "machineheight", 0);
  if (p.xres <= 0 || p.yres <= 0 || p.sizeX <= 0 || p.sizeY <= 0 || p.sizeZ <= 0) {
    why = "no resolution or size";
    return false;
  }
  // Normal 0, LCD_mirror 1, DLP_normal 2. CTB: the columns of the image run the other way on a mirrored LCD (checked
  // against CHITUBOX on the Saturn 4 Ultra 16K) and the type goes to the header; Goo carries the mirror as a header flag.
  const int projector = static_cast<int>(num(&pi, "projecttype", 1));
  p.originShiftX = p.originShiftY = 0;
  p.layerOverheadSec = 0;
  p.estimateIgnoresMotion = false;
  if (fmt == "ctb") {
    p.format = FileFormat::Ctb5;
    p.partitions = 1;
    p.pixelBitWidth = 7;
    p.ctb.projectorType = static_cast<uint32_t>(projector);
    p.mirrorX = p.mirrorY = false;
    p.flipImageX = projector == 1;
    p.flipImageY = false;
  } else {
    p.format = FileFormat::Goo51;
    p.partitions = 1;
    p.pixelBitWidth = 3;
    p.mirrorX = projector == 1;
    p.mirrorY = false;
    p.flipImageX = p.flipImageY = false;
  }
  p.area.enabled = flag(&pi, "bbuildareaoffsetenable", false);
  p.area.left = num(&pi, "buildareaoffsetleft", 0);
  p.area.right = num(&pi, "buildareaoffsetright", 0);
  p.area.back = num(&pi, "buildareaoffsettop", 0);
  p.area.front = num(&pi, "buildareaoffsetbottom", 0);

  // the default print settings: the current material profile, its current slice settings
  std::string cur, matText;
  Json curJ, mats;
  int ci = 0;
  if (topValue(t, "current_material", cur) && parseJson(cur, curJ, why) && curJ.type == Json::Num)
    ci = static_cast<int>(curJ.n);
  if (topValue(t, "material", matText) && parseJson(matText, mats, why) && mats.type == Json::Arr && !mats.a.empty()) {
    const Json& m = mats.a[static_cast<size_t>(std::clamp(ci, 0, static_cast<int>(mats.a.size()) - 1))];
    const Json* slices = m.find("slice");
    if (slices && slices->type == Json::Arr && !slices->a.empty()) {
      const int si = static_cast<int>(m.num("current_slice", 0));
      const Json& s = slices->a[static_cast<size_t>(std::clamp(si, 0, static_cast<int>(slices->a.size()) - 1))];
      const Json* pr = s.find("print");
      const Json* ad = s.find("advanced");
      const Json* rs = s.find("resin");
      PrintProfile& q = e.print;
      q.layerHeight = num(pr, "layerheight", q.layerHeight);
      q.bottomLayers = static_cast<int>(num(pr, "bottomlayercount", q.bottomLayers));
      q.transitionLayers = static_cast<int>(num(pr, "transitionlayercount", q.transitionLayers));
      q.exposure = num(pr, "normalexposuretime", q.exposure);
      q.bottomExposure = num(pr, "bottomlayerexposuretime", q.bottomExposure);
      q.lightOffDelay = num(pr, "lightofftime", q.lightOffDelay);
      q.bottomLightOffDelay = num(pr, "bottomlightofftime", q.bottomLightOffDelay);
      q.waitAfterCure = num(pr, "normalresttimebeforelift", q.waitAfterCure);
      q.waitAfterLift = num(pr, "normalresttimeafterlift", q.waitAfterLift);
      q.waitBeforeCure = num(pr, "normalresttimeafterretract", q.waitBeforeCure);
      q.bottomWaitAfterCure = num(pr, "bottomresttimebeforelift", q.bottomWaitAfterCure);
      q.bottomWaitAfterLift = num(pr, "bottomresttimeafterlift", q.bottomWaitAfterLift);
      q.bottomWaitBeforeCure = num(pr, "bottomresttimeafterretract", q.bottomWaitBeforeCure);
      q.liftHeight = num(pr, "normallayerliftheight", q.liftHeight);
      q.liftSpeed = num(pr, "normallayerliftspeed", q.liftSpeed);
      q.liftHeight2 = num(pr, "normallayerliftheight2", q.liftHeight2);
      q.liftSpeed2 = num(pr, "normallayerliftspeed2", q.liftSpeed2);
      q.bottomLiftHeight = num(pr, "bottomlayerliftheight", q.bottomLiftHeight);
      q.bottomLiftSpeed = num(pr, "bottomlayerliftspeed", q.bottomLiftSpeed);
      q.bottomLiftHeight2 = num(pr, "bottomlayerliftheight2", q.bottomLiftHeight2);
      q.bottomLiftSpeed2 = num(pr, "bottomlayerliftspeed2", q.bottomLiftSpeed2);
      q.retractSpeed = num(pr, "normallayerdropspeed", q.retractSpeed);
      q.retractSpeed2 = num(pr, "normallayerdropspeed2", q.retractSpeed2);
      q.bottomRetractSpeed = num(pr, "bottomlayerdropspeed", q.bottomRetractSpeed);
      q.bottomRetractSpeed2 = num(pr, "bottomlayerdropspeed2", q.bottomRetractSpeed2);
      q.pwm = static_cast<int>(num(ad, "normallightintensitypwm", q.pwm));
      q.bottomPwm = static_cast<int>(num(ad, "bottomlightintensitypwm", q.bottomPwm));
      q.antiAlias = flag(ad, "bantialiasing", false) ? 2 : 1;
      q.grayLevels = 0;
      const std::string resinName = text(rs, "name").empty() ? text(rs, "resintype") : text(rs, "name");
      if (!resinName.empty()) e.resin.name = resinName;
      e.resin.density = num(rs, "resindensity", e.resin.density);
    }
  }
  why.clear();
  out = e;
  return true;
}

ChituboxImport importChituboxMachines(const std::string& dir, Catalog& out, const Catalog& known) {
  namespace fs = std::filesystem;
  ChituboxImport r;
  std::error_code ec;
  const fs::path root = fsPath(dir);
  if (!fs::is_directory(root, ec)) return r;
  std::vector<fs::path> files;
  for (const fs::directory_entry& v : fs::directory_iterator(root, ec))
    if (v.is_directory(ec) && lower(utf8(v.path().filename())) != "custom printer")  // a template, not a printer
      for (const fs::directory_entry& f : fs::directory_iterator(v.path(), ec))
        if (f.is_regular_file(ec) && lower(utf8(f.path().extension())) == ".cfgx") files.push_back(f.path());
  std::sort(files.begin(), files.end());
  for (const fs::path& f : files) {
    ++r.files;
    std::ifstream in(f, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    CatalogEntry e;
    std::string why;
    bool unsupported = false;
    if (!readChituboxMachine(ss.str(), utf8(f.parent_path().filename()), e, why, &unsupported)) {
      if (unsupported) r.unsupported.push_back(utf8(f.stem()) + " (" + why + ")");
      else r.errors.push_back(utf8(f) + ": " + why);
      continue;
    }
    if (hasType(known, e.printer.machineType) || hasType(out, e.printer.machineType) || out.find(e.printer.id)) {
      ++r.known;
      continue;
    }
    e.printer.vendor = spelling(e.printer.vendor, known, out);
    out.add(e);
    ++r.added;
  }
  return r;
}

}  // namespace rs
