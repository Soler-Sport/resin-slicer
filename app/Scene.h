// The set of models on the build platform.
#pragma once

#include <QObject>
#include <QString>
#include <memory>
#include <string>
#include <vector>

#include "rs/mesh.h"
#include "rs/profile.h"

struct ModelItem {
  QString name;
  std::shared_ptr<rs::Mesh> base;  // centred in XY, resting on z = 0
  rs::Placement pl;                // position.z is derived (see Scene::recompute)
  double lift = 0;                 // extra height above the platform, mm
  bool visible = true;
  rs::Mesh world;                  // base with `pl` applied
  rs::Box box;                     // bounds of `world`
};

class Scene : public QObject {
  Q_OBJECT
 public:
  int count() const { return static_cast<int>(items_.size()); }
  ModelItem& at(int i) { return items_[static_cast<size_t>(i)]; }
  const ModelItem& at(int i) const { return items_[static_cast<size_t>(i)]; }
  int selected() const { return sel_; }

  int add(const QString& name, rs::Mesh mesh);
  int duplicate(int i);
  void remove(int i);
  void select(int i);
  // Call after editing `pl`, `lift` or `visible` of item i.
  void touch(int i);

  rs::Mesh combinedWorld() const;  // visible models only
  rs::Box combinedBox() const;
  void arrange(const rs::PrinterProfile& printer, double gap, std::vector<std::string>* warnings = nullptr);
  void dropSelectedToPlatform();

 signals:
  void changed();
  void selectionChanged();

 private:
  void recompute(int i);
  std::vector<ModelItem> items_;
  int sel_ = -1;
};
