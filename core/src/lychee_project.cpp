#include "rs/lychee_project.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "fs_path.h"
#include "json.h"
#include "msgpack.h"

// Layout (little endian), as found in projects saved by Lychee Slicer 7.0 and 7.1 (an Electron "asar" archive):
//   u32 4, u32 header size H, u32 H - 4, u32 length L of the table, then L bytes of JSON:
//     {"version": "3.1.0", "mangoFiles": {"<name>": {"size": n, "offset": "<decimal>", ...}, ...}}
//   the files follow at 8 + H, each at its offset
// files: preview.png, scene.bin, and one "<hash>.bin" per mesh:
//   u32 2, u32 12, u32 number of indices I, u32 number of coordinates C, u32 0,
//   I u32 vertex indices (three per triangle), C f32 coordinates (x, y, z per vertex), centred on the mesh's box
// scene.bin: MessagePack with the bytes of kSceneKey added to it, byte by byte, over and over (the key shows in the
//   statistics of the files: 36 columns, each a shifted copy of the same text). Of the scene:
//   objects.present.byId.<id>: name, isOnScene, properties.hash or, in older files, properties.lysHash (the mesh file without
//     ".bin"; with both, hash is the mesh as it is now: a text copied from another project and changed keeps the
//     lysHash of the old one), type ("file", "text", "cube", ...: all of them are stored as meshes), scale {x,y,z},
//     rotation {x,y,z} (degrees, about X, then Y, then Z), position {x, y, z}: x, y on the plate, z the height of
//     the lowest point. A mesh point p stands at R * (scale * p) + (x, y, that height - the lowest R * scale * p).
//   supports.present.byId.<id>: objectIdTip; tip, tipNormal (mesh coordinates; the tip cone runs from tip along the
//     normal turned with the model, settings.tip.length long, in mm of the plate); base: for a support on the
//     plate, x and y from the model's position, in a frame turned by rotation.z (a model turned half round has its
//     bases stored mirrored through its position); mesh coordinates when isBaseTip (a lower tip along baseNormal, settings.baseTip.length)
//     and for a brace (parentTipId set: a bar from tip to base); mini; settings.tip {pointDiameter, diameter,
//     length, breakPoint}, settings.base {diameter, length, joinLength: where a leaning column turns straight down},
//     settings.baseTip {pointDiameter, diameter, length}. The column is as thick as settings.tip.diameter.
// All of this was checked against models exported from Lychee with their supports (see README).
namespace rs {

namespace {

const char kSceneKey[] = "a8ee1146-8d03-4b69-8a67-59009a3f9ee7";
constexpr size_t kSceneKeyLength = sizeof(kSceneKey) - 1;

uint32_t u32(const std::vector<uint8_t>& d, size_t at) {
  uint32_t v;
  std::memcpy(&v, d.data() + at, 4);
  return v;
}

bool fits(const std::vector<uint8_t>& d, uint64_t off, uint64_t n) { return off <= d.size() && n <= d.size() - off; }

// One mesh file at [off, off + size).
bool readMesh(const std::vector<uint8_t>& d, uint64_t off, uint64_t size, Mesh& out, std::string& err) {
  if (size < 20 || !fits(d, off, size)) {
    err = "mesh outside the file";
    return false;
  }
  const size_t at = static_cast<size_t>(off);
  const uint32_t version = u32(d, at), stride = u32(d, at + 4), ni = u32(d, at + 8), nf = u32(d, at + 12);
  if (version != 2 || stride != 12) {
    err = "unknown Lychee mesh version " + std::to_string(version) + "/" + std::to_string(stride);
    return false;
  }
  if (ni == 0 || ni % 3 != 0 || nf == 0 || nf % 3 != 0 || 20 + (uint64_t(ni) + nf) * 4 != size) {
    err = "damaged Lychee mesh";
    return false;
  }
  const size_t nv = nf / 3;
  const uint8_t* idx = d.data() + at + 20;
  const uint8_t* pos = idx + size_t(ni) * 4;
  std::vector<Vec3> verts(nv);
  for (size_t k = 0; k < nv; ++k) {
    float c[3];
    std::memcpy(c, pos + k * 12, 12);
    for (float x : c)
      if (!std::isfinite(x) || std::fabs(x) > 1e5f) {
        err = "damaged Lychee mesh: coordinates";
        return false;
      }
    verts[k] = {c[0], c[1], c[2]};
  }
  std::vector<Vec3> soup;
  soup.reserve(ni);
  for (size_t k = 0; k < ni; ++k) {
    uint32_t i;
    std::memcpy(&i, idx + k * 4, 4);
    if (i >= nv) {
      err = "damaged Lychee mesh: vertex index";
      return false;
    }
    soup.push_back(verts[i]);
  }
  out = Mesh::fromSoup(soup);
  if (out.empty()) {
    err = "Lychee mesh without triangles";
    return false;
  }
  return true;
}

const Json* child(const Json* j, const char* key) { return j && j->type == Json::Obj ? j->find(key) : nullptr; }

bool finite(const Vec3& v, double limit = 1e6) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::fabs(v.x) < limit &&
         std::fabs(v.y) < limit && std::fabs(v.z) < limit;
}

// {x, y, z}; false when it is not three finite numbers.
bool vec(const Json* j, Vec3& out) {
  if (!j || j->type != Json::Obj) return false;
  const Json *x = j->find("x"), *y = j->find("y"), *z = j->find("z");
  if (!x || !y || !z || x->type != Json::Num || y->type != Json::Num || z->type != Json::Num) return false;
  const Vec3 v{x->n, y->n, z->n};
  if (!finite(v)) return false;
  out = v;
  return true;
}

// A size in mm from the settings: the default when it is missing or absurd.
double size(const Json* j, const char* key, double def, double lo, double hi) {
  const Json* v = child(j, key);
  return v && v->type == Json::Num && v->n >= lo && v->n <= hi ? v->n : def;
}

bool readSupport(const Json& j, LycheeSupport& s) {
  if (!vec(j.find("tip"), s.tip) || !vec(j.find("tipNormal"), s.tipNormal) || !vec(j.find("base"), s.base)) return false;
  if (!vec(j.find("baseNormal"), s.baseNormal)) s.baseNormal = {0, 0, 1};
  s.onModel = j.boolean("isBaseTip", false);
  const Json* parentTip = j.find("parentTipId");
  s.brace = parentTip && parentTip->type == Json::Str && !parentTip->s.empty();
  s.mini = j.boolean("mini", false);
  const Json* set = j.find("settings");
  const Json *tip = child(set, "tip"), *base = child(set, "base"), *baseTip = child(set, "baseTip");
  s.contactD = size(tip, "pointDiameter", s.contactD, 0.02, 20);
  s.tipD = size(tip, "diameter", s.tipD, 0.05, 20);
  s.tipLength = size(tip, "length", s.tipLength, 0.01, 100);
  s.breakD = size(tip, "breakPoint", 0, 0, 20);
  s.baseD = size(base, "diameter", s.baseD, 0.1, 200);
  s.baseH = size(base, "length", s.baseH, 0.01, 50);
  s.kneeHeight = size(base, "joinLength", s.kneeHeight, 0, 2000);
  s.baseCone = size(base, "joinCone", s.baseCone, 0.05, 10);
  s.baseTipContactD = size(baseTip, "pointDiameter", s.baseTipContactD, 0.02, 20);
  s.baseTipD = size(baseTip, "diameter", s.baseTipD, 0.05, 20);
  s.baseTipLength = size(baseTip, "length", s.baseTipLength, 0.01, 100);
  return true;
}

// The objects on the plate and their supports; false with `err` when the scene is not what the samples hold.
bool readScene(const std::vector<uint8_t>& d, uint64_t off, uint64_t n, const std::vector<std::string>& meshFiles,
               std::vector<LycheeObject>& objects, std::vector<std::string>& skipped, std::string& err) {
  if (!fits(d, off, n)) {
    err = "scene outside the file";
    return false;
  }
  std::vector<uint8_t> plain(static_cast<size_t>(n));
  for (size_t i = 0; i < plain.size(); ++i)
    plain[i] = static_cast<uint8_t>(d[static_cast<size_t>(off) + i] - static_cast<uint8_t>(kSceneKey[i % kSceneKeyLength]));
  Json scene;
  if (!parseMsgpack(plain.data(), plain.size(), scene, err)) return false;
  const Json* byId = child(child(child(&scene, "objects"), "present"), "byId");
  if (!byId || byId->type != Json::Obj) {
    err = "no objects in the scene";
    return false;
  }
  std::vector<std::string> ids;
  for (const auto& [id, o] : byId->o) {
    if (o.type != Json::Obj || !o.boolean("isOnScene", true)) continue;
    const Json* props = child(&o, "properties");
    auto file = meshFiles.end();
    for (const char* key : {"hash", "lysHash"})  // the lysHash of a changed text or cube is out of date
      if (const Json* hash = child(props, key); file == meshFiles.end() && hash && hash->type == Json::Str)
        file = std::find(meshFiles.begin(), meshFiles.end(), hash->s + ".bin");
    if (file == meshFiles.end()) {
      skipped.push_back(o.str("name", id));
      continue;
    }
    LycheeObject obj;
    obj.name = o.str("name", "");
    obj.mesh = static_cast<int>(file - meshFiles.begin());
    if (!vec(o.find("position"), obj.position) || !vec(o.find("rotation"), obj.rotationDeg) || !vec(o.find("scale"), obj.scale))
      continue;
    // a leftover shrunk to nothing (seen in the samples) is not a model of the plate
    if (std::fabs(obj.scale.x) < 1e-3 || std::fabs(obj.scale.y) < 1e-3 || std::fabs(obj.scale.z) < 1e-3) continue;
    if (const Json* h = child(&o, "hollowing"); h && h->boolean("enabled", false)) {
      obj.hollow = true;
      obj.hollowWall = size(h, "outer", 2, 0.2, 50);
    }
    if (const Json* f = child(&o, "foundation"); f && f->boolean("enabled", false)) {
      obj.foundation = true;
      obj.foundationSize = size(f, "size", 0.3, 0.05, 5);
      obj.foundationType = f->str("type", "");
      obj.foundationScale = size(f, "scale", 100, 10, 1000);
    }
    const Json* holeIds = o.find("holes");
    const Json* holeById = child(child(child(&scene, "holes"), "present"), "byId");
    if (holeIds && holeIds->type == Json::Arr && holeById && holeById->type == Json::Obj)
      for (const Json& idj : holeIds->a) {
        const Json* hj = idj.type == Json::Str ? holeById->find(idj.s) : nullptr;
        LycheeHole hole;
        if (!hj || !vec(hj->find("tip"), hole.tip) || !vec(hj->find("tipNormal"), hole.tipNormal)) continue;
        const Json* set = hj->find("settings");
        hole.diameter = size(set, "diameter", 1, 0.1, 50);
        hole.depth = size(set, "depth", 3, 0.1, 100);
        const Json* type = set ? set->find("type") : nullptr;
        hole.square = type && type->type == Json::Str && type->s == "cube";
        obj.holes.push_back(hole);
      }
    objects.push_back(std::move(obj));
    ids.push_back(id);
  }
  if (objects.empty()) {
    err = "no models in the scene";
    return false;
  }
  if (const Json* sup = child(child(child(&scene, "supports"), "present"), "byId"); sup && sup->type == Json::Obj)
    for (const auto& kv : sup->o) {
      const Json& j = kv.second;
      if (j.type != Json::Obj || !j.boolean("isVisible", true)) continue;
      const auto at = std::find(ids.begin(), ids.end(), j.str("objectIdTip", ""));
      LycheeSupport s;
      if (at == ids.end() || !readSupport(j, s)) continue;
      objects[static_cast<size_t>(at - ids.begin())].supports.push_back(s);
    }
  return true;
}

Vec3 unit(const Vec3& v, const Vec3& fallback) {
  const double l = length(v);
  return l > 1e-12 ? v * (1.0 / l) : fallback;
}

}  // namespace

bool parseLycheeProject(const std::vector<uint8_t>& d, LycheeProject& out, std::string& err) {
  out = LycheeProject{};
  if (!fits(d, 0, 16) || u32(d, 0) != 4) {
    err = "not a Lychee project";
    return false;
  }
  const uint32_t header = u32(d, 4), length = u32(d, 12);
  if (header < 8 || !fits(d, 8, header) || length > header - 8) {
    err = "damaged Lychee project: table";
    return false;
  }
  Json table;
  if (!parseJson(std::string(reinterpret_cast<const char*>(d.data() + 16), length), table, err)) {
    err = "damaged Lychee project: " + err;
    return false;
  }
  const Json* files = table.find("mangoFiles");
  if (!files) files = table.find("files");
  if (!files || files->type != Json::Obj) {
    err = "not a Lychee project";
    return false;
  }
  const uint64_t base = 8 + uint64_t(header);
  uint64_t sceneAt = 0, sceneSize = 0;
  bool haveScene = false;
  for (const auto& [name, entry] : files->o) {
    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".bin") != 0) continue;
    const Json* size = entry.find("size");
    const Json* offset = entry.find("offset");
    if (!size || size->type != Json::Num || !offset || (offset->type != Json::Str && offset->type != Json::Num)) {
      err = "damaged Lychee project: entry " + name;
      return false;
    }
    const double o = offset->type == Json::Num ? offset->n : std::strtod(offset->s.c_str(), nullptr);
    if (!(o >= 0) || !(size->n >= 0) || o > 1e15 || size->n > 1e15) {
      err = "damaged Lychee project: entry " + name;
      return false;
    }
    if (name == "scene.bin") {
      sceneAt = base + static_cast<uint64_t>(o);
      sceneSize = static_cast<uint64_t>(size->n);
      haveScene = true;
      continue;
    }
    // meshes are "<hash>.bin"; other data files (like "o1_islands.bin") are not models
    const std::string stem = name.substr(0, name.size() - 4);
    if (!std::all_of(stem.begin(), stem.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) continue;
    Mesh mesh;
    if (!readMesh(d, base + static_cast<uint64_t>(o), static_cast<uint64_t>(size->n), mesh, err)) {
      err = name + ": " + err;
      return false;
    }
    out.meshes.push_back(std::move(mesh));
    out.meshFiles.push_back(name);
  }
  if (out.meshes.empty()) {
    err = "Lychee project without models";
    return false;
  }
  if (!haveScene) out.sceneError = "no scene in the project";
  else if (!readScene(d, sceneAt, sceneSize, out.meshFiles, out.objects, out.skipped, out.sceneError)) out.objects.clear();
  return true;
}

namespace {

bool readFile(const std::string& path, std::vector<uint8_t>& data, std::string& err) {
  std::ifstream f(fsPath(path), std::ios::binary);
  if (!f) {
    err = "cannot open file: " + path;
    return false;
  }
  f.seekg(0, std::ios::end);
  const std::streamoff n = f.tellg();
  f.seekg(0, std::ios::beg);
  if (n < 0) {
    err = "cannot read file: " + path;
    return false;
  }
  data.resize(static_cast<size_t>(n));
  if (n > 0 && !f.read(reinterpret_cast<char*>(data.data()), n)) {
    err = "cannot read file: " + path;
    return false;
  }
  return true;
}

// A value of the auto-support settings: a number, or {"unit": ..., "value": number}.
double setting(const Json* j, const char* key, double def) {
  const Json* v = child(j, key);
  if (v && v->type == Json::Obj) v = v->find("value");
  return v && v->type == Json::Num && std::isfinite(v->n) ? v->n : def;
}

// One size from Lychee's settings of a support (tip, base, baseTip, mid).
SupportSize lycheeSize(const Json& set, const std::string& id, const std::string& name, std::vector<std::string>& notRound) {
  SupportSize s;
  s.id = id;
  s.name = name;
  const Json *tip = child(&set, "tip"), *base = child(&set, "base"), *baseTip = child(&set, "baseTip"), *mid = child(&set, "mid");
  s.contactD = size(tip, "pointDiameter", s.contactD, 0.02, 20);
  s.tipD = s.columnD = size(tip, "diameter", s.tipD, 0.05, 20);  // the column is as thick as the tip's wide end
  s.tipLength = size(tip, "length", s.tipLength, 0.01, 100);
  s.breakD = size(tip, "breakPoint", 0, 0, 20);
  s.penetration = size(tip, "penetration", s.penetration, 0, 5);
  s.baseD = size(base, "diameter", s.baseD, 0.1, 200);
  s.baseH = size(base, "length", s.baseH, 0.01, 50);
  s.coneH = size(base, "joinCone", s.coneH, 0.05, 10);
  s.baseTipContactD = size(baseTip, "pointDiameter", s.baseTipContactD, 0.02, 20);
  s.baseTipD = size(baseTip, "diameter", s.baseTipD, 0.05, 20);
  s.baseTipLength = size(baseTip, "length", s.baseTipLength, 0.01, 100);
  auto is = [](const Json* part, const char* type) {
    const Json* t = child(part, "type");
    return !t || t->type != Json::Str || t->s == type;
  };
  if (!is(tip, "cone") || !is(baseTip, "cone") || !is(base, "cylinder") || !is(mid, "cylinder")) notRound.push_back(name);
  return s;
}

}  // namespace

bool loadLycheeProject(const std::string& path, LycheeProject& out, std::string& err) {
  std::vector<uint8_t> data;
  return readFile(path, data, err) && parseLycheeProject(data, out, err);
}

bool loadLycheeSettings(const std::string& path, LycheeSupportSettings& out, std::string& err) {
  std::vector<uint8_t> data;
  return readFile(path, data, err) && parseLycheeSettings(data, out, err);
}

bool parseLycheeSettings(const std::vector<uint8_t>& d, LycheeSupportSettings& out, std::string& err) {
  out = {};
  std::vector<uint8_t> plain(d.size());
  for (size_t i = 0; i < d.size(); ++i)
    plain[i] = static_cast<uint8_t>(d[i] - static_cast<uint8_t>(kSceneKey[i % kSceneKeyLength]));
  Json root;
  if (!parseMsgpack(plain.data(), plain.size(), root, err) || root.type != Json::Obj) {
    err = "not a Lychee settings backup (.lyx)" + (err.empty() ? std::string() : ": " + err);
    return false;
  }
  const Json* sp = child(&root, "SUPPORT_PRESETS");
  const Json* asp = child(child(&root, "AUTO_SUPPORT_PRESET"), "settings.autosupportPresets.byId");
  if (!sp && !asp) {
    err = "no support settings in this Lychee file";
    return false;
  }
  // Light, Medium and Heavy, then the user's own sizes
  const char* builtIn[][3] = {{"settings.supports.supportLight", "spl0", "Light"},
                              {"settings.supports.supportMedium", "spl1", "Medium"},
                              {"settings.supports.supportHeavy", "spl2", "Heavy"}};
  for (const auto& b : builtIn)
    if (const Json* set = child(sp, b[0]); set && set->type == Json::Obj) out.sizes.push_back(lycheeSize(*set, b[1], b[2], out.notRound));
  if (const Json* own = child(sp, "settings.supports.supportsPresets.presets"); own && own->type == Json::Obj)
    for (const auto& [id, e] : own->o) {
      const Json* set = child(&e, "settings");
      if (set && set->type == Json::Obj) out.sizes.push_back(lycheeSize(*set, "lyx-" + id, e.str("name", id), out.notRound));
    }
  // Lychee's own sizes keep their ids (spl...), the user's get the prefix
  auto ours = [](const std::string& id) { return id.rfind("spl", 0) == 0 ? id : "lyx-" + id; };
  auto sizeId = [&](const Json* j) {
    const std::string id = j && j->type == Json::Obj ? j->str("preset", "") : std::string();
    return id.empty() ? id : ours(id);
  };
  if (const Json* fav = child(sp, "settings.supports.supportsPresets.favorites"); fav && fav->type == Json::Obj)
    for (const auto& [slot, id] : fav->o)
      if (id.type == Json::Str && !id.s.empty()) out.favorites.push_back(ours(id.s));
  if (asp && asp->type == Json::Obj)
    for (const auto& [id, e] : asp->o) {
      if (e.type != Json::Obj || !e.find("island")) continue;  // "dependencies" is not a preset
      AutoSupportPreset p;
      p.id = id;
      p.name = e.str("name", id);
      const Json *island = child(&e, "island"), *overhang = child(&e, "overhang"), *stab = child(&e, "stabilization"),
                 *misc = child(&e, "misc");
      const char* islandKeys[] = {"smallIslandSettings", "mediumIslandSettings", "largeIslandSettings"};
      p.islands = false;
      for (size_t k = 0; k < 3; ++k) {
        const Json* c = child(island, islandKeys[k]);
        p.islands |= c && c->boolean("enabled", true);
        const std::string z = sizeId(c);
        p.islandClasses[k] = {setting(c, "minArea", p.islandClasses[k].from), setting(c, "densityValue", p.islandClasses[k].spacing),
                              z.empty() ? p.islandClasses[k].size : z};
      }
      // an overhang class spaces its points between the min and max spacing: the small ones furthest apart
      const char* overKeys[] = {"smallOverhangPreset", "mediumOverhangPreset", "largeOverhangPreset"};
      for (size_t k = 0; k < 3; ++k) {
        const Json* c = child(overhang, overKeys[k]);
        const double lo = setting(c, "minSpacing", 1.8), hi = setting(c, "maxSpacing", 3.3);
        const std::string z = sizeId(c);
        p.overhangClasses[k] = {setting(c, "minSupportedVolume", p.overhangClasses[k].from), k == 0 ? hi : k == 1 ? (lo + hi) / 2 : lo,
                                z.empty() ? p.overhangClasses[k].size : z};
      }
      p.overhangs = overhang && overhang->boolean("enabled", true);
      p.ignoreOverhangUnder = setting(overhang, "ignoreOverhangUnderDegree", p.ignoreOverhangUnder);
      p.overhangMinArea = setting(overhang, "minArea", p.overhangMinArea);
      p.stabilization = stab && stab->boolean("enabled", true);
      p.stabilizationDensity = setting(stab, "densityValue", p.stabilizationDensity);
      p.stabilizationMinArea = setting(stab, "minArea", p.stabilizationMinArea);
      p.stabilizationAngle = setting(stab, "angleThreshold", p.stabilizationAngle);
      if (const std::string z = sizeId(stab); !z.empty()) p.stabilizationSize = z;
      p.searchGround = setting(misc, "searchForGround", p.searchGround);
      p.onlyOnGround = misc && misc->boolean("onlyOnGround", p.onlyOnGround);
      p.autolift = misc ? misc->boolean("autolift", p.autolift) : p.autolift;
      p.liftHeight = setting(misc, "autoliftDistanceToGround", p.liftHeight);
      out.presets.push_back(p);
    }
  return true;
}

std::vector<Support> lycheeSupports(const LycheeObject& o, const Vec3& shift) {
  const Mat3 r = Mat3::rotationXYZ(o.rotationDeg.x, o.rotationDeg.y, o.rotationDeg.z);
  auto point = [&](const Vec3& p) { return r.apply({p.x * o.scale.x, p.y * o.scale.y, p.z * o.scale.z}) + shift; };
  // a direction turns with the model; under a scale that differs along the axes it follows the surface
  auto direction = [&](const Vec3& n, const Vec3& fallback) {
    return unit(r.apply({n.x / o.scale.x, n.y / o.scale.y, n.z / o.scale.z}), fallback);
  };
  std::vector<Support> out;
  out.reserve(o.supports.size());
  for (const LycheeSupport& l : o.supports) {
    Support s;
    s.kind = l.brace ? SupportKind::Reinforcement : SupportKind::Manual;
    s.size.id = "lychee";
    s.size.name = "Lychee";
    s.size.contactD = l.contactD;
    s.size.tipD = l.tipD;
    s.size.tipLength = l.tipLength;
    s.size.columnD = l.tipD;
    s.size.baseD = l.baseD;
    s.size.baseH = l.baseH;
    s.size.coneH = l.baseCone;
    s.size.breakD = l.breakD;  // as loadLycheeSettings reads the breakPoint of a size
    s.size.coneStart = 0.5;  // fitted to exports of Lychee
    s.size.baseTipContactD = l.baseTipContactD;
    s.size.baseTipD = l.baseTipD;
    s.size.baseTipLength = l.baseTipLength;
    s.tip = point(l.tip);
    if (l.brace) {  // a bar between two supports
      s.brace = true;
      s.onModel = true;
      s.tipJoin = s.knee = s.tip;
      s.base = point(l.base);
    } else if (l.mini) {  // two cones meeting half way between two faces of the model
      s.onModel = true;
      s.base = point(l.base);
      s.tipJoin = s.knee = (s.tip + s.base) * 0.5;
      s.footDir = unit(s.tipJoin - s.base, {0, 0, 1});
      s.size.tipLength = s.size.baseTipLength = length(s.tipJoin - s.base);
    } else {
      s.tipJoin = s.tip + direction(l.tipNormal, {0, 0, -1}) * l.tipLength;
      s.knee = s.tipJoin;
      if (l.onModel) {
        s.onModel = true;
        s.base = point(l.base);
        s.footDir = direction(l.baseNormal, {0, 0, 1});
      } else {
        // the base is given on the plate, from the model's place and turned with the model about the vertical
        const Vec3 rb = Mat3::rotationZ(o.rotationDeg.z).apply({l.base.x, l.base.y, 0});
        const Vec3 b{rb.x + shift.x, rb.y + shift.y, 0};
        if (std::hypot(s.tipJoin.x - b.x, s.tipJoin.y - b.y) > 1e-3)  // leaning: down to the knee over the base
          s.knee = {b.x, b.y, std::clamp(l.kneeHeight, std::min(l.baseH, s.tipJoin.z), std::max(l.baseH, s.tipJoin.z))};
        s.base = {s.knee.x, s.knee.y, 0};
      }
    }
    if (!finite(s.tip) || !finite(s.tipJoin) || !finite(s.knee) || !finite(s.base)) continue;
    out.push_back(s);
  }
  return out;
}

}  // namespace rs
