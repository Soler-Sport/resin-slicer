#include "Scene.h"

#include <algorithm>
#include <cmath>

#include "rs/job.h"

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

}  // namespace

Scene::ItemState Scene::stateOf(const ModelItem& m) {
  ItemState s;
  s.name = m.name;
  s.fileName = m.fileName;
  s.base = m.base;
  s.pl = m.pl;
  s.lift = m.lift;
  s.visible = m.visible;
  s.selected = m.selected;
  return s;
}

ModelItem Scene::itemOf(const ItemState& s) {
  ModelItem m;
  m.name = s.name;
  m.fileName = s.fileName;
  m.base = s.base;
  m.pl = s.pl;
  m.lift = s.lift;
  m.visible = s.visible;
  m.selected = s.selected;
  return m;
}

Scene::Snapshot Scene::capture() const {
  Snapshot s;
  for (const ModelItem& m : items_) s.items.push_back(stateOf(m));
  s.primary = sel_;
  return s;
}

void Scene::restore(const Snapshot& s) {
  items_.clear();
  for (const ItemState& st : s.items) items_.push_back(itemOf(st));
  for (int i = 0; i < count(); ++i) recompute(i);
  sel_ = s.primary;
  fixPrimary();
  notify(true, true);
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

void Scene::recompute(int i) {
  ModelItem& it = items_[static_cast<size_t>(i)];
  rs::Placement p = it.pl;
  p.position = {0, 0, 0};
  rs::Mesh m = it.base->placed(p);
  it.pl.position.z = it.lift - m.bounds().mn.z;  // keep the lowest point at `lift`
  m.translate({it.pl.position.x, it.pl.position.y, it.pl.position.z});
  it.world = std::move(m);
  it.box = it.world.bounds();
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
  copy.name += QString::fromUtf8(" (копия)");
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

void Scene::duplicateSelected() {
  const std::vector<int> rows = selection();
  if (rows.empty()) return;
  beginBatch();
  std::vector<ModelItem> copies;
  for (int r : rows) {
    ModelItem c = items_[static_cast<size_t>(r)];
    c.name += QString::fromUtf8(" (копия)");
    c.pl.position.x += c.box.size().x + 5.0;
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

void Scene::translateSelected(const rs::Vec3& d) {
  pushUndo();
  for (int i = 0; i < count(); ++i) {
    ModelItem& m = items_[static_cast<size_t>(i)];
    if (!m.selected) continue;
    m.pl.position.x += d.x;
    m.pl.position.y += d.y;
    m.lift = std::max(0.0, m.lift + d.z);
    recompute(i);
  }
  notify(true, false);
}

void Scene::rotateSelected(const rs::Mat3& r, const rs::Vec3& anchor) {
  pushUndo();
  for (int i = 0; i < count(); ++i) {
    ModelItem& m = items_[static_cast<size_t>(i)];
    if (!m.selected) continue;
    const rs::Mat3 old = rs::Mat3::rotationXYZ(m.pl.rotationDeg.x, m.pl.rotationDeg.y, m.pl.rotationDeg.z);
    m.pl.rotationDeg = eulerFromMatrix(r * old);
    const rs::Vec3 p = r.apply(m.pl.position - anchor) + anchor;
    m.pl.position.x = p.x;
    m.pl.position.y = p.y;
    recompute(i);
  }
  notify(true, false);
}

void Scene::scaleSelected(const rs::Vec3& f, const rs::Vec3& pivot) {
  pushUndo();
  for (int i = 0; i < count(); ++i) {
    ModelItem& m = items_[static_cast<size_t>(i)];
    if (!m.selected) continue;
    m.pl.scale = {m.pl.scale.x * f.x, m.pl.scale.y * f.y, m.pl.scale.z * f.z};
    m.pl.position.x = pivot.x + f.x * (m.pl.position.x - pivot.x);
    m.pl.position.y = pivot.y + f.y * (m.pl.position.y - pivot.y);
    m.lift = std::max(0.0, pivot.z + f.z * (m.lift - pivot.z));
    recompute(i);
  }
  notify(true, false);
}

rs::Mesh Scene::combinedWorld() const {
  rs::Mesh all;
  for (const ModelItem& it : items_)
    if (it.visible) all.append(it.world);
  return all;
}

rs::Box Scene::combinedBox() const {
  rs::Box b;
  for (const ModelItem& it : items_)
    if (it.visible) b.add(it.box);
  return b;
}

void Scene::arrange(const rs::PrinterProfile& printer, double gap, std::vector<std::string>* warnings) {
  std::vector<int> idx;
  std::vector<rs::Mesh> meshes;
  for (int i = 0; i < count(); ++i)
    if (items_[static_cast<size_t>(i)].visible) {
      idx.push_back(i);
      meshes.push_back(items_[static_cast<size_t>(i)].world);
    }
  if (meshes.empty()) return;
  pushUndo();
  std::vector<rs::Vec3> oldCenter;
  for (const rs::Mesh& m : meshes) oldCenter.push_back(m.bounds().center());
  rs::arrangeOnPlatform(meshes, printer, gap, warnings);
  for (size_t k = 0; k < idx.size(); ++k) {
    ModelItem& it = items_[static_cast<size_t>(idx[k])];
    const rs::Vec3 nc = meshes[k].bounds().center();
    it.pl.position.x += nc.x - oldCenter[k].x;
    it.pl.position.y += nc.y - oldCenter[k].y;
    recompute(idx[k]);
  }
  notify(true, false);
}
