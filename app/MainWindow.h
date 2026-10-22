// Main window: toolbar, object list, 3D view, transform panel and the slicing page.
#pragma once

#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>

#include "AppState.h"
#include "Scene.h"
#include "SlicePage.h"
#include "Viewport.h"

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  MainWindow();
  bool loadModel(const QString& path);
  void showSlicePage();
  SlicePage* slicePage() { return slicePage_; }
  Viewport* viewport() { return view_; }
  AppState& state() { return state_; }

 protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dropEvent(QDropEvent* e) override;

 private slots:
  void openFiles();
  void exportStl();
  void refreshList();
  void refreshFields();
  void applyFields();
  void refreshStatus();
  void autoArrange();

 private:
  void buildUi();
  QWidget* buildTransformPanel();
  QToolButton* toolButton(const QString& text, const QString& tip);

  AppState state_;
  Scene scene_;
  Viewport* view_ = nullptr;
  QListWidget* list_ = nullptr;
  QTabBar* modes_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  QTabWidget* transformTabs_ = nullptr;
  SlicePage* slicePage_ = nullptr;
  QLabel *printerChip_ = nullptr, *projectLabel_ = nullptr, *sbResin_ = nullptr, *sbLayers_ = nullptr,
         *sbVolume_ = nullptr, *sbMass_ = nullptr, *sbTime_ = nullptr, *sbFit_ = nullptr;
  QDoubleSpinBox *posX_, *posY_, *lift_, *rotX_, *rotY_, *rotZ_, *scaleX_, *scaleY_, *scaleZ_, *gap_;
  bool updatingFields_ = false;
  bool lockScale_ = true;
};
