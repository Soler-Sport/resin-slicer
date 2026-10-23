// Main window: top bar with mode tabs, tool rail, toolbar, 3D view with floating panels, file list /
// configuration / slice column, printer tabs and the slicing page.
#pragma once

#include <QAction>
#include <QButtonGroup>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <functional>
#include <vector>

#include "AppState.h"
#include "Icons.h"
#include "QuickActions.h"
#include "Scene.h"
#include "SlicePage.h"
#include "ViewCube.h"
#include "Viewport.h"
#include "rs/primitives.h"

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  MainWindow();
  // Loads one model file; returns false (after showing the reason) when it cannot be read.
  bool loadModel(const QString& path);
  // Loads files and folders (every model file directly inside a folder) in one go: decoding runs in
  // parallel, the models are arranged once at the end and selected together.
  int loadModels(const QStringList& paths);
  // Adds a primitive solid with the given bounding-box size (mm) without asking.
  void addPrimitiveSized(rs::PrimitiveKind kind, double x, double y, double z);
  void showSlicePage();
  void selectPrinter(const std::string& id);
  SlicePage* slicePage() { return slicePage_; }
  Viewport* viewport() { return view_; }
  Scene& scene() { return scene_; }
  AppState& state() { return state_; }
  // 0 move, 1 rotate, 2 scale: activates the tool and shows its parameters.
  void setTransformTab(int i) { setTool(static_cast<Viewport::Tool>(i + 1)); }
  // Runs a command by its id (the same action a shortcut or menu item triggers); false if unknown or disabled.
  bool runCommand(const QString& id) {
    for (const Cmd& c : cmds_)
      if (c.id == id && c.act->isEnabled()) {
        c.act->trigger();
        return true;
      }
    return false;
  }

 protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  bool eventFilter(QObject* o, QEvent* e) override;

 private slots:
  void openFiles();
  void openFolder();
  void exportStl();
  void refreshList();
  void refreshFields();
  void applyFields();
  void refreshStatus();
  void autoArrange();

 private:
  struct Cmd {
    QString id, title, group;
    QKeySequence def;
    QAction* act = nullptr;
    bool prepareOnly = true;
  };

  void buildUi();
  QWidget* buildTopBar();
  QWidget* buildRail();
  QWidget* buildToolbar();
  QWidget* buildRightPanel();
  QWidget* buildPrinterBar();
  void buildOverlays();
  void buildCommands();
  QWidget* buildTransformPages();
  QAction* addCmd(QMenu* menu, const QString& group, const QString& id, const QString& title, const QString& def,
                  std::function<void()> fn, bool prepareOnly = true, bool checkable = false);
  QToolButton* railButton(Ico icon, const QString& cmdId, bool checkable = false);
  QToolButton* toolbarButton(const QString& text, Ico icon, const QString& cmdId);
  QToolButton* viewButton(Ico icon, const QString& tip, bool checkable = false);
  void setTool(Viewport::Tool t);
  void updateFloatPanel();
  void layoutOverlays();
  void layoutEmptyHint();
  void rebuildPrinterTabs();
  void editShortcuts();
  void showAbout();
  void refreshTooltips();
  void updatePrepareActions();
  void printerChanged();
  void newProject();
  void pasteModels();
  void addPrimitive(rs::PrimitiveKind kind);
  void runQuickActions();
  void editQuickActions();
  void setProjectName(const QString& name);

  AppState state_;
  Scene scene_;
  QuickSettings quick_;
  bool quickRunning_ = false;
  QString projectName_;

  Viewport* view_ = nullptr;
  ViewCube* cube_ = nullptr;
  QListWidget* list_ = nullptr;
  QTabBar* modes_ = nullptr;
  QTabBar* printers_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  QStackedWidget* transformPages_ = nullptr;
  SlicePage* slicePage_ = nullptr;

  // tool rail
  QButtonGroup* toolGroup_ = nullptr;
  QToolButton *selectBtn_ = nullptr, *moveBtn_ = nullptr, *rotBtn_ = nullptr, *sclBtn_ = nullptr;
  Viewport::Tool tool_ = Viewport::Tool::None;

  // overlays on the 3D view
  QFrame* floatPanel_ = nullptr;
  QLabel* floatTitle_ = nullptr;
  QWidget* viewTools_ = nullptr;
  QToolButton *orthoBtn_ = nullptr, *xrayBtn_ = nullptr;
  QWidget* infoPanel_ = nullptr;
  QLabel *ovProject_ = nullptr, *ovResin_ = nullptr, *ovLayerH_ = nullptr, *ovLayers_ = nullptr, *ovExposure_ = nullptr,
         *ovTime_ = nullptr;
  QLabel* hudBanner_ = nullptr;

  // right column
  QLabel *fileTitle_ = nullptr, *emptyHint_ = nullptr, *cfgCard_ = nullptr;
  QPushButton* sliceBtn_ = nullptr;

  // top bar and status bar
  QLabel* projectLabel_ = nullptr;
  QLabel *sbSel_ = nullptr, *sbFit_ = nullptr, *sbVerts_ = nullptr, *sbTris_ = nullptr, *sbVolume_ = nullptr;

  QDoubleSpinBox *posX_, *posY_, *lift_, *rotX_, *rotY_, *rotZ_, *scaleX_, *scaleY_, *scaleZ_, *gap_;
  std::vector<Cmd> cmds_;
  std::vector<std::pair<QWidget*, QString>> tips_;  // widget -> command id, for "Name (Shortcut)" tool tips
  QMenu* hamburger_ = nullptr;
  bool updatingFields_ = false;
  bool updatingList_ = false;
  bool lockScale_ = true;
};
