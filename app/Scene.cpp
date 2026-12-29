#include "Scene.h"
#include "Lang.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_set>

#include "rs/job.h"
#include "rs/parallel.h"
#include "rs/boolean.h"
#include "rs/meshcut.h"
#include "rs/slicer.h"

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kUndoDepth = 64;

// Inverse of Mat3::rotationXYZ (R = Rz * Ry * Rx), angles in degrees.
rs::Vec3 eulerFromMatrix(const rs::Mat3& r) {
  const double* m = r.m;
  const double sy = std::max(-1.0, std::min(1.0, -m[6]));
  double rx, ry = std::asin(sy), rz;
  if (std::fabs(m[6]) < 0.999999) {
    rx = std::atan2(m[7], m[8]);
    rz = std::atan2(m[3], m[0]);
  } else {  // gimbal lock: fold the Z angle into X
    rz = 0;
    rx = std::atan2(-m[5], m[4]);
  }
  const double k = 180.0 / kPi;
  return {rx * k, ry * k, rz * k};
}

void countSupport(rs::SupportReport& r, const rs::Support& s, int sign);

bool sameVec(const rs::Vec3& a, const rs::Vec3& b) {
  return std::fabs(a.x - b.x) < 1e-9 && std::fabs(a.y - b.y) < 1e-9 && std::fabs(a.z - b.z) < 1e-9;
}

// The turned and scaled meshes alive now, one per mesh, turn and scale: a copy, a model undone back or a preview of
// a drag takes the one there is instead of making its own. (The GUI thread only.)
std::shared_ptr<const rs::Mesh> sharedLocal(const std::shared_ptr<rs::Mesh>& base, const rs::Vec3& rot, const rs::Vec3& scale) {
  struct Entry {
    std::weak_ptr<rs::Mesh> base;
    rs::Vec3 rot, scale;
    std::weak_ptr<const rs::Mesh> local;
  };
  static std::vector<Entry> cache;
  cache.erase(std::remove_if(cache.begin(), cache.end(), [](const Entry& e) { return e.local.expired() || e.base.expired(); }),
              cache.end());
  for (const Entry& e : cache)
    if (e.base.lock() == base && sameVec(e.rot, rot) && sameVec(e.scale, scale))
      if (auto l = e.local.lock()) return l;
  auto l = std::make_shared<const rs::Mesh>(base->placed({{0, 0, 0}, rot, scale}));
  cache.push_back({base, rot, scale, l});
  return l;
}

// Places a model: its turned and scaled mesh (shared with its copies) and bounds; the lowest point stays at `lift`.
void placeItem(ModelItem& it) {
  if (!(it.local && it.worldBase == it.base && sameVec(it.worldRot, it.pl.rotationDeg) && sameVec(it.worldScale, it.pl.scale))) {
    it.local = sharedLocal(it.base, it.pl.rotationDeg, it.pl.scale);
    it.localBox = it.local->bounds();
    it.worldMinZ = it.localBox.mn.z;
    it.worldBase = it.base;
    it.worldRot = it.pl.rotationDeg;
    it.worldScale = it.pl.scale;
    it.worldCache_.reset();  // made from the old `local`: a new mesh at the same position would not replace it
  }
  // only moved: the shared mesh stays, the bounds move with it and world() is made anew when asked for
  it.pl.position.z = it.lift - it.worldMinZ;
  const rs::Vec3 d = it.pl.position;
  it.box.mn = it.localBox.mn + d;
  it.box.mx = it.localBox.mx + d;
  // supports made for another orientation or size no longer fit; at another height they follow the model
  if (const SupportSet* s = it.supports.get()) {
    if (!sameVec(s->rotationDeg, it.pl.rotationDeg) || !sameVec(s->scale, it.pl.scale)) {
      // turned or scaled: the supports go with it (columns made anew straight down, braces between the same columns)
      rs::Placement was{{s->x, s->y, 0}, s->rotationDeg, s->scale};
      was.position.z = s->lift - it.base->placed({{0, 0, 0}, s->rotationDeg, s->scale}).bounds().mn.z;
      auto set = std::make_shared<SupportSet>(*s);
      set->unlifted.reset();
      for (const rs::Support& w : s->supports) countSupport(set->report, w, -1);
      const rs::Placement now = it.pl;
      set->supports = rs::carrySupports(it.world(), s->supports, [&](const rs::Vec3& p) {
        return rs::placePoint(now, rs::unplacePoint(was, p));
      });
      for (const rs::Support& w : set->supports) countSupport(set->report, w, +1);
      set->rotationDeg = it.pl.rotationDeg;
      set->scale = it.pl.scale;
      set->x = it.pl.position.x;
      set->y = it.pl.position.y;
      set->lift = it.lift;
      if (set->raft && set->raftShape == static_cast<int>(rs::RaftShape::Hull)) {  // the outline of the model turned too
        std::vector<rs::Vec2> pts;
        pts.reserve(it.world().v.size());
        for (const rs::Vec3& v : it.world().v) pts.push_back({v.x, v.y});
        set->footprint = rs::convexHull(std::move(pts));
      }
      if (set->raft && it.lift < set->raftThickness - 1e-9) set->raft = false;
      if (set->supports.empty() && !set->raft) {
        it.supports.reset();
      } else {
        set->mesh = supportSetMesh(*set);
        it.supports = std::move(set);
      }
    } else if (std::fabs(s->lift - it.lift) > 1e-9) {
      const std::shared_ptr<const SupportSet> from = s->unlifted ? s->unlifted : it.supports;
      if (std::fabs(from->lift - it.lift) <= 1e-9) {
        it.supports = from;  // back at the height it was made for (a move sideways is the shift of the set)
        return;
      }
      auto set = std::make_shared<SupportSet>(*from);
      set->unlifted = from;
      const rs::Vec3 sh{it.pl.position.x - from->x, it.pl.position.y - from->y, 0};  // into the coordinates of now
      std::vector<rs::Support> world = from->supports;
      for (rs::Support& w : world)
        for (rs::Vec3* v : {&w.tip, &w.tipJoin, &w.knee, &w.base}) *v = *v + sh;
      for (const rs::Support& w : from->supports) countSupport(set->report, w, -1);
      set->supports = rs::liftSupports(it.world(), world, it.lift - from->lift);
      for (const rs::Support& w : set->supports) countSupport(set->report, w, +1);
      for (rs::Vec2& f : set->footprint) f = {f.x + sh.x, f.y + sh.y};
      set->x = it.pl.position.x;
      set->y = it.pl.position.y;
      set->lift = it.lift;
      if (set->raft && it.lift < set->raftThickness - 1e-9) set->raft = false;  // the model would sink into it
      set->mesh = supportSetMesh(*set);
      it.supports = std::move(set);
    }
  }
}

}  // namespace

std::uint64_t newModelId() {
  static std::atomic<std::uint64_t> next{1};
  return next++;
}

Scene::ItemState Scene::stateOf(const ModelItem& m) {
  ItemState s;
  s.id = m.id;
  s.name = m.name;
  s.fileName = m.fileName;
  s.base = m.base;
  s.pl = m.pl;
  s.lift = m.lift;
  s.visible = m.visible;
  s.selected = m.selected;
  s.supports = m.supports;
  s.solid = m.solid;
  s.wall = m.wall;
  s.holes = m.holes;
  s.holeMesh = m.holeMesh;
  return s;
}

ModelItem Scene::itemOf(const ItemState& s) {
  ModelItem m;
  if (s.id) m.id = s.id;
  m.name = s.name;
  m.fileName = s.fileName;
  m.base = s.base;
  m.pl = s.pl;
  m.lift = s.lift;
  m.visible = s.visible;
  m.selected = s.selected;
  m.supports = s.supports;
  m.solid = s.solid;
  m.wall = s.wall;
  m.holes = s.holes;
  m.holeMesh = s.holeMesh;
  return m;
}

Scene::Snapshot Scene::capture() const {
  Snapshot s;
  s.plates = plates_;
  s.plates[static_cast<size_t>(plate_)].items = plateItems(plate_);
  s.plate = plate_;
  s.primary = sel_;
  return s;
}

void Scene::restore(const Snapshot& s) {
  const bool platesDiffer = s.plates.size() != plates_.size() || s.plate != plate_;
  plates_ = s.plates;
  loadPlate(s.plate);
  sel_ = s.primary;
  fixPrimary();
  notify(true, true);
  if (platesDiffer) emit platesChanged();
}

// --- plates

std::vector<Scene::ItemState> Scene::plateItems(int p) const {
  if (p != plate_) return plates_[static_cast<size_t>(p)].items;
  std::vector<ItemState> r;
  for (const ModelItem& m : items_) r.push_back(stateOf(m));
  return r;
}

void Scene::stashCurrent() { plates_[static_cast<size_t>(plate_)].items = plateItems(plate_); }

void Scene::loadPlate(int p) {
  plate_ = p;
  std::vector<ItemState>& stored = plates_[static_cast<size_t>(p)].items;
  items_.clear();
  for (const ItemState& st : stored) items_.push_back(itemOf(st));
  stored.clear();
  for (int i = 0; i < count(); ++i) recompute(i);
  sel_ = -1;
  fixPrimary();
}

QString Scene::plateName(int p) const {
  return p >= 0 && p < plateCount() ? plates_[static_cast<size_t>(p)].name : QString();
}

int Scene::plateModelCount(int p) const {
  if (p < 0 || p >= plateCount()) return 0;
  return p == plate_ ? count() : static_cast<int>(plates_[static_cast<size_t>(p)].items.size());
}

void Scene::setCurrentPlate(int p) {
  if (p < 0 || p >= plateCount() || p == plate_ || batch_ > 0) return;
  stashCurrent();
  loadPlate(p);
  lastKey_.clear();
  notify(true, true);
  emit platesChanged();
}

QString Scene::freePlateName() const {
  for (int n = 1;; ++n) {
    const QString name = lang::tr("plate.name").arg(n);
    if (std::none_of(plates_.begin(), plates_.end(), [&](const Plate& pl) { return pl.name == name; })) return name;
  }
}

int Scene::addPlate() {
  if (batch_ > 0) return plate_;
  pushUndo();
  stashCurrent();
  plates_.push_back(Plate{freePlateName(), {}});
  loadPlate(plateCount() - 1);
  notify(true, true);
  emit platesChanged();
  return plate_;
}

void Scene::removePlate(int p) {
  if (p < 0 || p >= plateCount() || batch_ > 0) return;
  if (plateCount() == 1) {
    clear();
    return;
  }
  pushUndo();
  if (p == plate_) {
    plates_.erase(plates_.begin() + p);
    loadPlate(std::min(p, plateCount() - 1));
  } else {
    plates_.erase(plates_.begin() + p);
    if (p < plate_) --plate_;
  }
  notify(true, true);
  emit platesChanged();
}

void Scene::clearAll() {
  if ((plateCount() == 1 && items_.empty()) || batch_ > 0) return;
  pushUndo();
  plates_.assign(1, Plate{lang::tr("plate.first"), {}});
  items_.clear();
  plate_ = 0;
  sel_ = -1;
  notify(true, true);
  emit platesChanged();
}

std::vector<Scene::PlacedModel> Scene::plateModels(int p) const {
  std::vector<PlacedModel> r;
  if (p < 0 || p >= plateCount()) return r;
  for (const ItemState& st : plateItems(p)) {
    const SupportSet* sup = st.supports.get();
    r.push_back({st.base, st.pl, st.visible, sup ? sup->viewMesh() : nullptr,
                 sup ? rs::Vec3{st.pl.position.x - sup->x, st.pl.position.y - sup->y, 0} : rs::Vec3{}, st.holeMesh,
                 sup ? sup->viewRaftFrom() : 0});
  }
  return r;
}

void Scene::moveSelectedToPlate(int p, double dx, double dy) {
  if (p < 0 || p >= plateCount() || p == plate_ || selectedCount() == 0 || batch_ > 0) return;
  pushUndo();
  std::vector<ItemState>& target = plates_[static_cast<size_t>(p)].items;
  for (const ModelItem& m : items_)
    if (m.selected) {
      ItemState s = stateOf(m);
      s.selected = false;
      s.pl.position.x += dx;
      s.pl.position.y += dy;
      target.push_back(std::move(s));
    }
  items_.erase(std::remove_if(items_.begin(), items_.end(), [](const ModelItem& m) { return m.selected; }), items_.end());
  sel_ = -1;
  notify(true, true);
  emit platesChanged();
}

rs::Mesh Scene::plateWorld(int p) const {
  if (p == plate_) return combinedWorld();
  rs::Mesh all;
  if (p < 0 || p >= plateCount()) return all;
  for (const ItemState& st : plates_[static_cast<size_t>(p)].items)
    if (st.visible) {
      ModelItem m = itemOf(st);
      placeItem(m);
      appendPlaced(all, m);
      if (m.supports && m.supports->mesh) {
        rs::Mesh sup = *m.supports->mesh;
        sup.translate(supportShift(m));
        all.append(sup);
      }
    }
  return all;
}

QStringList Scene::plateModelNames(int p, bool fileNames) const {
  QStringList r;
  if (p < 0 || p >= plateCount()) return r;
  for (const ItemState& st : plateItems(p))
    if (st.visible) r << (fileNames ? st.fileName : st.name);
  return r;
}

void Scene::notify(bool content, bool selection) {
  if (batch_ > 0) {
    pendingContent_ |= content;
    pendingSelection_ |= selection;
    return;
  }
  if (content) emit changed();
  if (selection) emit selectionChanged();
}

void Scene::beginBatch() {
  if (batch_ == 0) pushUndo();
  ++batch_;
}

void Scene::endBatch() {
  if (batch_ == 0) return;
  if (--batch_ > 0) return;
  const bool c = pendingContent_, s = pendingSelection_;
  pendingContent_ = pendingSelection_ = false;
  notify(c, s);
}

void Scene::pushUndo(const QString& coalesceKey) {
  if (batch_ > 0) return;
  if (!coalesceKey.isEmpty() && coalesceKey == lastKey_ && keyTimer_.isValid() && keyTimer_.elapsed() < 900) {
    keyTimer_.restart();
    return;
  }
  undo_.push_back(capture());
  if (undo_.size() > kUndoDepth) undo_.erase(undo_.begin());
  redo_.clear();
  // Meshes the scene no longer uses (a model before a repair, a removed model) are what the history costs: each counts
  // once, from the newest step back; the steps older than the one that goes over the budget are dropped.
  std::unordered_set<const rs::Mesh*> seen;
  size_t bytes = 0;
  const auto tally = [&](const Snapshot& snap, bool live) {
    for (const Plate& pl : snap.plates)
      for (const ItemState& st : pl.items)
        for (const rs::Mesh* m : {st.base.get(), st.solid.get(), st.holeMesh.get(), st.supports ? st.supports->mesh.get() : nullptr})
          if (m && seen.insert(m).second && !live) bytes += m->v.size() * sizeof(rs::Vec3) + m->t.size() * sizeof(rs::Tri);
  };
  tally(undo_.back(), true);  // the scene as it is now
  for (size_t k = undo_.size() - 1; k-- > 0;) {
    tally(undo_[k], false);
    if (bytes > undoMeshBytes_) {
      undo_.erase(undo_.begin(), undo_.begin() + static_cast<std::ptrdiff_t>(k));
      break;
    }
  }
  lastKey_ = coalesceKey;
  keyTimer_.restart();
}

bool Scene::undo() {
  if (undo_.empty()) return false;
  redo_.push_back(capture());
  const Snapshot s = std::move(undo_.back());
  undo_.pop_back();
  lastKey_.clear();
  restore(s);
  return true;
}

bool Scene::redo() {
  if (redo_.empty()) return false;
  undo_.push_back(capture());
  const Snapshot s = std::move(redo_.back());
  redo_.pop_back();
  lastKey_.clear();
  restore(s);
  return true;
}

// --- selection

std::vector<int> Scene::selection() const {
  std::vector<int> r;
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].selected) r.push_back(i);
  return r;
}

int Scene::selectedCount() const {
  int n = 0;
  for (const ModelItem& m : items_) n += m.selected ? 1 : 0;
  return n;
}

void Scene::fixPrimary() {
  if (sel_ >= 0 && sel_ < count() && items_[static_cast<size_t>(sel_)].selected) return;
  sel_ = -1;
  for (int i = count() - 1; i >= 0; --i)
    if (items_[static_cast<size_t>(i)].selected) {
      sel_ = i;
      break;
    }
}

void Scene::setSelection(const std::vector<int>& rows) {
  std::vector<char> want(items_.size(), 0);
  int primary = -1;
  for (int r : rows)
    if (r >= 0 && r < count()) {
      want[static_cast<size_t>(r)] = 1;
      primary = r;
    }
  bool diff = primary != sel_ && primary >= 0;
  for (size_t i = 0; i < items_.size(); ++i)
    if ((items_[i].selected ? 1 : 0) != want[i]) diff = true;
  if (!diff) return;
  for (size_t i = 0; i < items_.size(); ++i) items_[i].selected = want[i] != 0;
  if (primary >= 0) sel_ = primary;
  fixPrimary();
  notify(false, true);
}

void Scene::select(int i) {
  if (i < 0 || i >= count()) setSelection({});
  else setSelection({i});
}

void Scene::toggleSelect(int i) {
  if (i < 0 || i >= count()) return;
  ModelItem& m = items_[static_cast<size_t>(i)];
  m.selected = !m.selected;
  if (m.selected) sel_ = i;
  fixPrimary();
  notify(false, true);
}

void Scene::selectAll() {
  std::vector<int> all;
  for (int i = 0; i < count(); ++i) all.push_back(i);
  setSelection(all);
}

rs::Box Scene::selectionBox() const {
  rs::Box b;
  for (const ModelItem& m : items_)
    if (m.selected && m.visible) b.add(m.box);
  return b;
}

// --- content

void Scene::recompute(int i) { placeItem(items_[static_cast<size_t>(i)]); }

void appendPlaced(rs::Mesh& to, const ModelItem& m) {
  if (!m.local) return;
  if (m.worldCache_ && sameVec(m.worldCachePos_, m.pl.position)) return to.append(*m.worldCache_);
  const size_t v0 = to.v.size();
  to.append(*m.local);
  for (size_t k = v0; k < to.v.size(); ++k) to.v[k] = to.v[k] + m.pl.position;
}

std::vector<rs::SliceJobInput::Shape> sliceShapes(const Scene& scene) {
  std::vector<rs::SliceJobInput::Shape> shapes;
  std::vector<const ModelItem*> firsts;  // of each shape: the copy the others are compared with
  for (int i = 0; i < scene.count(); ++i) {
    const ModelItem& m = scene.at(i);
    if (!m.visible || !m.local) continue;
    const rs::Vec2 at{m.pl.position.x, m.pl.position.y};
    size_t g = 0;
    while (g < firsts.size() && !sameCopy(*firsts[g], m)) ++g;
    if (g == firsts.size()) {
      firsts.push_back(&m);
      rs::SliceJobInput::Shape s;
      s.mesh = *m.local;
      s.mesh.translate({0, 0, m.pl.position.z});
      rs::Mesh sup = scene.supportWorld(i);  // where the supports stand, taken back to the model's XY origin
      sup.translate({-at.x, -at.y, 0});
      s.mesh.append(sup);
      shapes.push_back(std::move(s));
    }
    shapes[g].offsets.push_back(at);
  }
  return shapes;
}

bool sameCopy(const ModelItem& a, const ModelItem& b) {
  return a.local == b.local && std::fabs(a.pl.position.z - b.pl.position.z) < 1e-9 && a.supports == b.supports;
}

namespace {

// The layer areas of a model alone, kept for as long as its shared mesh lives: adding a support then slices the
// supports only, not a model of millions of triangles again. (Worker threads: under the lock.)
std::vector<float> modelAreas(const std::shared_ptr<const rs::Mesh>& model, double z, double h, const std::atomic<bool>* cancel) {
  struct Entry {
    std::weak_ptr<const rs::Mesh> model;
    double z, h;
    std::vector<float> areas;
  };
  static std::mutex lock;
  static std::vector<Entry> cache;
  {
    std::lock_guard<std::mutex> g(lock);
    cache.erase(std::remove_if(cache.begin(), cache.end(), [](const Entry& e) { return e.model.expired(); }), cache.end());
    for (const Entry& e : cache)
      if (e.model.lock() == model && e.z == z && e.h == h) return e.areas;
  }
  rs::Mesh m = *model;
  m.translate({0, 0, z});
  std::vector<float> a = rs::layerAreas(m, h, cancel);
  if (a.empty()) return a;
  std::lock_guard<std::mutex> g(lock);
  cache.push_back({model, z, h, a});
  return a;
}

}  // namespace

std::vector<LoadGroup> loadGroups(const Scene& scene, const std::function<bool(const ModelItem&)>& take) {
  std::vector<LoadGroup> groups;
  std::vector<const ModelItem*> firsts;  // of each group
  for (int i = 0; i < scene.count(); ++i) {
    const ModelItem& it = scene.at(i);
    if (!it.visible || !take(it) || !it.local) continue;
    size_t g = 0;
    while (g < groups.size() && !sameCopy(*firsts[g], it)) ++g;
    if (g < groups.size()) {
      ++groups[g].count;
      continue;
    }
    firsts.push_back(&it);
    groups.push_back({it.local, it.pl.position.z, it.supports ? it.supports->mesh : nullptr, 1});
  }
  return groups;
}

// shortcut: models standing in one another count twice there, as overlapping shells do
std::vector<float> groupAreas(const std::vector<LoadGroup>& groups, double h, const std::atomic<bool>* cancel) {
  std::vector<float> areas;
  for (const LoadGroup& g : groups)
    for (const std::vector<float>& a : {modelAreas(g.model, g.z, h, cancel), g.supports ? modelAreas(g.supports, 0, h, cancel) : std::vector<float>{}}) {
      if (cancel && *cancel) return {};
      if (a.size() > areas.size()) areas.resize(a.size(), 0.f);
      for (size_t k = 0; k < a.size(); ++k) areas[k] += a[k] * static_cast<float>(g.count);
    }
  return areas;
}

rs::Mesh placedCopy(const ModelItem& m) {
  rs::Mesh w;
  appendPlaced(w, m);
  return w;
}

QStringList uniqueFileStems(const QStringList& names) {
  static const QString kBad = QStringLiteral("\\/:*?\"<>|");
  QStringList out;
  QSet<QString> used;
  for (QString n : names) {
    for (QChar& c : n)
      if (c < QChar(' ') || kBad.contains(c)) c = '_';
    while (n.endsWith('.') || n.endsWith(' ')) n.chop(1);  // Windows drops them from file names
    n = n.trimmed();
    if (n.isEmpty()) n = QStringLiteral("model");
    QString s = n;
    for (int k = 2; used.contains(s.toLower()); ++k) s = n + QStringLiteral("_%1").arg(k);
    used.insert(s.toLower());
    out << s;
  }
  return out;
}

const rs::Mesh& ModelItem::world() const {
  static const rs::Mesh kNone;
  if (!local) return kNone;
  if (!worldCache_ || !sameVec(worldCachePos_, pl.position)) {
    auto w = std::make_shared<rs::Mesh>(*local);
    w->translate(pl.position);
    worldCache_ = std::move(w);
    worldCachePos_ = pl.position;
  }
  return *worldCache_;
}

int Scene::add(const QString& name, rs::Mesh mesh, const QString& fileName) {
  pushUndo();
  const rs::Box b = mesh.bounds();
  mesh.translate({-b.center().x, -b.center().y, -b.mn.z});
  ModelItem it;
  it.name = name;
  it.fileName = fileName.isEmpty() ? name : fileName;
  it.base = std::make_shared<rs::Mesh>(std::move(mesh));
  for (ModelItem& o : items_) o.selected = false;
  it.selected = true;
  items_.push_back(std::move(it));
  const int idx = count() - 1;
  recompute(idx);
  sel_ = idx;
  notify(true, true);
  return idx;
}

int Scene::duplicate(int i) {
  if (i < 0 || i >= count()) return -1;
  pushUndo();
  ModelItem copy = items_[static_cast<size_t>(i)];
  copy.id = newModelId();
  copy.name += lang::tr("common.copySuffix");
  copy.pl.position.x += copy.box.size().x + 5.0;
  for (ModelItem& o : items_) o.selected = false;
  copy.selected = true;
  items_.push_back(std::move(copy));
  const int idx = count() - 1;
  recompute(idx);
  sel_ = idx;
  notify(true, true);
  return idx;
}

namespace {
// A piece cut from a model: it keeps its place on the plate (the mesh is already in world coordinates).
// Moves a piece along +x until it no longer overlaps `other` seen from above; true when it moved.
bool shiftAside(ModelItem& it, const rs::Box& other) {
  const rs::Box& b = it.box;
  if (!(other.mn.x < b.mx.x && b.mn.x < other.mx.x && other.mn.y < b.mx.y && b.mn.y < other.mx.y)) return false;
  it.pl.position.x += other.mx.x + 5.0 - b.mn.x;
  return true;
}

void placeLikeWorld(ModelItem& it, const rs::Mesh& world) {
  const rs::Box b = world.bounds();
  it.pl.position.x = b.center().x;
  it.pl.position.y = b.center().y;
}
}  // namespace

int Scene::cutModel(int i, const rs::Vec3& point, const rs::Vec3& normal, CutKeep keep, QString* why) {
  if (i < 0 || i >= count()) return 0;
  return applyCut(i, rs::cutMesh(items_[static_cast<size_t>(i)].world(), point, normal), keep, why);
}

int Scene::applyCut(int i, rs::CutResult r, CutKeep keep, QString* why) {
  if (i < 0 || i >= count()) return 0;
  const ModelItem src = items_[static_cast<size_t>(i)];
  if (r.above.empty() || r.below.empty()) {
    if (why) *why = lang::tr("cut.missesModel");
    return 0;
  }
  struct Piece {
    rs::Mesh mesh;
    QString suffix;
  };
  std::vector<Piece> pieces;
  if (keep != CutKeep::Below) pieces.push_back({std::move(r.above), lang::tr("cut.topSuffix")});
  if (keep != CutKeep::Above) pieces.push_back({std::move(r.below), lang::tr("cut.bottomSuffix")});

  beginBatch();
  std::vector<int> made;
  rs::Box first;
  for (Piece& p : pieces) {
    const rs::Mesh world = p.mesh;
    const int idx = add(src.name + p.suffix, std::move(p.mesh), src.fileName);
    ModelItem& it = items_[static_cast<size_t>(idx)];
    it.visible = src.visible;
    placeLikeWorld(it, world);
    recompute(idx);
    if (made.empty()) first = it.box;
    else if (shiftAside(it, first)) recompute(idx);  // the second part: out of the way of the first
    made.push_back(idx);
  }
  remove(i);
  std::vector<int> rows;
  for (int m : made) rows.push_back(m - 1);  // the original stood before them
  setSelection(rows);
  endBatch();
  return static_cast<int>(made.size());
}

bool Scene::replaceByBoolean(const std::vector<int>& rows, int primary, rs::BoolOp op, rs::Mesh acc) {
  std::vector<int> others;
  for (int r : rows)
    if (r != primary && r >= 0 && r < count() && std::find(others.begin(), others.end(), r) == others.end()) others.push_back(r);
  if (primary < 0 || primary >= count() || others.empty()) return false;
  const QString name = items_[static_cast<size_t>(primary)].name;
  const QString file = items_[static_cast<size_t>(primary)].fileName;
  const QString suffix = op == rs::BoolOp::Union        ? lang::tr("boolean.unionSuffix")
                         : op == rs::BoolOp::Difference ? lang::tr("boolean.subtractSuffix")
                                                        : lang::tr("boolean.intersectSuffix");
  const rs::Mesh world = acc;
  std::vector<int> gone = others;
  gone.push_back(primary);
  std::sort(gone.begin(), gone.end());
  beginBatch();
  const int idx = add(name + suffix, std::move(acc), file);
  placeLikeWorld(items_[static_cast<size_t>(idx)], world);
  recompute(idx);
  for (auto it = gone.rbegin(); it != gone.rend(); ++it) items_.erase(items_.begin() + *it);
  setSelection({idx - static_cast<int>(gone.size())});
  endBatch();
  return true;
}

int Scene::splitModel(int i) {
  if (i < 0 || i >= count()) return 0;
  const ModelItem src = items_[static_cast<size_t>(i)];
  std::vector<rs::Mesh> parts = rs::splitShells(src.world());
  if (parts.size() < 2) return parts.empty() ? 0 : 1;
  beginBatch();
  std::vector<int> made;
  int n = 0;
  for (rs::Mesh& m : parts) {
    const rs::Mesh world = m;
    const int idx = add(src.name + lang::tr("model.partSuffix").arg(++n), std::move(m), src.fileName);
    items_[static_cast<size_t>(idx)].visible = src.visible;
    placeLikeWorld(items_[static_cast<size_t>(idx)], world);
    recompute(idx);
    ModelItem& it = items_[static_cast<size_t>(idx)];
    for (int prev : made)  // parts stacked above each other would sit inside one another on the plate
      if (shiftAside(it, items_[static_cast<size_t>(prev + 1)].box)) recompute(idx);
    made.push_back(idx - 1);
  }
  remove(i);
  setSelection(made);
  endBatch();
  return n;
}

void Scene::duplicateSelected() {
  const std::vector<int> rows = selection();
  if (rows.empty()) return;
  beginBatch();
  std::vector<ModelItem> copies;
  // the whole selection moves over by its own width: by each model's width, the copy of one landed on the next
  const double step = selectionBox().size().x + 5.0;
  for (int r : rows) {
    ModelItem c = items_[static_cast<size_t>(r)];
    c.id = newModelId();
    c.name += lang::tr("common.copySuffix");
    c.pl.position.x += step;
    copies.push_back(std::move(c));
  }
  for (ModelItem& o : items_) o.selected = false;
  for (ModelItem& c : copies) {
    c.selected = true;
    items_.push_back(std::move(c));
    recompute(count() - 1);
  }
  sel_ = count() - 1;
  notify(true, true);
  endBatch();
}

void Scene::remove(int i) {
  if (i < 0 || i >= count()) return;
  pushUndo();
  items_.erase(items_.begin() + i);
  if (count() > 0) {
    for (ModelItem& o : items_) o.selected = false;
    sel_ = std::min(i, count() - 1);
    items_[static_cast<size_t>(sel_)].selected = true;
  } else {
    sel_ = -1;
  }
  notify(true, true);
}

void Scene::removeSelected() {
  const std::vector<int> rows = selection();
  if (rows.empty()) return;
  pushUndo();
  for (auto it = rows.rbegin(); it != rows.rend(); ++it) items_.erase(items_.begin() + *it);
  sel_ = -1;
  notify(true, true);
}

void Scene::clear() {
  if (items_.empty()) return;
  pushUndo();
  items_.clear();
  sel_ = -1;
  notify(true, true);
}

int Scene::rowOf(std::uint64_t id) const {
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].id == id) return i;
  return -1;
}

void Scene::copySelection() {
  clipboard_.clear();
  pasteCount_ = 0;
  for (const ModelItem& m : items_)
    if (m.selected) {
      ItemState s = stateOf(m);
      s.selected = false;
      clipboard_.push_back(std::move(s));
    }
}

int Scene::paste() {
  if (clipboard_.empty()) return 0;
  beginBatch();
  ++pasteCount_;
  for (ModelItem& o : items_) o.selected = false;
  for (const ItemState& s : clipboard_) {
    ModelItem m = itemOf(s);
    m.id = newModelId();
    m.pl.position.x += 15.0 * pasteCount_;
    m.pl.position.y += 15.0 * pasteCount_;
    m.selected = true;
    items_.push_back(std::move(m));
    recompute(count() - 1);
  }
  sel_ = count() - 1;
  notify(true, true);
  endBatch();
  return static_cast<int>(clipboard_.size());
}

std::vector<rs::Vec3> Scene::copyArrayOffsets(int nx, int ny, double gapX, double gapY, int sum) const {
  std::vector<rs::Vec3> out;
  const std::vector<int> rows = selection();
  if (rows.empty() || nx < 1 || ny < 1 || sum < 1) return out;
  rs::Box b;
  for (int r : rows) b.add(items_[static_cast<size_t>(r)].box);
  const double stepX = b.size().x + gapX, stepY = b.size().y + gapY;
  for (int iy = 0; iy < ny && static_cast<int>(out.size()) < sum; ++iy)
    for (int ix = 0; ix < nx && static_cast<int>(out.size()) < sum; ++ix)
      if (ix != 0 || iy != 0) out.push_back({ix * stepX, iy * stepY, 0});
  return out;
}

int Scene::copyArray(int nx, int ny, double gapX, double gapY, int sum) {
  const std::vector<int> rows = selection();
  const std::vector<rs::Vec3> offsets = copyArrayOffsets(nx, ny, gapX, gapY, sum);
  if (offsets.empty()) return 0;
  const int made = static_cast<int>(offsets.size());
  std::vector<ModelItem> copies;
  for (const rs::Vec3& o : offsets)
    for (int r : rows) {
      ModelItem c = itemOf(stateOf(items_[static_cast<size_t>(r)]));  // shares the mesh, no world copy
      c.id = newModelId();
      c.pl.position.x += o.x;
      c.pl.position.y += o.y;
      copies.push_back(std::move(c));
    }

  beginBatch();
  const int first = count();
  for (ModelItem& c : copies) {
    c.selected = true;
    items_.push_back(std::move(c));
    recompute(count() - 1);
  }
  sel_ = count() - 1;
  (void)first;
  notify(true, true);
  endBatch();
  return made;
}

namespace {

// Grid that fits `size` cells of the given footprint into the usable platform area.
void fillGrid(const rs::Vec3& size, double platX, double platY, double gap, double margin, int& nx, int& ny) {
  const double w = platX - 2 * margin, h = platY - 2 * margin;
  nx = size.x > 0 ? static_cast<int>(std::floor((w + gap) / (size.x + gap))) : 0;
  ny = size.y > 0 ? static_cast<int>(std::floor((h + gap) / (size.y + gap))) : 0;
}

}  // namespace

// Fewer copies than the cols x rows grid holds: the largest whole rectangle of it within `maxCopies` (the original is
// one of the models), not a part-filled last row; of equal ones the widest, as the rows fill along X.
static void fillShape(int maxCopies, int& cols, int& rows) {
  if (maxCopies >= cols * rows - 1) return;  // all of the grid (and no `maxCopies + 1` past the top of int)
  const int allowed = std::max(0, maxCopies) + 1;
  int best = 0, bc = 1, br = 1;
  for (int c = 1; c <= cols; ++c) {
    const int r = std::min(rows, allowed / c);
    if (r >= 1 && c * r >= best) {
      best = c * r;
      bc = c;
      br = r;
    }
  }
  cols = bc;
  rows = br;
}

int Scene::fillCount(double platformX, double platformY, double gap, double margin, int maxCopies) const {
  const rs::Box b = selectionBox();
  if (!b.valid()) return 0;
  int nx = 0, ny = 0;
  fillGrid(b.size(), platformX, platformY, gap, margin, nx, ny);
  if (nx < 1 || ny < 1) return 0;
  fillShape(maxCopies, nx, ny);
  return nx * ny - 1;
}

std::vector<rs::Vec3> Scene::fillOffsets(double platformX, double platformY, double gap, double margin, double cx,
                                         double cy, int maxCopies) const {
  const rs::Box b = selectionBox();
  if (!b.valid()) return {};
  int cols = 0, rows = 0;
  fillGrid(b.size(), platformX, platformY, gap, margin, cols, rows);
  if (cols < 1 || rows < 1) return {};
  fillShape(maxCopies, cols, rows);
  std::vector<rs::Vec3> out{{0, 0, 0}};  // the original's cell: fillPlatform moves it too
  const std::vector<rs::Vec3> more = copyArrayOffsets(cols, rows, gap, gap, cols * rows - 1);
  out.insert(out.end(), more.begin(), more.end());
  const rs::Vec3 far = out.back();  // the cell furthest along X and Y: the set spans b plus it
  const rs::Vec3 shift{cx - (b.center().x + far.x / 2), cy - (b.center().y + far.y / 2), 0};
  for (rs::Vec3& o : out) o = o + shift;
  return out;
}

int Scene::fillPlatform(double platformX, double platformY, double gap, double margin, double cx, double cy,
                        int maxCopies) {
  const rs::Box b = selectionBox();
  if (!b.valid()) return 0;
  int nx = 0, ny = 0;
  fillGrid(b.size(), platformX, platformY, gap, margin, nx, ny);
  if (nx < 1 || ny < 1) return 0;
  int cols = nx, rows = ny;
  fillShape(maxCopies, cols, rows);
  const int copies = cols * rows - 1;
  beginBatch();
  const int made = copies > 0 ? copyArray(cols, rows, gap, gap, copies) : 0;
  const rs::Box all = selectionBox();  // originals and copies are selected
  if (all.valid()) translateSelected({cx - all.center().x, cy - all.center().y, 0});
  endBatch();
  return made;
}

void Scene::touch(int i) {
  if (i < 0 || i >= count()) return;
  recompute(i);
  notify(true, false);
}

void Scene::setSelectedVisible(bool on) {
  bool any = false;
  for (const ModelItem& m : items_) any |= m.selected && m.visible != on;
  if (!any) return;
  pushUndo();
  for (ModelItem& m : items_)
    if (m.selected) m.visible = on;
  notify(true, false);
}

void Scene::showAll() {
  bool any = false;
  for (const ModelItem& m : items_) any |= !m.visible;
  if (!any) return;
  pushUndo();
  for (ModelItem& m : items_) m.visible = true;
  notify(true, false);
}

void Scene::mirrorSelected() {
  if (selectedCount() == 0) return;
  pushUndo();
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].selected) {
      items_[static_cast<size_t>(i)].pl.scale.x = -items_[static_cast<size_t>(i)].pl.scale.x;
      recompute(i);
    }
  notify(true, false);
}

void Scene::dropSelectedToPlatform() {
  if (selectedCount() == 0) return;
  pushUndo();
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].selected) {
      items_[static_cast<size_t>(i)].lift = 0;
      recompute(i);
    }
  notify(true, false);
}

// --- transformations

void Scene::translateItem(ModelItem& m, const rs::Vec3& d) {
  m.pl.position.x += d.x;
  m.pl.position.y += d.y;
  m.lift = std::max(0.0, m.lift + d.z);
  placeItem(m);
}

void Scene::rotateItem(ModelItem& m, const rs::Mat3& r, const rs::Vec3& anchor) {
  const rs::Mat3 old = rs::Mat3::rotationXYZ(m.pl.rotationDeg.x, m.pl.rotationDeg.y, m.pl.rotationDeg.z);
  m.pl.rotationDeg = eulerFromMatrix(r * old);
  const rs::Vec3 p = r.apply(m.pl.position - anchor) + anchor;
  m.pl.position.x = p.x;
  m.pl.position.y = p.y;
  placeItem(m);
}

void Scene::scaleItem(ModelItem& m, const rs::Vec3& f, const rs::Vec3& pivot) {
  m.pl.scale = {m.pl.scale.x * f.x, m.pl.scale.y * f.y, m.pl.scale.z * f.z};
  m.pl.position.x = pivot.x + f.x * (m.pl.position.x - pivot.x);
  m.pl.position.y = pivot.y + f.y * (m.pl.position.y - pivot.y);
  m.lift = std::max(0.0, pivot.z + f.z * (m.lift - pivot.z));
  placeItem(m);
}

void Scene::translateSelected(const rs::Vec3& d) {
  pushUndo();
  for (ModelItem& m : items_)
    if (m.selected) translateItem(m, d);
  notify(true, false);
}

void Scene::rotateSelected(const rs::Mat3& r, const rs::Vec3& anchor) {
  pushUndo();
  for (ModelItem& m : items_)
    if (m.selected) rotateItem(m, r, anchor);
  notify(true, false);
}

void Scene::scaleSelected(const rs::Vec3& f, const rs::Vec3& pivot) {
  pushUndo();
  for (ModelItem& m : items_)
    if (m.selected) scaleItem(m, f, pivot);
  notify(true, false);
}

namespace {

constexpr double kOverlapCell = 0.5;  // mm

// Marks the cells of the grid that the triangles of `m` cover seen from above (half a cell of margin), and the cells of
// their corners, so that thin parts are not lost between the cell centres.
void markSilhouette(const rs::Mesh& m, double x0, double y0, int cols, int h, std::vector<uint8_t>& grid) {
  auto cellX = [&](double x) { return static_cast<int>(std::floor((x - x0) / kOverlapCell)); };
  auto cellY = [&](double y) { return static_cast<int>(std::floor((y - y0) / kOverlapCell)); };
  // big meshes in parallel, each worker in a grid of its own (merged below): the guard is made when a drag starts,
  // and a plate of millions of triangles held the model still for seconds
  const int workers = static_cast<int>(std::min<size_t>(static_cast<size_t>(rs::maxThreads()), m.t.size() / 20000 + 1));
  std::vector<std::vector<uint8_t>> parts(static_cast<size_t>(workers - 1), std::vector<uint8_t>(grid.size(), 0));
  rs::runWorkers(workers, [&](int w) {
  std::vector<uint8_t>& out = w ? parts[static_cast<size_t>(w - 1)] : grid;
  auto mark = [&](int x, int y) {
    if (x >= 0 && y >= 0 && x < cols && y < h) out[static_cast<size_t>(y) * cols + x] = 1;
  };
  for (size_t i = m.t.size() * w / workers, end = m.t.size() * (w + 1) / workers; i < end; ++i) {
    const rs::Tri& t = m.t[i];
    const rs::Vec3* v[3] = {&m.v[t.a], &m.v[t.b], &m.v[t.c]};
    for (const rs::Vec3* p : v) mark(cellX(p->x), cellY(p->y));
    const double area = (v[1]->x - v[0]->x) * (v[2]->y - v[0]->y) - (v[2]->x - v[0]->x) * (v[1]->y - v[0]->y);
    if (std::fabs(area) < 1e-9) continue;  // a wall: its corners are marked, the faces above and below cover the rest
    const double sign = area > 0 ? 1 : -1;
    const int cx0 = cellX(std::min({v[0]->x, v[1]->x, v[2]->x})), cx1 = cellX(std::max({v[0]->x, v[1]->x, v[2]->x}));
    const int cy0 = cellY(std::min({v[0]->y, v[1]->y, v[2]->y})), cy1 = cellY(std::max({v[0]->y, v[1]->y, v[2]->y}));
    for (int y = std::max(cy0, 0); y <= std::min(cy1, h - 1); ++y)
      for (int x = std::max(cx0, 0); x <= std::min(cx1, cols - 1); ++x) {
        const double px = x0 + (x + 0.5) * kOverlapCell, py = y0 + (y + 0.5) * kOverlapCell;
        bool in = true;
        for (int e = 0; e < 3 && in; ++e) {
          const rs::Vec3 &a = *v[e], &b = *v[(e + 1) % 3];
          const double ex = b.x - a.x, ey = b.y - a.y, len = std::hypot(ex, ey);
          in = len > 0 && sign * (ex * (py - a.y) - ey * (px - a.x)) / len >= -kOverlapCell / 2;
        }
        if (in) mark(x, y);
      }
  }
  });
  for (const std::vector<uint8_t>& part : parts)
    for (size_t k = 0; k < grid.size(); ++k) grid[k] |= part[k];
}

}  // namespace

bool OverlapGuard::hits(double dx, double dy) const {
  if (others_.empty()) return false;
  for (const rs::Vec2& c : moving_) {
    const int x = static_cast<int>(std::floor((c.x + dx - x0_) / kOverlapCell));
    const int y = static_cast<int>(std::floor((c.y + dy - y0_) / kOverlapCell));
    if (x >= 0 && y >= 0 && x < w_ && y < h_ && others_[static_cast<size_t>(y) * w_ + x]) return true;
  }
  return false;
}

OverlapGuard Scene::overlapGuard() const {
  OverlapGuard g;
  rs::Box still, moving;
  std::vector<rs::Mesh> stillMeshes, movingMeshes;
  for (int i = 0; i < count(); ++i) {
    const ModelItem& m = items_[static_cast<size_t>(i)];
    if (!m.visible) continue;
    rs::Mesh sup = supportWorld(i);
    rs::Box box = m.box;
    box.add(sup.bounds());
    (m.selected ? moving : still).add(box);
    (m.selected ? movingMeshes : stillMeshes).push_back(std::move(sup));
  }
  if (!still.valid() || !moving.valid()) return g;
  auto gridOf = [](const rs::Box& b, double& x0, double& y0, int& w, int& h) {
    x0 = b.mn.x - kOverlapCell;
    y0 = b.mn.y - kOverlapCell;
    w = static_cast<int>((b.mx.x - x0) / kOverlapCell) + 2;
    h = static_cast<int>((b.mx.y - y0) / kOverlapCell) + 2;
  };
  gridOf(still, g.x0_, g.y0_, g.w_, g.h_);
  g.others_.assign(static_cast<size_t>(g.w_) * g.h_, 0);
  double mx0, my0;
  int mw, mh;
  gridOf(moving, mx0, my0, mw, mh);
  std::vector<uint8_t> sel(static_cast<size_t>(mw) * mh, 0);
  size_t a = 0, b = 0;
  for (int i = 0; i < count(); ++i) {
    const ModelItem& m = items_[static_cast<size_t>(i)];
    if (!m.visible) continue;
    if (m.selected) {
      markSilhouette(*m.local, mx0 - m.pl.position.x, my0 - m.pl.position.y, mw, mh, sel);  // in its own coordinates
      markSilhouette(movingMeshes[a++], mx0, my0, mw, mh, sel);
    } else {
      markSilhouette(*m.local, g.x0_ - m.pl.position.x, g.y0_ - m.pl.position.y, g.w_, g.h_, g.others_);
      markSilhouette(stillMeshes[b++], g.x0_, g.y0_, g.w_, g.h_, g.others_);
    }
  }
  for (int y = 0; y < mh; ++y)
    for (int x = 0; x < mw; ++x)
      if (sel[static_cast<size_t>(y) * mw + x])
        g.moving_.push_back({mx0 + (x + 0.5) * kOverlapCell, my0 + (y + 0.5) * kOverlapCell});
  return g;
}

rs::Mesh Scene::combinedWorld(bool selectedOnly) const {
  rs::Mesh all;
  size_t nv = 0, nt = 0;  // room for the whole plate at once: growing copied millions of triangles over and over
  for (const ModelItem& m : items_)
    if (m.visible && (!selectedOnly || m.selected))
      for (const rs::Mesh* part : {static_cast<const rs::Mesh*>(m.local.get()), m.supports ? static_cast<const rs::Mesh*>(m.supports->mesh.get()) : nullptr})
        if (part) nv += part->v.size(), nt += part->t.size();
  all.v.reserve(nv);
  all.t.reserve(nt);
  for (int i = 0; i < count(); ++i)
    if (const ModelItem& m = items_[static_cast<size_t>(i)]; m.visible && (!selectedOnly || m.selected)) {
      appendPlaced(all, items_[static_cast<size_t>(i)]);
      all.append(supportWorld(i));
    }
  return all;
}

void Scene::setSupports(int i, std::shared_ptr<const SupportSet> s) {
  if (i < 0 || i >= count()) return;
  items_[static_cast<size_t>(i)].supports = std::move(s);
  notify(true, false);
}

int Scene::clearSupports(const std::vector<int>& rows) {
  int n = 0;
  for (int i : rows)
    if (i >= 0 && i < count() && items_[static_cast<size_t>(i)].supports) ++n;
  if (n == 0) return 0;
  pushUndo();
  for (int i : rows)
    if (i >= 0 && i < count()) items_[static_cast<size_t>(i)].supports.reset();
  notify(true, false);
  return n;
}

namespace {

// How a finished support stands, for the counters of the report.
void countSupport(rs::SupportReport& r, const rs::Support& s, int sign) {
  r.made[static_cast<size_t>(s.kind)] += sign;
  r.points[static_cast<size_t>(s.kind)] += sign;
  if (s.brace) return;  // a bar between supports is not one more support standing somewhere
  if (s.onModel) r.onModel += sign;
  else if (rs::length(s.knee - s.tipJoin) > 1e-9) r.tilted += sign;
  else r.pillars += sign;
}

}  // namespace

std::vector<rs::Vec3> Scene::mirrorImages(int i, const rs::Vec3& p, bool acrossX, bool acrossY) const {
  if (i < 0 || i >= count() || !(acrossX || acrossY)) return {};
  const ModelItem& m = at(i);
  static std::weak_ptr<rs::Mesh> lastMesh;  // the ghost asks at every move of the mouse
  static rs::Vec3 middle;
  if (lastMesh.lock() != m.base) {
    lastMesh = m.base;
    middle = m.base->bounds().center();
  }
  // the axes of the model as they stand in the world
  const rs::Mat3 r = rs::Mat3::rotationXYZ(m.pl.rotationDeg.x, m.pl.rotationDeg.y, m.pl.rotationDeg.z);
  const rs::Vec3 axes[3] = {r.apply({1, 0, 0}), r.apply({0, 1, 0}), r.apply({0, 0, 1})};
  int ax = 0, ay = -1;
  for (int k = 1; k < 3; ++k)
    if (std::fabs(axes[k].x) > std::fabs(axes[ax].x) + 1e-9) ax = k;
  for (int k = 0; k < 3; ++k)
    if (k != ax && (ay < 0 || std::fabs(axes[k].y) > std::fabs(axes[ay].y) + 1e-9)) ay = k;
  const auto across = [&](const rs::Vec3& at, int k) {
    rs::Vec3 q = rs::unplacePoint(m.pl, at);
    double& c = k == 0 ? q.x : k == 1 ? q.y : q.z;
    c = 2 * (k == 0 ? middle.x : k == 1 ? middle.y : middle.z) - c;
    return rs::placePoint(m.pl, q);
  };
  std::vector<rs::Vec3> out;
  if (acrossX) out.push_back(across(p, ax));
  if (acrossY) out.push_back(across(p, ay));
  if (acrossX && acrossY) out.push_back(across(out[0], ay));
  return out;
}

void Scene::addSupport(int i, const rs::Support& s) {
  if (i < 0 || i >= count()) return;
  pushUndo();
  ModelItem& m = items_[static_cast<size_t>(i)];
  auto set = m.supports ? std::make_shared<SupportSet>(*m.supports) : std::make_shared<SupportSet>();
  set->unlifted.reset();
  if (!m.supports) {
    set->rotationDeg = m.pl.rotationDeg;
    set->scale = m.pl.scale;
    set->lift = m.lift;
    set->x = m.pl.position.x;
    set->y = m.pl.position.y;
  }
  // the set keeps the coordinates of the moment it was started
  const rs::Vec3 back = rs::Vec3{} - supportShift(m);
  rs::Support local = s;
  for (rs::Vec3* p : {&local.tip, &local.tipJoin, &local.knee, &local.base}) *p = *p + back;
  set->supports.push_back(local);
  countSupport(set->report, local, +1);
  set->mesh = supportSetMesh(*set);
  m.supports = std::move(set);
  notify(true, false);
}

MeasureEnd Scene::anchorEnd(int model, const rs::Vec3& world) const {
  MeasureEnd e;
  if (model >= 0 && model < count()) {
    const ModelItem& m = items_[static_cast<size_t>(model)];
    e.model = model;
    e.base = m.base;
    e.p = rs::unplacePoint(m.pl, world);
  } else {
    e.p = world;
  }
  return e;
}

bool Scene::endPosition(const MeasureEnd& e, rs::Vec3& world) const {
  if (e.model < 0) {
    world = e.p;
    return true;
  }
  if (e.model >= count() || items_[static_cast<size_t>(e.model)].base != e.base) return false;
  world = rs::placePoint(items_[static_cast<size_t>(e.model)].pl, e.p);
  return true;
}

std::vector<rs::Support> Scene::supportsWorld(int i) const {
  std::vector<rs::Support> out;
  if (i < 0 || i >= count() || !items_[static_cast<size_t>(i)].supports) return out;
  const ModelItem& m = items_[static_cast<size_t>(i)];
  const rs::Vec3 sh = supportShift(m);
  for (rs::Support s : m.supports->supports) {
    for (rs::Vec3* p : {&s.tip, &s.tipJoin, &s.knee, &s.base}) *p = *p + sh;
    out.push_back(s);
  }
  return out;
}

std::shared_ptr<rs::Mesh> SupportSet::viewMesh() const {
  if (!view_ || viewOf_.lock() != mesh || viewMade_ != view) {
    view_ = supportSetMesh(*this, rs::kSupportViewSegments, view, &viewRaftFrom_);
    viewOf_ = mesh;
    viewMade_ = view;
  }
  return view_;
}

size_t SupportSet::viewRaftFrom() const {
  const std::shared_ptr<rs::Mesh> m = viewMesh();
  return m ? std::min(viewRaftFrom_, m->t.size()) : 0;
}

unsigned supportViewParts(int view) {
  constexpr unsigned kParts[] = {rs::kPartSolid, rs::kPartSolid, rs::kPartTips | rs::kPartBases, rs::kPartTips,
                                 rs::kPartTips | rs::kPartMiddles, rs::kPartContacts, rs::kPartLines};  // by SupportView
  return view >= 0 && view < static_cast<int>(std::size(kParts)) ? kParts[view] : rs::kPartSolid;
}

std::shared_ptr<rs::Mesh> supportSetMesh(const SupportSet& s, int segments, int view, size_t* raftFrom) {
  auto m = std::make_shared<rs::Mesh>(rs::supportMesh(s.supports, segments, supportViewParts(view)));
  if (raftFrom) *raftFrom = m->t.size();
  if (s.raft && view == SupportSet::ViewAll)
    m->append(rs::makeRaft(s.supports, s.footprint,
                           {s.raftThickness, s.raftMargin, static_cast<rs::RaftShape>(s.raftShape), s.raftChamfer}));
  return m;
}

int Scene::addBraces(const std::vector<int>& rows, const rs::BraceOptions& o, const std::vector<std::pair<int, int>>& picked) {
  int made = 0;
  beginBatch();
  for (int i : rows) {
    if (i < 0 || i >= count() || !items_[static_cast<size_t>(i)].supports) continue;
    std::vector<rs::Support> keep, old;
    rs::BraceOptions mine = o;
    const std::vector<rs::Support> all = supportsWorld(i);
    for (size_t k = 0; k < all.size(); ++k) {
      if (all[k].brace) {
        if (!picked.empty()) old.push_back(all[k]);  // with supports picked only the bars between them are made anew
        continue;
      }
      if (std::find(picked.begin(), picked.end(), std::make_pair(i, static_cast<int>(k))) != picked.end())
        mine.only.push_back(keep.size());
      keep.push_back(all[k]);
    }
    if (!picked.empty() && mine.only.size() < 2) continue;  // nothing to join on this model
    std::vector<rs::Support> bars = rs::makeBraces(items_[static_cast<size_t>(i)].world(), keep, mine);
    made += static_cast<int>(bars.size());
    auto onPicked = [&](const rs::Vec3& p) {
      for (size_t k : mine.only)
        if (std::hypot(p.x - keep[k].knee.x, p.y - keep[k].knee.y) < 1e-3) return true;
      return false;
    };
    for (const rs::Support& b : old)
      if (!onPicked(b.tip) || !onPicked(b.base)) bars.push_back(b);
    keep.insert(keep.end(), bars.begin(), bars.end());
    setSupportList(i, keep);
  }
  endBatch();
  return made;
}

int Scene::removeBraces(const std::vector<int>& rows, const std::vector<std::pair<int, int>>& picked) {
  int removed = 0;
  beginBatch();
  for (int i : rows) {
    if (i < 0 || i >= count() || !items_[static_cast<size_t>(i)].supports) continue;
    std::vector<rs::Support> keep;
    const std::vector<rs::Support> all = supportsWorld(i);
    std::vector<rs::Vec2> columns;  // where the picked supports stand
    for (const auto& [m, k] : picked)
      if (m == i && k >= 0 && k < static_cast<int>(all.size()))
        columns.push_back({all[static_cast<size_t>(k)].knee.x, all[static_cast<size_t>(k)].knee.y});
    auto onPicked = [&](const rs::Vec3& p) {
      for (const rs::Vec2& c : columns)
        if (std::hypot(p.x - c.x, p.y - c.y) < 1e-3) return true;
      return false;
    };
    for (const rs::Support& s : all)
      if (!s.brace || (!picked.empty() && !onPicked(s.tip) && !onPicked(s.base))) keep.push_back(s);
    if (keep.size() == all.size()) continue;
    removed += static_cast<int>(all.size() - keep.size());
    setSupportList(i, keep);
  }
  endBatch();
  return removed;
}

bool Scene::setRaft(int i, bool on, double thickness, double margin, QString* why, rs::RaftShape shape, double chamfer) {
  if (i < 0 || i >= count()) return false;
  ModelItem& m = items_[static_cast<size_t>(i)];
  if (!on) {
    if (!m.supports || !m.supports->raft) return true;
  } else {
    if (!m.supports) {
      if (why) *why = lang::tr("support.raft.noSupports");
      return false;
    }
    if (m.lift < thickness - 1e-9) {
      if (why) *why = lang::tr("support.raft.modelTooLow").arg(thickness);
      return false;
    }
  }
  auto set = std::make_shared<SupportSet>(*m.supports);
  set->unlifted.reset();
  set->raft = on;
  set->footprint.clear();
  if (on) {
    set->raftThickness = thickness;
    set->raftMargin = margin;
    set->raftShape = static_cast<int>(shape);
    set->raftChamfer = chamfer;
    std::vector<rs::Vec2> pts;
    pts.reserve(m.world().v.size());
    for (const rs::Vec3& v : m.world().v) pts.push_back({v.x, v.y});
    const rs::Vec3 shift = supportShift(m);  // from the coordinates of now to those of the set
    if (shape == rs::RaftShape::Hull)  // the other shapes follow the bases alone
      for (const rs::Vec2& p : rs::convexHull(std::move(pts))) set->footprint.push_back({p.x - shift.x, p.y - shift.y});
    if (rs::makeRaft(set->supports, set->footprint, {thickness, margin, shape, chamfer}).empty()) {
      if (why) *why = lang::tr("support.raft.noBases");
      return false;
    }
  }
  pushUndo();
  set->mesh = supportSetMesh(*set);
  m.supports = std::move(set);
  notify(true, false);
  return true;
}

void Scene::setSupportList(int i, const std::vector<rs::Support>& world) {
  if (i < 0 || i >= count()) return;
  ModelItem& m = items_[static_cast<size_t>(i)];
  if (!m.supports && world.empty()) return;
  pushUndo();
  if (world.empty() && !m.supports->raft) {
    m.supports.reset();
    notify(true, false);
    return;
  }
  auto set = m.supports ? std::make_shared<SupportSet>(*m.supports) : std::make_shared<SupportSet>();
  set->unlifted.reset();
  if (!m.supports) {
    set->rotationDeg = m.pl.rotationDeg;
    set->scale = m.pl.scale;
    set->lift = m.lift;
    set->x = m.pl.position.x;
    set->y = m.pl.position.y;
  }
  for (const rs::Support& s : set->supports) countSupport(set->report, s, -1);
  const rs::Vec3 back = rs::Vec3{} - supportShift(m);
  set->supports.clear();
  for (rs::Support s : world) {
    for (rs::Vec3* p : {&s.tip, &s.tipJoin, &s.knee, &s.base}) *p = *p + back;
    countSupport(set->report, s, +1);
    set->supports.push_back(s);
  }
  set->mesh = supportSetMesh(*set);
  m.supports = std::move(set);
  notify(true, false);
}

rs::Vec3 Scene::supportShift(const ModelItem& m) {
  if (!m.supports) return {};
  return {m.pl.position.x - m.supports->x, m.pl.position.y - m.supports->y, 0};
}

rs::Mesh Scene::supportWorld(int i) const {
  const ModelItem& m = items_[static_cast<size_t>(i)];
  if (!m.supports || !m.supports->mesh) return {};
  rs::Mesh sup = *m.supports->mesh;
  sup.translate(supportShift(m));
  return sup;
}

// --- the solid itself

void Scene::setBase(int i, std::shared_ptr<rs::Mesh> base, std::shared_ptr<rs::Mesh> solid, double wall) {
  if (i < 0 || i >= count() || !base) return;
  ModelItem& m = items_[static_cast<size_t>(i)];
  m.base = std::move(base);
  m.solid = std::move(solid);
  m.wall = m.solid ? wall : 0;
  recompute(i);
  notify(true, false);
}

int Scene::replaceMesh(int i, rs::Mesh mesh, const QString& name, const QString& fileName, double reach) {
  if (i < 0 || i >= count() || mesh.empty()) return -1;
  std::vector<rs::Support> list = supportsWorld(i);
  const rs::Box b = mesh.bounds();
  mesh.translate({-b.center().x, -b.center().y, -b.mn.z});
  beginBatch();
  ModelItem& m = items_[static_cast<size_t>(i)];
  m.name = name;
  m.fileName = fileName;
  setBase(i, std::make_shared<rs::Mesh>(std::move(mesh)));
  int gone = 0;
  if (m.supports) {
    gone = rs::snapSupports(m.world(), list, reach);
    setSupportList(i, list);
  }
  endBatch();
  return gone;
}

namespace {

// Rebuilds the cylinders of a model from its list of holes.
std::shared_ptr<rs::Mesh> holeMeshOf(const std::vector<rs::DrainHole>& holes) {
  if (holes.empty()) return nullptr;
  auto m = std::make_shared<rs::Mesh>();
  for (const rs::DrainHole& h : holes) m->append(rs::holeCutter(h));
  return m;
}

// World -> model coordinates: the inverse of p' = R * (S * p) + position, without the position.
rs::Vec3 intoModel(const rs::Placement& pl, const rs::Vec3& w) {
  const rs::Mat3 r = rs::Mat3::rotationXYZ(pl.rotationDeg.x, pl.rotationDeg.y, pl.rotationDeg.z);
  const double* m = r.m;
  const rs::Vec3 p{m[0] * w.x + m[3] * w.y + m[6] * w.z, m[1] * w.x + m[4] * w.y + m[7] * w.z,
                   m[2] * w.x + m[5] * w.y + m[8] * w.z};
  return {p.x / pl.scale.x, p.y / pl.scale.y, p.z / pl.scale.z};
}

}  // namespace

void Scene::addHole(int i, const rs::Vec3& point, const rs::Vec3& inward, double radius, double depth) {
  if (i < 0 || i >= count()) return;
  pushUndo();
  ModelItem& m = items_[static_cast<size_t>(i)];
  const rs::Vec3 pos{m.pl.position.x, m.pl.position.y, m.pl.position.z};
  rs::DrainHole h;
  h.center = intoModel(m.pl, point - pos);
  const rs::Vec3 axis = intoModel(m.pl, inward);
  const double stretch = rs::length(axis);
  h.axis = axis * (1.0 / stretch);
  h.depth = depth * stretch;
  h.radius = radius * 3.0 / (std::fabs(m.pl.scale.x) + std::fabs(m.pl.scale.y) + std::fabs(m.pl.scale.z));
  m.holes.push_back(h);
  m.holeMesh = holeMeshOf(m.holes);
  notify(true, false);
}

void Scene::removeHole(int i, int k) {
  if (i < 0 || i >= count()) return;
  ModelItem& m = items_[static_cast<size_t>(i)];
  if (k < 0 || k >= static_cast<int>(m.holes.size())) return;
  pushUndo();
  m.holes.erase(m.holes.begin() + k);
  m.holeMesh = holeMeshOf(m.holes);
  notify(true, false);
}

int Scene::clearHoles(const std::vector<int>& rows) {
  int n = 0;
  for (int i : rows)
    if (i >= 0 && i < count() && !items_[static_cast<size_t>(i)].holes.empty()) ++n;
  if (n == 0) return 0;
  pushUndo();
  for (int i : rows)
    if (i >= 0 && i < count()) {
      items_[static_cast<size_t>(i)].holes.clear();
      items_[static_cast<size_t>(i)].holeMesh.reset();
    }
  notify(true, false);
  return n;
}

rs::Vec3 Scene::holeCenterWorld(int i, int k) const {
  const ModelItem& m = items_[static_cast<size_t>(i)];
  rs::Mesh point;
  point.v.push_back(m.holes[static_cast<size_t>(k)].center);
  return point.placed(m.pl).v[0];
}

rs::Mesh Scene::combinedCuts() const { return plateCuts(plate_); }

rs::Mesh Scene::plateCuts(int p) const {
  rs::Mesh all;
  if (p < 0 || p >= plateCount()) return all;
  for (const ItemState& st : plateItems(p))
    if (st.visible && st.holeMesh) {
      // the height of a model on another plate is not kept up to date: work it out as for drawing it
      ModelItem m = itemOf(st);
      placeItem(m);
      all.append(st.holeMesh->placed(m.pl));
    }
  return all;
}

std::vector<int> Scene::floating() const {
  constexpr double kTouch = 0.05;  // mm
  // shortcut: touching is told by the boxes, so a loose part inside the box of another is missed; compare the meshes
  // if that ever matters
  const auto touch = [](const rs::Box& a, const rs::Box& b) {
    return a.valid() && b.valid() && a.mn.x <= b.mx.x + kTouch && b.mn.x <= a.mx.x + kTouch && a.mn.y <= b.mx.y + kTouch &&
           b.mn.y <= a.mx.y + kTouch && a.mn.z <= b.mx.z + kTouch && b.mn.z <= a.mx.z + kTouch;
  };
  std::vector<int> loose;
  std::vector<rs::Box> held;  // what may hold others: the models that are held and the supports
  for (int i = 0; i < count(); ++i) {
    const ModelItem& m = at(i);
    if (!m.visible) continue;
    const bool supported = m.supports && !m.supports->supports.empty();
    if (supported && m.supports->mesh) {
      rs::Box b = m.supports->mesh->bounds();
      const rs::Vec3 sh = supportShift(m);
      b.mn = b.mn + sh;
      b.mx = b.mx + sh;
      held.push_back(b);
    }
    if (supported || m.lift <= kTouch) held.push_back(m.box);
    else loose.push_back(i);
  }
  for (size_t h = 0; h < held.size(); ++h)  // grows: what is held holds in turn
    for (size_t k = 0; k < loose.size();) {
      const rs::Box& b = at(loose[k]).box;
      if (!touch(held[h], b)) {
        ++k;
        continue;
      }
      held.push_back(b);
      loose.erase(loose.begin() + static_cast<std::ptrdiff_t>(k));
    }
  return loose;
}

rs::Box Scene::combinedBox() const {
  rs::Box b;
  for (const ModelItem& it : items_)
    if (it.visible) b.add(it.box);
  return b;
}

void Scene::arrange(const rs::PrinterProfile& printer, double gap, std::vector<std::string>* warnings,
                    ArrangeAlign align) {
  std::vector<int> idx;
  std::vector<rs::Mesh> meshes;
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].visible) {
      idx.push_back(i);
      meshes.push_back(placedCopy(items_[static_cast<size_t>(i)]));
    }
  if (meshes.empty()) return;
  pushUndo();
  std::vector<rs::Vec3> oldCenter;
  for (const rs::Mesh& m : meshes) oldCenter.push_back(m.bounds().center());
  rs::arrangeOnPlatform(meshes, printer, gap, warnings, align);
  for (size_t k = 0; k < idx.size(); ++k) {
    ModelItem& it = items_[static_cast<size_t>(idx[k])];
    const rs::Vec3 nc = meshes[k].bounds().center();
    it.pl.position.x += nc.x - oldCenter[k].x;
    it.pl.position.y += nc.y - oldCenter[k].y;
    recompute(idx[k]);
  }
  notify(true, false);
}
