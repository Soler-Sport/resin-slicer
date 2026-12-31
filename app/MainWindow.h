// Main window: top bar with mode tabs, tool rail, toolbar, 3D view with floating panels, file list /
// configuration / slice column, printer tabs and the slicing page.
#pragma once

#include <chrono>
#include <QAction>
#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QMainWindow>
#include <QMenu>
#include <QProgressBar>
#include <QSlider>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <functional>
#include <atomic>
#include <future>
#include <unordered_map>
#include <map>
#include <memory>
#include <vector>

#include "AppState.h"
#include "Icons.h"
#include "QuickActions.h"
#include "Scene.h"
#include "SliceFileView.h"
#include "SlicePage.h"
#include "ViewCube.h"
#include "Viewport.h"
#include "rs/primitives.h"
#include "rs/supports.h"

class ScaleXClient;
class WebPane;
class QCheckBox;
class QComboBox;
class QPushButton;

class QGroupBox;
class QDialog;
class QTimer;
class QDoubleSpinBox;

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  MainWindow();
  // Loads one model file and waits for it; false (after showing the reason) when it cannot be read.
  bool loadModel(const QString& path);
  // Starts loading files and folders (every model file directly inside a folder). Decoding runs on worker
  // threads while the window stays responsive and shows the progress; the models are arranged once at the end
  // and selected together. Returns the number of files queued.
  // A project (isProject) opened over models that are there already asks first: a window of its own, or `import`, which
  // adds it to the plate without asking.
  int loadModels(const QStringList& paths, bool import = false);
  static bool isProject(const QString& path);  // .rsproj, .lys, .chitubox
  enum class ProjectPlace { Cancel, NewWindow, Import };
  static ProjectPlace askProjectPlace(QWidget* parent, const QStringList& projects);
  // Imports what another start of the program hands over, as soon as no work or dialog is in the way.
  void receiveFiles(const QStringList& paths);
  // Spins the event loop until the supports being made and the repair or hollowing under way are done (for scripted
  // runs); false on timeout.
  bool waitForSupports(int timeoutMs = 600000);
  // Opens a project file, asking first about unsaved work; false when it was not opened.
  bool openProject(const QString& path);
  // Saves the project into this file, which becomes the project's file; false (after saying why) on failure.
  bool saveProjectTo(const QString& path);
  // A scripted run has nobody to answer "save before closing?". (Quitting the application closes the window too.)
  void setScripted() {
    skipClosePrompt_ = true;
    scripted_ = true;
  }
  bool scripted_ = false;  // a smoke run: it starts its own jobs, opening the slice tab slices nothing by itself
  enum class StlExport { All, Selected, Each };  // one file of the plate, of the selection, or a file per model
  QString exportDir;       // set: the STL exports write here (export.stl or one file per model) without asking
  void exportStl(StlExport mode);
  void exportLychee(QString path = {});  // asks for the file when none is given
  // Spins the event loop until loading has finished (for scripted runs); false on timeout.
  bool waitForLoading(int timeoutMs = 600000);
  // Adds a primitive solid with the given bounding-box size (mm) without asking.
  void addPrimitiveSized(rs::PrimitiveKind kind, double x, double y, double z);
  // A text as a plate of letters: `size` mm is the height of the font's em square, `thickness` the height of the
  // letters off the plate. False (with a message) when the text has no letters in that font.
  bool addTextSized(const QString& text, const QString& family, double size, double thickness, bool bold, bool italic);
  void showSlicePage();
  void openInManager(const QString& file, const QString& name, const QStringList& models);
  void showManagerSite();  // the tab with the site of the own print manager
  void openSite();         // its page, unless it is open already
  void showHandedFile();   // the tab again, once its page has the file: until then the progress stays
  void selectPrinter(const std::string& id);
  void runSetupWizard();  // the first-run setup (printer, print manager, device access), also from the menu
 private:
  QPointer<QWidget> setupDim_;  // the setup card and the dimmed 3D view behind it, while it is open

 public:
  SlicePage* slicePage() { return slicePage_; }
  Viewport* viewport() { return view_; }
  Scene& scene() { return scene_; }
  AppState& state() { return state_; }
  // For scripted checks: makes the row of profile `i` behave as if the cursor entered it (its buttons appear).
  void hoverProfileRow(int i);
  // For scripted checks: moves the layer slider of the 3D view.
  void setPreviewLayer(int layer) { layerSlider_->setValue(layer); }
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
  void closeEvent(QCloseEvent* e) override;
  bool eventFilter(QObject* o, QEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void moveEvent(QMoveEvent* e) override;
#ifdef _WIN32
  // The window is frameless: the system still gets told where the caption and the resize borders are,
  // which keeps edge resizing and dragging by the top bar working.
  bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;
  void showEvent(QShowEvent* e) override;

 public:
  // Scripted check of the frameless window behaviour (styles, hit tests, maximising); text report.
  QString windowSelfCheck();

 private:
  bool styled_ = false;
  int frameHit(const QPoint& p) const;  // HTLEFT..HTBOTTOMRIGHT, HTCAPTION or 0
 protected:
#endif

 public:
  // "Maximise" of a frameless window: the window is stretched over the usable area of its monitor (taskbar
  // excluded) and put back to its earlier rectangle; the system's own maximised state is never used.
  void toggleMaximize();

 private:
  void updateMaxButton();
  bool filled_ = false;
  QRect restore_;
 protected:

 private slots:
  void openFiles();
  void openSliceFile(const QString& path);  // a .ctb / .goo: the viewer window, not a model
  void openFolder();
  void refreshList();
  void refreshFields();
  void applyFields();
  void refreshStatus();
  void autoArrange(Scene::ArrangeAlign align = Scene::ArrangeAlign::Center);

 private:
  struct Cmd {
    QString id, title, group;
    QKeySequence def;
    QAction* act = nullptr;
    bool prepareOnly = true;
  };
  struct LoadState;

  void buildUi();
  QWidget* buildTopBar();
  QWidget* buildRail();
  QWidget* buildToolbar();
  QWidget* buildRightPanel();
  QWidget* buildPrinterBar();
  // The menu of a build plate (right click on the 3D view); -1: outside all plates.
  void plateMenu(int plate, const QPoint& globalPos);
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
  void addPrinterToList();
  void editShortcuts();
  void importLycheeSupports();
  void showAbout();
  void sendFeedback();
  void refreshTooltips();
  void showManager();
  void updatePrepareActions();
  void printerChanged();
  void newProject();
  void centerSelection();
  void pasteModels();
  // copying: a page of the floating tool window, its copies shown on the plate while the fields change
  QWidget* buildCopyPage();
  void refreshCopyPanel();  // the count, the film note and the preview
  void applyCopy();
  QSpinBox *copySum_ = nullptr, *copyNx_ = nullptr, *copyNy_ = nullptr;
  QComboBox* copyMode_ = nullptr;
  QStackedWidget* copyStack_ = nullptr;
  QDoubleSpinBox *copyDx_ = nullptr, *copyDy_ = nullptr, *copyGap_ = nullptr, *copyMargin_ = nullptr;
  QLabel* copyNote_ = nullptr;
  QPushButton* copyApply_ = nullptr;
  bool copySumEdited_ = false;
  // copiesWithinFilmLimit slices the selection: kept while the scene and the selection stay the same
  std::pair<long long, std::vector<int>> copyLoadKey_{-1, {}};
  int copyByLoad_ = -1;
  int copyLoadLimit();
  void addPrimitive(rs::PrimitiveKind kind);
  void addTextPrimitive();
  QAction *measureAct_ = nullptr, *dimsAct_ = nullptr;  // the ruler and the dimensions of the selection
  // cutting the selected model with a plane: a page of the floating tool window
  QWidget* buildCutPage();
  void refreshCutPanel();
  void applyCut();
  QComboBox *cutAxis_ = nullptr, *cutKeep_ = nullptr;
  QDoubleSpinBox* cutPos_ = nullptr;
  QLabel* cutHint_ = nullptr;
  QPushButton* cutApply_ = nullptr;
  std::pair<int, int> cutFor_{-1, -1};  // the model and axis the position was set for
  void calibrationDialog();  // the exposure matrix test print
  void runQuickActions();
  void editQuickActions();
  void setProjectName(const QString& name);

  // supports ("Опоры" mode): the panel, the background job and its summary
  QWidget* buildSupportPage(QWidget* header);
  std::vector<int> supportTargets() const;  // the selected models, or all visible ones
  void supportPresetChanged();
  void runAutoSupports();
  // A support placed by hand at a point of model i (a click on it in the "Опоры" mode).
  // The dimensions of a support, as Lychee has them, in the panel: of the picked supports, or of the chosen size.
  bool sizeSource(rs::SupportSize& out) const;  // false: of the picked ones
  void refreshSizeEditor();
  void sizeEdited();  // the fields go to the picked supports, or to the chosen size (kept between runs)
  void applySizeToPicked(const rs::SupportSize& size);
  // The support a click would put at `point`; false (and a message unless quiet) when it cannot stand there.
  bool buildManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface,
                          rs::Support& out, bool quiet);
  // Mirrored placing (supMirror_): the supports a click at `point` puts on the other sides of the model as well. None
  // where the model has no surface there, or where they would stand in the one clicked.
  std::vector<rs::Support> mirrorSupports(int i, const rs::Vec3& point, bool thin, bool anySurface);
  // The same for a support whose foot was put by hand (Alt): its image, foot and all.
  std::vector<rs::Support> mirrorFooted(int i, const rs::Support& s);
  // The images of `p` (by their place in Scene::mirrorImages) put on the surface there, with its normal.
  struct MirrorTip {
    size_t image;
    rs::Vec3 p, n;
  };
  std::vector<MirrorTip> mirrorTips(int i, const rs::Vec3& p, double apart, bool anySurface);
  void ghostSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface);
  // Each of these supports (model, index; sorted) is built again with its own size after `edit`: the picked ones
  // when `which` is empty.
  void applySizeEdit(const std::function<void(rs::SupportSize&)>& edit, std::vector<std::pair<int, int>> which = {});
  void addManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface);
  // Picked supports: move one to another point, give them all the chosen size, delete them.
  void moveSupport(int i, int k, const QVector3D& point, const QVector3D& normal);
  void previewSupport(int i, int k, const QVector3D& point, const QVector3D& normal);
  void moveSupportTip(int i, int k, int point, const QVector3D& pos, int handle, bool commit);
  void resizePickedSupports();
  void deletePickedSupports();
  void bracesCommand(bool on);  // braces between the columns of the supports (or none)
  void altOnSupport(int m, int k, const QVector3D& at, const QVector3D& normal);
  void raftCommand(bool on);    // a raft under the supports (or none)
  // A support from `point` / `normal` on model i (world), of the given size and kind, by the three passes of the
  // automatic supports; false (with a message) when none fits.
  bool makeSupport(int i, const rs::Vec3& point, const rs::Vec3& normal, const rs::SupportSize& size,
                   rs::SupportKind kind, rs::Support& out, bool quiet = false, std::vector<size_t> leaveOut = {});
  void realignPickedSupports();  // Alt+V
  void mergePickedSupports();    // Alt+N
  void supportTick();
  void refreshSupportInfo();

  // the solid itself: the "Ремонт" mode and the hollow and hole panels of the toolbar
  enum class ToolPanel { None, Hollow, Hole, Copy, Cut, Arrange };
  enum class MeshAction { Check, Repair, Hollow, Wrap };
  QWidget* buildRepairToolbar();
  QWidget* buildRepairPage(QWidget* header);
  QWidget* buildHollowPage();
  rs::HollowOptions hollowInfillOptions() const;  // the infill the hollowing panel asks for (the wall left default)
  // The infill presets (light, medium, strong), listed as the support presets are; their steps and rods are edited
  // in a window of their own and kept in the settings.
  void loadInfillPresets();
  void refreshInfillPresetList();
  void pickInfillPreset(int i);
  void infillPresetSettings(int i);
  void syncInfillFields();  // what the kind of the infill uses, and the lowest height step of the braces
  QWidget* buildHolePage();
  void setPanel(ToolPanel p);
  void togglePanel(ToolPanel p);
  void showToolPage(int page, const QString& title);
  void refreshToolPanels();
  void refreshRepairPanel();
  void showCrossings();  // the triangles of crossings_ on the view, while the repair mode is open
  // `hollow`: the cavity to make instead of the one the hollowing panel asks for (quick actions)
  void runMeshJob(MeshAction action, const rs::RepairOptions& options = {}, const rs::HollowOptions* hollow = nullptr);
  // Called once when the repair, hollowing or supports job running now has ended (done, cancelled or failed).
  std::function<void(bool ok)> jobDone_;
  void jobEnded(bool ok);
  void meshTick();
  void removeHollow();
  void addHoleAt(int i, const QVector3D& point, const QVector3D& normal);

  // project files
  bool saveProject(bool askPath);
  bool hasModels() const;  // on any plate
  bool importProject(const QString& path);
  bool confirmDiscard();  // false when the person chose to stay with the unsaved work

  // progress in the status bar (loading, slicing)
  void showProgress(const QString& text, int value, int maximum, std::function<void()> cancel = {});
  void hideProgress();
  // Runs `work` on another thread while this one keeps answering Windows and repainting: a window that does not
  // answer for 5 s gets a "not responding" copy in a system frame over it. Mouse and keys wait for the end, as they
  // did when the work ran here. `work` may read the scene: nothing changes it meanwhile.
  void runBusy(const QString& text, const std::function<void()>& work);
  bool busy_ = false;
  void runLycheeHollow(std::vector<std::pair<int, double>> jobs);
  QString shownProjectName() const;  // the name for the corner panel, shortened to fit
  void warn(const QString& title, const QString& text);  // a message box; a scripted run only writes a line to stderr
  // loading
  void loadTick();
  void finishLoading();
  // short notice on the 3D view instead of a window
  void showToast(const QStringList& lines, bool ok = true);

  // print profiles of the current printer (list in the configuration panel)
  void refreshProfiles();
  void profilesChanged();
  void refreshSlicePageIfShown();
  void profileNew();
  void profileImport();
  void profileExport(bool all);
  void profileMenu(const QPoint& pos);
  // Operations on profile `i` (the buttons shown when the cursor is over its row, and the double click).
  void profileSettings(int i);
  void profileDuplicate(int i);
  void profileRename(int i);
  void profileRemove(int i);

  AppState state_;
  Scene scene_;
  QuickSettings quick_;
  bool quickRunning_ = false;
  QString projectName_;
  QStringList lastJournal_;
  std::shared_ptr<LoadState> load_;
  struct SupportJob;
  std::shared_ptr<SupportJob> supportJob_;
  void cancelSupportJob();
  bool supportBusy();  // the support job runs: says so, and the caller does nothing that renumbers models
  rs::SupportCatalog supportCat_, supportCatDefault_;  // as edited, and as the files give it
  QStackedWidget* rightStack_ = nullptr;
  QComboBox *supPreset_ = nullptr, *supSize_ = nullptr;  // supPreset_ is not shown: presetList_ picks in it
  QListWidget* presetList_ = nullptr;  // the auto-support presets, as the print profiles are listed
  QDialog* presetDlg_ = nullptr;       // the switches and numbers of the chosen preset
  void refreshPresetList();
  void presetSettings(int i);
  QListWidget* sizeList_ = nullptr;  // the support sizes, listed as the presets (supSize_ is not shown either)
  QDialog* sizeDlg_ = nullptr;       // the numbers of a size, in the look of the print profile window
  void refreshSizeList();
  void sizeSettings(int i);
  void sizeRename(int i);
  // A list row: the name, and the operations that appear while the cursor is over it.
  struct RowOp {
    Ico icon;
    QString tip;
    std::function<void()> run;
  };
  QWidget* hoverRow(const QString& name, const std::vector<RowOp>& ops);
  static void followPickedRow(QListWidget* list);  // for a list of such rows
  QCheckBox *supIslands_ = nullptr, *supOverhangs_ = nullptr, *supStab_ = nullptr, *supLift_ = nullptr,
            *supGround_ = nullptr, *supSecondary_ = nullptr;
  QDoubleSpinBox* supLiftH_ = nullptr;
  QToolButton* supMirror_[2] = {};         // on: supports put by hand go to the other side too, across X / across Y
  QDoubleSpinBox* supRowStep_ = nullptr;  // distance between the supports of an Alt row
  int rowModel_ = -1;  // the first click of an Alt row: its model and point (-1: none)
  QVector3D rowFrom_;
  // The support of the first Alt click, not put yet: the second click says where it goes (row, foot, joined)
  rs::Support rowPending_[2];  // the support waiting for its second click: [1] the thin one (Ctrl)
  bool rowThin_ = false;
  bool rowOnSupport_ = false;  // that first click was on a support
  void placeFoot(const QVector3D& at, bool onSupport);
  void footGhost(const QVector3D& at, bool onSupport);
  void endRow();
  void moveSupportBase(int i, int k, const QVector3D& from, const QVector3D& at, bool onSupport, bool commit);
  bool columnAxis(const rs::Vec3& p, double slack, std::pair<int, int> skip, double fillet, rs::Vec3& at,
                  rs::Vec3* dir) const;
  void cancelRow();
  bool footed(const QVector3D& at, bool onSupport, rs::Support& out) const;
  QPushButton* supRun_ = nullptr;
  QGroupBox* supParams_ = nullptr;
  std::vector<std::pair<std::string, QDoubleSpinBox*>> sizeBoxes_;  // catalog key -> its field
  std::vector<std::pair<std::string, QDoubleSpinBox*>> presetBoxes_;  // the same for the numbers of the preset
  std::vector<std::pair<std::string, double>> sizePending_;  // the fields edited since the last apply
  // What a support made by hand goes round (the model and its other supports), with its lookup grid: kept while
  // neither changes, or the ghost under the cursor would copy the model and build the grid on every move. It is
  // made on another thread from the model's own mesh and placement (as Scene places it), started ahead of time.
  struct SupportTarget {
    int model = -1;
    std::shared_ptr<rs::Mesh> base;
    rs::Placement pl;
    // what of its supports is in the way: the set (a new one after every edit), whether any, and which are left out
    std::shared_ptr<const SupportSet> set;
    bool withSupports = true;
    std::vector<size_t> leaveOut;
    std::shared_future<std::shared_ptr<const rs::SupportBuilder>> builder;
  };
  SupportTarget supTarget_;
  SupportTarget supModel_;  // the model alone (its builder is shared by supTarget_ and made anew only when it moves)
  std::vector<std::shared_future<std::shared_ptr<const rs::SupportBuilder>>> supTargetsLeft_;  // still running
  // The builder for model i with its supports in the way (but those in `leaveOut`; none without `withSupports`);
  // started anew unless the one kept fits. Null unless `wait`. Told apart by the support set, not by its mesh: the
  // ghost asks at every move of the mouse, and making the mesh of hundreds of supports each time lagged.
  const rs::SupportBuilder* supportTarget(int i, bool withSupports, std::vector<size_t> leaveOut, bool wait);
  void prepareSupportTarget();  // for the selected model, in the supports mode
  QTimer* sizeApply_ = nullptr;
  bool sizeBusy_ = false;
  QPushButton *supResize_ = nullptr, *supDelete_ = nullptr;  // act on the picked supports
  QDoubleSpinBox *supBraceStep_ = nullptr, *supRaftT_ = nullptr, *supRaftM_ = nullptr, *supRaftC_ = nullptr;
  QComboBox* supRaftShape_ = nullptr;  // rs::RaftShape in the item data
  QCheckBox* supBraceCross_ = nullptr;
  QLabel* supPicked_ = nullptr;
  QLabel* supInfo_ = nullptr;

  struct MeshJob;
  struct BoolJob;
  std::shared_ptr<BoolJob> boolJob_;
  void runBooleanJob(rs::BoolOp op);
  void boolTick();
  std::shared_ptr<MeshJob> meshJob_;
  ToolPanel panel_ = ToolPanel::None;
  QStackedWidget* toolbars_ = nullptr;
  QDoubleSpinBox *hollowWall_ = nullptr, *holeDiameter_ = nullptr, *holeDepth_ = nullptr;
  QDoubleSpinBox* wrapGap_ = nullptr;  // the widest gap the wrap closes, mm (the repair page)
  // the extended repair: open edges this near are sewn up, parts this small removed, mm (the repair page)
  QDoubleSpinBox *repairStitch_ = nullptr, *repairDust_ = nullptr;
  rs::RepairOptions extendedRepairOptions() const;
  QComboBox* hollowDetail_ = nullptr;
  QComboBox* hollowInfill_ = nullptr;
  QListWidget* infillPresetList_ = nullptr;  // the infill presets, as the support presets are listed
  QDialog* infillPresetDlg_ = nullptr;       // the steps and rods of the chosen preset
  rs::HollowOptions infillPresets_[3];       // light, medium, strong: their steps and rods, as edited
  int infillPreset_ = 1;                     // the one chosen
  // the fields of the preset window
  QDoubleSpinBox *hollowInfillCell_ = nullptr, *hollowInfillCellZ_ = nullptr, *hollowInfillThickness_ = nullptr,
                 *hollowInfillBraceThickness_ = nullptr;
  QLabel* hollowInfillBraceLabel_ = nullptr;
  QLabel *hollowInfo_ = nullptr, *holeInfo_ = nullptr, *repairInfo_ = nullptr;
  // What the last check found, by mesh; a mesh changed since then has no entry.
  std::map<const rs::Mesh*, std::pair<std::shared_ptr<rs::Mesh>, rs::MeshCheck>> checks_;
  // and the triangles it found crossing others, by mesh in the same way
  std::map<const rs::Mesh*, std::pair<std::shared_ptr<rs::Mesh>, std::vector<uint32_t>>> crossings_;

  QString projectPath_;
  bool dirty_ = false;            // changed since the project was last saved or opened
  bool skipClosePrompt_ = false;  // the person has already agreed to lose the models (restart for a language)

  Viewport* view_ = nullptr;
  ViewCube* cube_ = nullptr;
  QListWidget* list_ = nullptr;
  QListWidget* profileList_ = nullptr;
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
  bool overlayPending_ = false;
  QWidget* layerPanel_ = nullptr;  // vertical layer slider on the right edge of the 3D view
  QSlider* layerSlider_ = nullptr;
  QSpinBox* layerNum_ = nullptr;  // the layer shown; typing a number there goes to it
  QLabel* layerMm_ = nullptr;
  void updateLayerSlider(int layers);
  QToolButton *orthoBtn_ = nullptr, *xrayBtn_ = nullptr, *shadowBtn_ = nullptr, *detailBtn_ = nullptr;
  QToolButton* overhangBtn_ = nullptr;  // on while the shader shows the overhangs
  QToolButton* layersBtn_ = nullptr;    // on while the print layers show on the models
  QToolButton* supViewBtn_ = nullptr;   // supports mode: what of the supports is shown
  QButtonGroup* supViewGroup_ = nullptr;
  QToolButton *shadingBtn_ = nullptr, *overlapBtn_ = nullptr;  // at the right end of the printer bar
  QWidget* infoPanel_ = nullptr;
  QLabel* ovLoad_ = nullptr;  // the peak film load: of the last slice, or estimated live
  // the live film load estimate (startLoadEstimate): a run a moment after the scene stops changing
  static constexpr int kLoadDelayMs = 400;
  QTimer* loadTimer_ = nullptr;
  std::vector<std::future<void>> loadJobs_;
  std::shared_ptr<std::atomic<bool>> loadCancel_;  // of the newest run
  int sceneRev_ = 0;                               // counts Scene::changed
  QString loadKey_;                                // what the scene was when the newest run started
  double liveKgf_ = -1;                            // its result, -1 while there is none
  int liveLayer_ = -1;
  void startLoadEstimate();
  double itemVolume(const ModelItem& it) const;
  int copiesWithinFilmLimit() const;  // copies of the selection the film still takes; -1 unknown
  // the volume of each mesh, kept while the mesh lives (copies of a model share theirs)
  mutable std::unordered_map<const rs::Mesh*, std::pair<std::weak_ptr<rs::Mesh>, double>> baseVolume_;
  QLabel *ovProject_ = nullptr, *ovResin_ = nullptr, *ovLayerH_ = nullptr, *ovLayers_ = nullptr, *ovExposure_ = nullptr,
         *ovTime_ = nullptr;
  QLabel* hudBanner_ = nullptr;
  QLabel* toast_ = nullptr;
  QTimer* toastTimer_ = nullptr;

  // right column
  QLabel *fileTitle_ = nullptr, *emptyHint_ = nullptr;
  QPushButton* sliceBtn_ = nullptr;

  // top bar and status bar
  QWidget* topBar_ = nullptr;
  QToolButton* maxBtn_ = nullptr;
  QWidget* sitePage_ = nullptr;  // the site of the own print manager; its web view is made when the tab is first opened
  WebPane* site_ = nullptr;
  ScaleXClient* plateParts_ = nullptr;  // asks for the parts of the warehouse for the file handed to the site
  QByteArray siteKey_;  // the address and the access the page was opened with
  static constexpr int kHandOverMs = 10000;  // a page that takes no file by then has something to say: it asks for access
  QTimer* handTimer_ = nullptr;
  bool handing_ = false;  // a file is on its way to the page
  QToolButton* langBtn_ = nullptr;  // on the title bar: the language menu
  QLabel *sbSel_ = nullptr, *sbFit_ = nullptr, *sbVerts_ = nullptr, *sbTris_ = nullptr, *sbVolume_ = nullptr;
  std::function<void()> cancelAction_;
  // the progress of a long job: a card over the dimmed work area
  QWidget* busyDim_ = nullptr;
  QLabel* busyText_ = nullptr;
  QProgressBar* busyBar_ = nullptr;
  QPushButton* busyCancel_ = nullptr;
  void placeBusyCard();

  QDoubleSpinBox *posX_, *posY_, *lift_, *rotX_, *rotY_, *rotZ_, *scaleX_, *scaleY_, *scaleZ_, *gap_;
  std::vector<Cmd> cmds_;
  std::vector<std::pair<QWidget*, QString>> tips_;  // widget -> command id, for "Name (Shortcut)" tool tips
  QMenu* hamburger_ = nullptr;
  bool updatingFields_ = false;
  bool updatingList_ = false;
  bool lockScale_ = true;
};
