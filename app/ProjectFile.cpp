// Project files (.rsproj): everything on all plates, so that work can be saved and picked up later.
//
//   "RSPROJ1\n"   8 bytes
//   quint32       format version
//   QByteArray    compressed JSON: {plate, plates: [{name, items: [...]}], extra}
//   quint32       number of meshes
//   QByteArray    per mesh, compressed: quint64 vertices, quint64 triangles, then the raw numbers
//
// The items refer to meshes by number, so copies of a model share their mesh again after loading.
#include <QDataStream>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <cmath>
#include <cstring>
#include <map>

#include "Lang.h"
#include "Scene.h"

namespace {

constexpr char kMagic[8] = {'R', 'S', 'P', 'R', 'O', 'J', '1', '\n'};
constexpr quint32 kVersion = 1;

QJsonArray vec(const rs::Vec3& v) { return {v.x, v.y, v.z}; }

bool readVec(const QJsonValue& j, rs::Vec3& v) {
  const QJsonArray a = j.toArray();
  if (a.size() != 3) return false;
  const rs::Vec3 r{a[0].toDouble(), a[1].toDouble(), a[2].toDouble()};
  if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z) || std::fabs(r.x) > 1e6 ||
      std::fabs(r.y) > 1e6 || std::fabs(r.z) > 1e6)
    return false;
  v = r;
  return true;
}

// A number from the file: the default when it is missing, not finite or out of its range.
double num(const QJsonValue& v, double def, double lo, double hi) {
  const double x = v.toDouble(def);
  return std::isfinite(x) && x >= lo && x <= hi ? x : def;
}

QJsonObject sizeJson(const rs::SupportSize& s) {
  return {{"id", QString::fromStdString(s.id)},
          {"name", QString::fromStdString(s.name)},
          {"contactD", s.contactD},
          {"tipD", s.tipD},
          {"tipLength", s.tipLength},
          {"columnD", s.columnD},
          {"baseD", s.baseD},
          {"baseH", s.baseH},
          {"coneH", s.coneH},
          {"coneStart", s.coneStart},
          {"baseTipContactD", s.baseTipContactD},
          {"baseTipD", s.baseTipD},
          {"baseTipLength", s.baseTipLength},
          {"breakD", s.breakD},
          {"penetration", s.penetration}};
}

rs::SupportSize sizeFrom(const QJsonObject& j) {
  rs::SupportSize s;
  s.id = j["id"].toString().toStdString();
  s.name = j["name"].toString().toStdString();
  s.contactD = num(j["contactD"], s.contactD, 0.001, 1000);
  s.tipD = num(j["tipD"], s.tipD, 0.001, 1000);
  s.tipLength = num(j["tipLength"], s.tipLength, 0.001, 1000);
  s.columnD = num(j["columnD"], s.columnD, 0.001, 1000);
  s.baseD = num(j["baseD"], s.baseD, 0.001, 1000);
  s.baseH = num(j["baseH"], s.baseH, 0.001, 1000);
  s.coneH = num(j["coneH"], s.coneH, 0.01, 100);
  s.coneStart = num(j["coneStart"], s.coneStart, 0.05, 1);
  s.baseTipContactD = num(j["baseTipContactD"], s.baseTipContactD, 0.001, 1000);
  s.baseTipD = num(j["baseTipD"], s.baseTipD, 0.001, 1000);
  s.baseTipLength = num(j["baseTipLength"], s.baseTipLength, 0.001, 1000);
  s.breakD = num(j["breakD"], s.breakD, 0, 100);
  s.penetration = num(j["penetration"], s.penetration, 0, 10);
  return s;
}

template <size_t N>
QJsonArray counts(const std::array<int, N>& a) {
  QJsonArray r;
  for (int v : a) r.append(v);
  return r;
}

template <size_t N>
void readCounts(const QJsonValue& j, std::array<int, N>& a) {
  const QJsonArray r = j.toArray();
  for (size_t i = 0; i < N && i < static_cast<size_t>(r.size()); ++i) a[i] = r[static_cast<qsizetype>(i)].toInt();
}

QJsonArray footprintJson(const std::vector<rs::Vec2>& pts) {
  QJsonArray a;
  for (const rs::Vec2& p : pts) a.append(QJsonArray{p.x, p.y});
  return a;
}

QJsonObject supportsJson(const SupportSet& set) {
  QJsonArray list;
  for (const rs::Support& s : set.supports)
    list.append(QJsonObject{{"kind", static_cast<int>(s.kind)},
                            {"size", sizeJson(s.size)},
                            {"tip", vec(s.tip)},
                            {"tipJoin", vec(s.tipJoin)},
                            {"knee", vec(s.knee)},
                            {"base", vec(s.base)},
                            {"onModel", s.onModel},
                            {"footDir", vec(s.footDir)},
                            {"brace", s.brace},
                            {"joined", s.joined}});
  return {{"list", list},
          {"rotationDeg", vec(set.rotationDeg)},
          {"scale", vec(set.scale)},
          {"lift", set.lift},
          {"x", set.x},
          {"y", set.y},
          {"points", counts(set.report.points)},
          {"made", counts(set.report.made)},
          {"cancelled", counts(set.report.cancelled)},
          {"pillars", set.report.pillars},
          {"tilted", set.report.tilted},
          {"onModel", set.report.onModel},
          {"raft", set.raft},
          {"raftThickness", set.raftThickness},
          {"raftMargin", set.raftMargin},
          {"raftShape", set.raftShape},
          {"raftChamfer", set.raftChamfer},
          {"footprint", footprintJson(set.footprint)}};
}

std::shared_ptr<const SupportSet> supportsFrom(const QJsonObject& j) {
  auto set = std::make_shared<SupportSet>();
  for (const QJsonValue& v : j["list"].toArray()) {
    const QJsonObject o = v.toObject();
    rs::Support s;
    const int kind = o["kind"].toInt(static_cast<int>(rs::SupportKind::Overhang));
    s.kind = kind >= 1 && kind < rs::kSupportKinds ? static_cast<rs::SupportKind>(kind) : rs::SupportKind::Overhang;
    s.size = sizeFrom(o["size"].toObject());
    readVec(o["tip"], s.tip);
    readVec(o["tipJoin"], s.tipJoin);
    readVec(o["knee"], s.knee);
    readVec(o["base"], s.base);
    s.onModel = o["onModel"].toBool();
    readVec(o["footDir"], s.footDir);  // older projects have none: straight up
    s.brace = o["brace"].toBool();
    s.joined = o["joined"].toBool();  // older projects have none
    set->supports.push_back(s);
  }
  readVec(j["rotationDeg"], set->rotationDeg);
  readVec(j["scale"], set->scale);
  set->lift = num(j["lift"], 0, 0, 1000);
  set->x = num(j["x"], 0, -1e6, 1e6);
  set->y = num(j["y"], 0, -1e6, 1e6);
  readCounts(j["points"], set->report.points);
  readCounts(j["made"], set->report.made);
  readCounts(j["cancelled"], set->report.cancelled);
  set->report.pillars = j["pillars"].toInt();
  set->report.tilted = j["tilted"].toInt();
  set->report.onModel = j["onModel"].toInt();
  set->raft = j["raft"].toBool();
  set->raftThickness = num(j["raftThickness"], 1, 0.01, 100);
  set->raftMargin = num(j["raftMargin"], 3, 0, 100);
  set->raftShape = static_cast<int>(num(j["raftShape"], 0, 0, rs::kRaftShapeCount - 1));
  set->raftChamfer = num(j["raftChamfer"], 0, 0, 100);  // older projects have none
  for (const QJsonValue& v : j["footprint"].toArray()) {
    const QJsonArray p = v.toArray();
    if (p.size() == 2 && std::isfinite(p[0].toDouble()) && std::isfinite(p[1].toDouble()))
      set->footprint.push_back({p[0].toDouble(), p[1].toDouble()});
  }
  set->mesh = supportSetMesh(*set);
  return set;
}

QByteArray meshBlock(const rs::Mesh& m) {
  const quint64 nv = m.v.size(), nt = m.t.size();
  QByteArray raw;
  raw.resize(static_cast<qsizetype>(16 + nv * sizeof(rs::Vec3) + nt * sizeof(rs::Tri)));
  char* p = raw.data();
  std::memcpy(p, &nv, 8);
  std::memcpy(p + 8, &nt, 8);
  p += 16;
  if (nv) std::memcpy(p, m.v.data(), nv * sizeof(rs::Vec3));
  p += nv * sizeof(rs::Vec3);
  if (nt) std::memcpy(p, m.t.data(), nt * sizeof(rs::Tri));
  return qCompress(raw, 3);
}

bool meshFrom(const QByteArray& block, rs::Mesh& m) {
  const QByteArray raw = qUncompress(block);
  if (raw.size() < 16) return false;
  quint64 nv = 0, nt = 0;
  std::memcpy(&nv, raw.constData(), 8);
  std::memcpy(&nt, raw.constData() + 8, 8);
  const quint64 room = static_cast<quint64>(raw.size()) - 16;
  if (nv > room / sizeof(rs::Vec3) || nt > room / sizeof(rs::Tri) || nv * sizeof(rs::Vec3) + nt * sizeof(rs::Tri) != room)
    return false;
  m.v.resize(static_cast<size_t>(nv));
  m.t.resize(static_cast<size_t>(nt));
  const char* p = raw.constData() + 16;
  if (nv) std::memcpy(m.v.data(), p, nv * sizeof(rs::Vec3));
  p += nv * sizeof(rs::Vec3);
  if (nt) std::memcpy(m.t.data(), p, nt * sizeof(rs::Tri));
  for (const rs::Tri& t : m.t)
    if (t.a >= nv || t.b >= nv || t.c >= nv) return false;
  for (const rs::Vec3& v : m.v)
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
  return true;
}

void setError(QString* err, const QString& text) {
  if (err) *err = text;
}

}  // namespace

bool Scene::saveProject(const QString& path, const QJsonObject& extra, QString* err) const {
  std::map<const rs::Mesh*, int> numbers;
  std::vector<const rs::Mesh*> meshes;
  auto numberOf = [&](const std::shared_ptr<rs::Mesh>& m) {
    if (!m) return -1;
    const auto found = numbers.find(m.get());
    if (found != numbers.end()) return found->second;
    const int n = static_cast<int>(meshes.size());
    numbers[m.get()] = n;
    meshes.push_back(m.get());
    return n;
  };

  QJsonArray plates;
  for (int p = 0; p < plateCount(); ++p) {
    QJsonArray items;
    for (const ItemState& st : plateItems(p)) {
      QJsonArray holes;
      for (const rs::DrainHole& h : st.holes)
        holes.append(QJsonObject{{"center", vec(h.center)}, {"axis", vec(h.axis)}, {"radius", h.radius}, {"depth", h.depth}});
      QJsonObject item{{"name", st.name},
                       {"file", st.fileName},
                       {"mesh", numberOf(st.base)},
                       {"position", vec(st.pl.position)},
                       {"rotation", vec(st.pl.rotationDeg)},
                       {"scale", vec(st.pl.scale)},
                       {"lift", st.lift},
                       {"visible", st.visible},
                       {"selected", st.selected},
                       {"holes", holes}};
      if (st.solid) {
        item["solid"] = numberOf(st.solid);
        item["wall"] = st.wall;
      }
      if (st.supports) item["supports"] = supportsJson(*st.supports);
      items.append(item);
    }
    plates.append(QJsonObject{{"name", plateName(p)}, {"items", items}});
  }
  const QJsonObject root{{"plate", plate_}, {"plates", plates}, {"extra", extra}};

  // the old file stays whole until the new one is complete
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly)) {
    setError(err, f.errorString());
    return false;
  }
  QDataStream out(&f);
  out.setVersion(QDataStream::Qt_6_5);
  out.writeRawData(kMagic, sizeof(kMagic));
  out << kVersion;
  out << qCompress(QJsonDocument(root).toJson(QJsonDocument::Compact), 6);
  out << static_cast<quint32>(meshes.size());
  for (const rs::Mesh* m : meshes) out << meshBlock(*m);
  if (out.status() != QDataStream::Ok || !f.commit()) {
    setError(err, f.errorString());
    return false;
  }
  return true;
}

struct Scene::ProjectData {
  std::vector<Plate> plates;
  int plate = 0;
  QJsonObject extra;
};

bool Scene::loadProject(const QString& path, QJsonObject* extra, QString* err) {
  const std::shared_ptr<ProjectData> data = readProject(path, err);
  return data && applyProject(*data, extra, err);
}

std::shared_ptr<Scene::ProjectData> Scene::readProject(const QString& path, QString* err) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    setError(err, f.errorString());
    return nullptr;
  }
  const QString broken = lang::tr("project.broken");
  QDataStream in(&f);
  in.setVersion(QDataStream::Qt_6_5);
  char magic[sizeof(kMagic)];
  if (in.readRawData(magic, sizeof(magic)) != sizeof(magic) || std::memcmp(magic, kMagic, sizeof(magic)) != 0) {
    setError(err, broken);
    return nullptr;
  }
  quint32 version = 0, meshCount = 0;
  QByteArray packed;
  in >> version;
  if (version > kVersion) {
    setError(err, lang::tr("project.newerVersion"));
    return nullptr;
  }
  in >> packed >> meshCount;
  if (in.status() != QDataStream::Ok) {
    setError(err, broken);
    return nullptr;
  }
  QJsonParseError parseError{};
  const QJsonDocument doc = QJsonDocument::fromJson(qUncompress(packed), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    setError(err, broken);
    return nullptr;
  }
  std::vector<std::shared_ptr<rs::Mesh>> meshes;
  for (quint32 i = 0; i < meshCount; ++i) {
    QByteArray block;
    in >> block;
    auto m = std::make_shared<rs::Mesh>();
    if (in.status() != QDataStream::Ok || !meshFrom(block, *m)) {
      setError(err, broken);
      return nullptr;
    }
    meshes.push_back(std::move(m));
  }

  const QJsonObject root = doc.object();
  std::vector<Plate> plates;
  auto meshAt = [&](int n) -> std::shared_ptr<rs::Mesh> {
    return n >= 0 && n < static_cast<int>(meshes.size()) ? meshes[static_cast<size_t>(n)] : nullptr;
  };
  for (const QJsonValue& pv : root["plates"].toArray()) {
    const QJsonObject po = pv.toObject();
    Plate plate;
    plate.name = po["name"].toString();
    for (const QJsonValue& iv : po["items"].toArray()) {
      const QJsonObject o = iv.toObject();
      ItemState st;
      st.name = o["name"].toString();
      st.fileName = o["file"].toString();
      st.base = meshAt(o["mesh"].toInt(-1));
      if (!st.base || !readVec(o["position"], st.pl.position) || !readVec(o["rotation"], st.pl.rotationDeg) ||
          !readVec(o["scale"], st.pl.scale) || st.pl.scale.x == 0 || st.pl.scale.y == 0 || st.pl.scale.z == 0) {
        setError(err, broken);
        return nullptr;
      }
      st.lift = o["lift"].toDouble();
      if (!std::isfinite(st.lift) || st.lift < 0 || st.lift > 1000) st.lift = 0;
      st.visible = o["visible"].toBool(true);
      st.selected = o["selected"].toBool();
      st.solid = meshAt(o["solid"].toInt(-1));
      st.wall = st.solid ? num(o["wall"], 0, 0, 100) : 0;
      for (const QJsonValue& hv : o["holes"].toArray()) {
        const QJsonObject ho = hv.toObject();
        rs::DrainHole h;
        readVec(ho["center"], h.center);
        readVec(ho["axis"], h.axis);
        h.radius = num(ho["radius"], h.radius, 0.05, 100);
        h.depth = num(ho["depth"], h.depth, 0.1, 1000);
        st.holes.push_back(h);
      }
      if (!st.holes.empty()) {
        st.holeMesh = std::make_shared<rs::Mesh>();
        for (const rs::DrainHole& h : st.holes) st.holeMesh->append(rs::holeCutter(h));
      }
      if (o.contains("supports")) st.supports = supportsFrom(o["supports"].toObject());
      plate.items.push_back(std::move(st));
    }
    plates.push_back(std::move(plate));
  }
  if (plates.empty()) {
    setError(err, broken);
    return nullptr;
  }

  auto data = std::make_shared<ProjectData>();
  data->plates = std::move(plates);
  data->plate = root["plate"].toInt();
  data->extra = root["extra"].toObject();
  return data;
}

bool Scene::applyProject(const ProjectData& data, QJsonObject* extra, QString* err) {
  if (batch_ > 0) {
    setError(err, lang::tr("common.otherOperation"));
    return false;
  }
  plates_ = data.plates;
  loadPlate(data.plate >= 0 && data.plate < plateCount() ? data.plate : 0);
  undo_.clear();
  redo_.clear();
  clipboard_.clear();
  lastKey_.clear();
  if (extra) *extra = data.extra;
  notify(true, true);
  emit platesChanged();
  return true;
}

bool Scene::importProject(const ProjectData& data, const rs::PrinterProfile& printer, double gap) {
  if (batch_ > 0) return false;
  pushUndo();
  for (ModelItem& m : items_) m.selected = false;
  const int first = count();
  const size_t own = data.plate >= 0 && data.plate < static_cast<int>(data.plates.size()) ? static_cast<size_t>(data.plate) : 0;
  for (size_t p = 0; p < data.plates.size(); ++p) {
    if (p != own) {
      if (!data.plates[p].items.empty()) plates_.push_back(Plate{freePlateName(), data.plates[p].items});
      continue;
    }
    for (const ItemState& st : data.plates[p].items) {
      items_.push_back(itemOf(st));
      items_.back().selected = true;
      recompute(count() - 1);
    }
  }
  placeBeside(first, printer, gap);
  sel_ = count() > first ? count() - 1 : -1;
  notify(true, true);
  emit platesChanged();
  return true;
}

void Scene::placeBeside(int first, const rs::PrinterProfile& printer, double gap) {
  rs::Box old, add;
  bool overlap = false;
  for (int i = 0; i < count(); ++i) {
    const rs::Box& b = at(i).box;
    if (!b.valid()) continue;
    for (const rs::Vec3& v : {b.mn, b.mx}) (i < first ? old : add).add(v);
    for (int k = 0; i >= first && k < first; ++k) {
      const rs::Box& o = at(k).box;
      overlap |= o.valid() && b.mn.x < o.mx.x && b.mx.x > o.mn.x && b.mn.y < o.mx.y && b.mx.y > o.mn.y;
    }
  }
  if (!overlap) return;
  const rs::Vec3 sides[] = {{old.mx.x + gap - add.mn.x, 0, 0}, {old.mn.x - gap - add.mx.x, 0, 0},
                            {0, old.mx.y + gap - add.mn.y, 0}, {0, old.mn.y - gap - add.mx.y, 0}};
  rs::Vec3 by = sides[0];  // no room at any side: off the platform, where the window says so
  for (const rs::Vec3& d : sides)
    if (printer.fitsArea(add.mn.x + d.x, add.mn.y + d.y, add.mx.x + d.x, add.mx.y + d.y)) {
      by = d;
      break;
    }
  for (int i = first; i < count(); ++i) {
    at(i).pl.position = at(i).pl.position + by;
    recompute(i);
  }
  notify(true, false);
}
