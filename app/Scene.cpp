#include "Scene.h"

#include <algorithm>

#include "rs/job.h"

int Scene::add(const QString& name, rs::Mesh mesh) {
  const rs::Box b = mesh.bounds();
  mesh.translate({-b.center().x, -b.center().y, -b.mn.z});
  ModelItem it;
  it.name = name;
  it.base = std::make_shared<rs::Mesh>(std::move(mesh));
  items_.push_back(std::move(it));
  const int idx = count() - 1;
  recompute(idx);
  sel_ = idx;
  emit changed();
  emit selectionChanged();
  return idx;
}

int Scene::duplicate(int i) {
  if (i < 0 || i >= count()) return -1;
  ModelItem copy = items_[static_cast<size_t>(i)];
  copy.name += QString::fromUtf8(" (копия)");
  copy.pl.position.x += copy.box.size().x + 5.0;
  items_.push_back(std::move(copy));
  const int idx = count() - 1;
  recompute(idx);
  sel_ = idx;
  emit changed();
  emit selectionChanged();
  return idx;
}

void Scene::remove(int i) {
  if (i < 0 || i >= count()) return;
  items_.erase(items_.begin() + i);
  if (sel_ >= count()) sel_ = count() - 1;
  emit changed();
  emit selectionChanged();
}

void Scene::select(int i) {
  if (i == sel_ || i >= count()) return;
  sel_ = i;
  emit selectionChanged();
}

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

void Scene::touch(int i) {
  if (i < 0 || i >= count()) return;
  recompute(i);
  emit changed();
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
  emit changed();
}

void Scene::dropSelectedToPlatform() {
  if (sel_ < 0) return;
  items_[static_cast<size_t>(sel_)].lift = 0;
  touch(sel_);
}
