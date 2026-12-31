#include "MainWindow.h"
#include "MainWindowUi.h"
#include "Profile.h"

#include "SupportDiagram.h"
#include "DialogUi.h"
#include "Lang.h"
#include "rs/orient.h"

#include <QBuffer>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QCoreApplication>
#include <QDialog>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QStackedWidget>
#include <QButtonGroup>
#include <QTimer>
#include <QGroupBox>
#include <QScrollArea>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QScreen>
#include <QWindow>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#endif
#include <QFile>
#include <QFileDialog>
#include <QFontComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QPainterPath>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QThread>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QDesktopServices>
#include <QJsonArray>
#include <QNetworkCookieJar>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <cstring>
#include <memory>
#include <numeric>
#include <thread>

#include "PrinterDialog.h"
#include "ScaleXClient.h"
#include "WebPane.h"
#include "ScaleXSendWindow.h"
#include "SetupWizard.h"
#include "Settings.h"
#include "Theme.h"
#include "ShortcutsDialog.h"
#include "Updater.h"
#include "rs/calibration.h"
#include "rs/chitubox_project.h"
#include "rs/lychee_project.h"
#include "rs/preview.h"
#include "rs/mesh_io.h"

namespace {
// What one file brings: a model, or (a CHITUBOX project) several models with their places on the plate.
struct Loaded {
  struct Part {
    QString name;
    rs::Mesh mesh;
    bool placed = false;          // x, y (centre of its box) and lift come from the file
    double x = 0, y = 0, lift = 0;
    // a model of a Lychee project: its scale and turn, the supports made for it, and what Scene::add takes off the
    // mesh (the centre of its box in x and y, its lowest z)
    std::shared_ptr<rs::LycheeObject> lychee;
    rs::Vec3 origin;
  };
  QString path;
  std::vector<Part> parts;
  std::string err;
  bool ok = false;
  bool lychee = false;      // a Lychee project
  bool lycheeBare = false;  // ... whose scene did not read: the models came in as they were loaded into Lychee
  std::string lycheeWhy;    // ... and why
  std::vector<std::string> lycheeSkipped;  // objects of the project without a mesh
  int lycheeSupports = 0;
};

// A CHITUBOX project: every model where it stood, its supports as a model of their own next to it. The model and its
// supports keep their heights relative to each other; the lowest of the two stands on the plate.
bool decodeChitubox(Loaded& l) {
  std::vector<rs::ChituboxPart> parts;
  if (!rs::loadChituboxProject(l.path.toStdString(), parts, l.err)) return false;
  for (rs::ChituboxPart& p : parts) {
    const rs::Box mb = p.mesh.bounds();
    const rs::Box sb = p.supports.empty() ? rs::Box{} : p.supports.bounds();
    const double floor = sb.valid() ? std::min(mb.mn.z, sb.mn.z) : mb.mn.z;
    const QString name = QString::fromUtf8(p.name.c_str());
    l.parts.push_back({name, std::move(p.mesh), true, p.position.x + mb.center().x, p.position.y + mb.center().y,
                       mb.mn.z - floor});
    if (sb.valid())
      l.parts.push_back({lang::tr("load.chituboxSupports").arg(name), std::move(p.supports), true,
                         p.position.x + sb.center().x, p.position.y + sb.center().y, sb.mn.z - floor});
  }
  return true;
}

Loaded decodeModel(const QString& path) {
  Loaded l;
  l.path = path;
  if (path.endsWith(".chitubox", Qt::CaseInsensitive)) {
    l.ok = decodeChitubox(l);
    return l;
  }
  if (path.endsWith(".lys", Qt::CaseInsensitive)) {
    rs::LycheeProject project;
    l.ok = rs::loadLycheeProject(path.toStdString(), project, l.err);
    l.lychee = l.ok;
    const QString base = QFileInfo(path).completeBaseName();
    if (project.objects.empty()) {  // the scene did not read: the meshes alone
      l.lycheeBare = l.ok;
      l.lycheeWhy = project.sceneError;
      for (size_t i = 0; i < project.meshes.size(); ++i) {
        Loaded::Part part;
        part.name = project.meshes.size() == 1 ? base : QString("%1 (%2)").arg(base).arg(i + 1);
        part.mesh = std::move(project.meshes[i]);
        l.parts.push_back(std::move(part));
      }
      return l;
    }
    l.lycheeSkipped = std::move(project.skipped);
    for (rs::LycheeObject& o : project.objects) {
      Loaded::Part part;
      part.name = o.name.empty() ? base : QString::fromUtf8(o.name.c_str());
      part.mesh = project.meshes[static_cast<size_t>(o.mesh)];  // two objects may share a mesh
      const rs::Box b = part.mesh.bounds();
      part.origin = {b.center().x, b.center().y, b.mn.z};
      part.placed = true;
      part.lift = std::max(0.0, o.position.z);
      l.lycheeSupports += static_cast<int>(o.supports.size());
      part.lychee = std::make_shared<rs::LycheeObject>(std::move(o));
      l.parts.push_back(std::move(part));
    }
    return l;
  }
  Loaded::Part part;
  part.name = QFileInfo(path).completeBaseName();
  l.ok = rs::loadMesh(path.toStdString(), part.mesh, l.err);
  if (l.ok) l.parts.push_back(std::move(part));
  return l;
}

// A file that runs the loader out of memory or breaks it is an error of that file, not the end of the program.
Loaded decodeModelSafe(const QString& path) {
  try {
    return decodeModel(path);
  } catch (const std::exception& e) {
    Loaded l;
    l.path = path;
    l.err = std::string("cannot load the file (out of memory or damaged): ") + e.what();
    return l;
  }
}

// STEP is offered only by builds with OpenCASCADE (core/CMakeLists.txt)
#ifdef RS_WITH_OCCT
#define RS_STEP_GLOBS " *.step *.stp"
#define RS_STEP_NAME ", STEP"
#else
#define RS_STEP_GLOBS ""
#define RS_STEP_NAME ""
#endif
#define RS_MODEL_GLOBS "*.stl *.obj *.3mf *.ply" RS_STEP_GLOBS

// Files stay as they are; a folder stands for every model file directly inside it.
QStringList expandPaths(const QStringList& in) {
  static const QStringList filters = QString(RS_MODEL_GLOBS).split(' ');
  QStringList out;
  for (const QString& p : in) {
    const QFileInfo fi(p);
    if (fi.isDir()) {
      const QDir d(p);
      for (const QFileInfo& f : d.entryInfoList(filters, QDir::Files, QDir::Name | QDir::IgnoreCase))
        out << f.absoluteFilePath();
    } else {
      out << p;
    }
  }
  out.removeDuplicates();
  return out;
}

// Mirrors the scene selection in the list; the caller blocks the list's signals.
void syncListSelection(QListWidget* l, const Scene& s) {
  if (l->count() != s.count()) return;
  l->clearSelection();
  for (int r : s.selection()) l->item(r)->setSelected(true);
  if (s.selected() >= 0) l->setCurrentRow(s.selected(), QItemSelectionModel::NoUpdate);
}

struct PrimitiveInfo {
  rs::PrimitiveKind kind;
  const char* name;
  const char* x;
  const char* y;
  const char* z;
};

const PrimitiveInfo kPrimitives[] = {
    {rs::PrimitiveKind::Cube, "primitive.cube", "primitive.widthX", "primitive.depthY", "primitive.heightZ"},
    {rs::PrimitiveKind::Cylinder, "primitive.cylinder", "primitive.diameterX", "primitive.diameterY", "primitive.height"},
    {rs::PrimitiveKind::Cone, "primitive.cone", "primitive.diameterX", "primitive.diameterY", "primitive.height"},
    {rs::PrimitiveKind::Pyramid, "primitive.pyramid", "primitive.baseX", "primitive.baseY", "primitive.height"},
    {rs::PrimitiveKind::Sphere, "primitive.sphere", "primitive.diameterX", "primitive.diameterY", "primitive.diameterZ"},
    {rs::PrimitiveKind::Torus, "primitive.torus", "primitive.outerD", "primitive.sameAsX", "primitive.ringThickness"},
};

}  // namespace

struct MainWindow::LoadState {
  QStringList files, paths, errors;
  std::vector<std::future<Loaded>> futs;
  size_t launched = 0, consumed = 0;
  int added = 0, firstNew = 0;
  bool wasEmpty = false, cancelled = false;
  bool keepLayout = false;  // a CHITUBOX project placed its models: no automatic arrangement
  bool lychee = false;      // a Lychee project came in
  bool lycheeBare = false;  // ... without its scene
  QString lycheeWhy;
  int lycheeSupports = 0, lycheeHoles = 0, lycheeRafts = 0;
  std::vector<std::pair<int, double>> hollow;  // model and wall of the ones Lychee has hollowed
  QElapsedTimer timer;
  QTimer tick;
};

MainWindow::MainWindow() {
  state_.load();
  QString quickError;
  quick_.load(&quickError);
  setWindowTitle("Resin Slicer");
  setWindowFlag(Qt::FramelessWindowHint);
  resize(1440, 900);
  setAcceptDrops(true);
  buildUi();
  view_->setPrinter(state_.printer);
  connect(view_, &Viewport::measureModeChanged, this, [this](bool on) {
    if (measureAct_) measureAct_->setChecked(on);
    if (on)
      statusBar()->showMessage(u8("ruler.prompt"),
                               10000);
  });
  connect(view_, &Viewport::measured, this, [this](const QString& t) { statusBar()->showMessage(t, 15000); });
  if (dimsAct_ && appSettings().value("view/dimensions", false).toBool()) {
    dimsAct_->setChecked(true);
    view_->setShowDimensions(true);
  }
  connect(&scene_, &Scene::changed, this, [this] {
    dirty_ = true;
    ++sceneRev_;  // part of the film-load key: a turned model keeps its box and counts
    prepareSupportTarget();  // the model or its supports may have changed: the ghost will want the new ones
    refreshList();
    refreshFields();
    refreshStatus();
    refreshToolPanels();
    refreshRepairPanel();
  });
  connect(&scene_, &Scene::platesChanged, this, [this] { dirty_ = true; });
  connect(&scene_, &Scene::selectionChanged, this, [this] {
    prepareSupportTarget();
    updatingList_ = true;
    list_->blockSignals(true);
    syncListSelection(list_, scene_);
    list_->blockSignals(false);
    updatingList_ = false;
    refreshFields();
    refreshStatus();
    updateFloatPanel();
    refreshToolPanels();
    refreshRepairPanel();
  });
  dirty_ = false;
  refreshStatus();
  if (!quickError.isEmpty()) statusBar()->showMessage(quickError + u8("app.defaultsUsed"), 10000);
  if (!state_.startupError.isEmpty()) {
    QStringList lines;
    for (const QString& l : state_.startupError.split('\n', Qt::SkipEmptyParts)) lines << QString::fromUtf8("✖ ") + l;
    QTimer::singleShot(0, this, [this, lines] { showToast(lines, false); });
  }
}

// --------------------------------------------------------------------------- building blocks

QToolButton* MainWindow::railButton(Ico icon, const QString& cmdId, bool checkable) {
  auto* b = new QToolButton;
  b->setObjectName("railBtn");
  b->setIcon(makeIcon(icon, 22));
  b->setIconSize(QSize(22, 22));
  b->setFixedSize(38, 38);
  b->setCheckable(checkable);
  b->setAutoRaise(true);
  if (!cmdId.isEmpty()) tips_.push_back({b, cmdId});
  return b;
}

QToolButton* MainWindow::toolbarButton(const QString& text, Ico icon, const QString& cmdId) {
  auto* b = new QToolButton;
  b->setObjectName("tbBtn");
  b->setText(text);
  b->setIcon(makeIcon(icon, 24));
  b->setIconSize(QSize(24, 24));
  b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
  b->setMinimumWidth(64);
  b->setFixedHeight(52);
  if (!cmdId.isEmpty()) tips_.push_back({b, cmdId});
  return b;
}

QToolButton* MainWindow::viewButton(Ico icon, const QString& tip, bool checkable) {
  auto* b = new QToolButton;
  b->setObjectName("viewBtn");
  b->setIcon(makeIcon(icon, 18));
  b->setIconSize(QSize(18, 18));
  b->setFixedSize(30, 30);
  b->setCheckable(checkable);
  b->setToolTip(tip);
  return b;
}

QWidget* MainWindow::buildTopBar() {
  auto* bar = new QWidget;
  bar->setObjectName("topbar");
  bar->setFixedHeight(36);
  topBar_ = bar;
  auto* h = new QHBoxLayout(bar);
  h->setContentsMargins(12, 0, 12, 0);
  h->setSpacing(6);
  auto* name = new QLabel("<b>Resin Slicer</b>");
  h->addWidget(name);
  h->addSpacing(8);
  const std::pair<Ico, const char*> history[] = {{Ico::Undo, "edit.undo"}, {Ico::Redo, "edit.redo"}};
  for (const auto& [ic, id] : history) {
    auto* b = new QToolButton;
    b->setObjectName("iconBtn");
    b->setIcon(makeIcon(ic, 18));
    b->setIconSize(QSize(18, 18));
    b->setFixedSize(28, 28);
    tips_.push_back({b, id});
    h->addWidget(b);
  }
  h->addStretch(1);

  modes_ = new QTabBar;
  modes_->setObjectName("modes");
  modes_->setDrawBase(false);
  for (const char* t : {"mode.prepare", "mode.supports", "mode.repair", "mode.slice", "mode.manager"}) modes_->addTab(u8(t));
  h->addWidget(modes_);
  h->addStretch(1);
  setProjectName({});

  // the window has no system title bar: its own buttons live at the right end of this bar
  auto winBtn = [&](Ico ic, const char* tip, const char* name) {
    auto* b = new QToolButton;
    b->setObjectName(name);
    b->setIcon(makeIcon(ic, 16));
    b->setIconSize(QSize(16, 16));
    b->setFixedSize(40, 36);
    b->setToolTip(u8(tip));
    h->addWidget(b);
    return b;
  };
  // feedback and the language beside the window buttons, as in CHITUBOX (the language menu is filled with the commands)
  auto* feedbackB = winBtn(Ico::Feedback, "window.feedback", "winBtn");
  connect(feedbackB, &QToolButton::clicked, this, &MainWindow::sendFeedback);
  langBtn_ = winBtn(Ico::Language, "lang.title", "winBtn");
  langBtn_->setPopupMode(QToolButton::InstantPopup);
  langBtn_->setStyleSheet("QToolButton::menu-indicator { image: none; }");
  auto* minB = winBtn(Ico::Minimize, "window.minimize", "winBtn");
  maxBtn_ = winBtn(Ico::Maximize, "window.maximize", "winBtn");
  auto* closeB = winBtn(Ico::Close, "window.close", "winClose");
  h->setContentsMargins(12, 0, 0, 0);
  connect(minB, &QToolButton::clicked, this, &QWidget::showMinimized);
  connect(maxBtn_, &QToolButton::clicked, this, &MainWindow::toggleMaximize);
  connect(closeB, &QToolButton::clicked, this, &QWidget::close);
  bar->installEventFilter(this);
  return bar;
}

QWidget* MainWindow::buildRail() {
  auto* rail = new QWidget;
  rail->setObjectName("rail");
  rail->setFixedWidth(50);
  auto* v = new QVBoxLayout(rail);
  v->setContentsMargins(6, 8, 6, 8);
  v->setSpacing(6);

  hamburger_ = new QMenu(this);
  auto* menuBtn = railButton(Ico::Menu, {});
  menuBtn->setToolTip(u8("window.menu"));
  menuBtn->setMenu(hamburger_);
  menuBtn->setPopupMode(QToolButton::InstantPopup);
  v->addWidget(menuBtn);

  auto* bolt = railButton(Ico::Bolt, "quick.run");
  bolt->setObjectName("railBolt");
  bolt->setIcon(makeIcon(Ico::Bolt, 22, IconTone::Bolt));
  v->addWidget(bolt);
  v->addSpacing(4);
  v->addWidget(separator(false));
  v->addSpacing(4);

  toolGroup_ = new QButtonGroup(this);
  toolGroup_->setExclusive(true);
  selectBtn_ = railButton(Ico::Select, "tool.select", true);
  moveBtn_ = railButton(Ico::Move, "tf.move", true);
  rotBtn_ = railButton(Ico::Rotate, "tf.rotate", true);
  sclBtn_ = railButton(Ico::Scale, "tf.scale", true);
  for (auto* b : {selectBtn_, moveBtn_, rotBtn_, sclBtn_}) {
    toolGroup_->addButton(b);
    v->addWidget(b);
  }
  selectBtn_->setChecked(true);
  v->addWidget(railButton(Ico::Mirror, "tf.mirror"));
  v->addStretch(1);
  v->addWidget(railButton(Ico::Gear, "quick.settings"));
  return rail;
}

QWidget* MainWindow::buildToolbar() {
  auto* tb = new QWidget;
  tb->setObjectName("toolbar");
  tb->setFixedHeight(62);
  auto* h = new QHBoxLayout(tb);
  h->setContentsMargins(12, 4, 12, 4);
  h->setSpacing(2);
  auto vsep = [&] {
    auto* s = separator(true);
    s->setFixedHeight(34);
    h->addSpacing(6);
    h->addWidget(s);
    h->addSpacing(6);
  };
  h->addWidget(toolbarButton(u8("common.printer"), Ico::Printer, "printer.add"));
  vsep();
  h->addWidget(toolbarButton(u8("common.open"), Ico::Open, "file.open"));
  h->addWidget(toolbarButton(u8("common.folder"), Ico::Folder, "file.openFolder"));
  {  // the three ways to export STL as a row of buttons under the button, as in CHITUBOX
    auto* exp = toolbarButton(u8("common.export"), Ico::Export, {});
    auto* em = new QMenu(exp);
    em->setObjectName("exportMenu");
    auto* row = new QWidget(em);
    auto* rh = new QHBoxLayout(row);
    rh->setContentsMargins(4, 4, 4, 4);
    const std::tuple<const char*, Ico, const char*> items[] = {
        {"export.all", Ico::ExportAll, "file.export"},
        {"export.selected", Ico::ExportSelected, "file.exportSelected"},
        {"export.separate", Ico::ExportEach, "file.exportEach"}};
    for (const auto& [title, icon, id] : items) {
      auto* b = toolbarButton(u8(title), icon, QString::fromLatin1(id));
      connect(b, &QToolButton::clicked, em, &QMenu::close);
      rh->addWidget(b);
    }
    auto* wa = new QWidgetAction(em);
    wa->setDefaultWidget(row);
    em->addAction(wa);
    exp->setMenu(em);
    exp->setPopupMode(QToolButton::InstantPopup);
    exp->setToolTip(u8("export.stl"));
    h->addWidget(exp);
  }
  h->addWidget(toolbarButton(u8("common.save"), Ico::Save, "file.save"));
  vsep();
  h->addWidget(toolbarButton(u8("toolbar.copy"), Ico::Copy, "edit.copyDialog"));
  auto* prim = toolbarButton(u8("toolbar.primitive"), Ico::Cube, {});
  auto* pm = new QMenu(prim);
  pm->setObjectName("primitiveMenu");
  pm->setTitle(u8("primitive.add"));
  for (const PrimitiveInfo& p : kPrimitives)
    connect(pm->addAction(u8(p.name)), &QAction::triggered, this, [this, k = p.kind] { addPrimitive(k); });
  connect(pm->addAction(u8("text.button")), &QAction::triggered, this, [this] { addTextPrimitive(); });
  prim->setMenu(pm);
  prim->setPopupMode(QToolButton::InstantPopup);
  h->addWidget(prim);
  vsep();
  {  // cutting and boolean operations: tiles with a picture of the result under one button, as the export menu
    auto* ops = toolbarButton(u8("toolbar.operations"), Ico::Union, {});
    auto* om = new QMenu(ops);
    om->setObjectName("operationsMenu");
    auto* grid = new QWidget(om);
    auto* g = new QGridLayout(grid);
    g->setContentsMargins(8, 6, 8, 8);
    g->setHorizontalSpacing(2);
    g->setVerticalSpacing(2);
    constexpr int kTileIcon = 32, kTileWidth = 96, kTileHeight = 64;
    struct Tile {
      const char* title;
      Ico icon;
      const char* id;
      const char* tip;
    };
    const std::pair<const char*, std::array<Tile, 3>> groups[] = {
        {"tool.model",
         {{{"tool.cut.title", Ico::Cut, "model.cut", "tool.cut.tip"},
           {"tool.split.title", Ico::Split, "model.split", "tool.split.tip"},
           {"tool.replace.title", Ico::Replace, "model.replace", "tool.replace.tip"}}}},
        {"tool.boolean",
         {{{"tool.union.title", Ico::Union, "model.union", "tool.union.tip"},
           {"tool.subtract.title", Ico::Subtract, "model.subtract",
            "tool.subtract.tip"},
           {"tool.intersect.title", Ico::Intersect, "model.intersect", "tool.intersect.tip"}}}}};
    int row = 0;
    for (const auto& [caption, tiles] : groups) {
      auto* c = new QLabel(u8(caption));
      c->setObjectName("caption");
      g->addWidget(c, row++, 0, 1, 3);
      for (int col = 0; col < 3; ++col) {
        const Tile& t = tiles[col];
        auto* b = toolbarButton(u8(t.title), t.icon, {});
        b->setIcon(makeIcon(t.icon, kTileIcon));
        b->setIconSize(QSize(kTileIcon, kTileIcon));
        b->setFixedSize(kTileWidth, kTileHeight);
        b->setToolTip(u8(t.tip));
        connect(b, &QToolButton::clicked, om, &QMenu::close);
        connect(b, &QToolButton::clicked, this, [this, cmd = QString::fromLatin1(t.id)] { runCommand(cmd); });
        g->addWidget(b, row, col);
      }
      ++row;
    }
    auto* wa = new QWidgetAction(om);
    wa->setDefaultWidget(grid);
    om->addAction(wa);
    ops->setMenu(om);
    ops->setPopupMode(QToolButton::InstantPopup);
    ops->setToolTip(u8("tool.operations.tip"));
    h->addWidget(ops);
  }
  h->addWidget(toolbarButton(u8("tool.arrange"), Ico::Layout, "tf.arrangePanel"));
  h->addWidget(toolbarButton(u8("tool.toPlatform"), Ico::Drop, "tf.align"));
  vsep();
  h->addWidget(toolbarButton(u8("tool.hollow"), Ico::Hollow, "hollow.panel"));
  h->addWidget(toolbarButton(u8("tool.hole"), Ico::Hole, "hole.panel"));
  vsep();
  h->addWidget(toolbarButton(u8("tool.plate"), Ico::Plate, "plate.add"));
  h->addStretch(1);
  return tb;
}

QWidget* MainWindow::buildRepairToolbar() {
  auto* tb = new QWidget;
  tb->setObjectName("toolbar");
  tb->setFixedHeight(62);
  auto* h = new QHBoxLayout(tb);
  h->setContentsMargins(12, 4, 12, 4);
  h->setSpacing(2);
  h->addWidget(toolbarButton(u8("tool.closeHoles"), Ico::CloseHoles, "repair.holes"));
  h->addWidget(toolbarButton(u8("tool.orient"), Ico::Orient, "repair.orient"));
  h->addWidget(toolbarButton(u8("tool.shells"), Ico::Shells, "repair.shells"));
  h->addWidget(toolbarButton(u8("tool.wrap"), Ico::Wrap, "repair.wrap"));
  h->addStretch(1);
  return tb;
}

namespace {
// Unlike a label, which keeps a pixmap, paints the icon anew: it follows the theme.
struct IconLabel : QWidget {
  explicit IconLabel(const QIcon& i) : icon(i) { setFixedSize(16, 16); }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    icon.paint(&p, rect());
  }
  QIcon icon;
};
}  // namespace

QWidget* MainWindow::buildRightPanel() {
  auto* panel = new QWidget;
  panel->setObjectName("rightPanel");
  constexpr int kRightPanelWidth = 320;  // the supports page with its tabs, diagram and favourites needs the room
  panel->setFixedWidth(kRightPanelWidth);
  auto* v = new QVBoxLayout(panel);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(0);

  auto header = [&](Ico ic, const QString& text, QLabel** titleOut) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(14, 12, 10, 6);
    h->setSpacing(6);
    auto* icon = new IconLabel(makeIcon(ic, 16));
    auto* t = new QLabel(text);
    t->setObjectName("section");
    h->addWidget(icon);
    h->addWidget(t);
    h->addStretch();
    if (titleOut) *titleOut = t;
    return w;
  };
  auto smallButton = [](Ico ic, const QString& tip) {
    auto* b = new QToolButton;
    b->setObjectName("iconBtn");
    b->setIcon(makeIcon(ic, 16));
    b->setIconSize(QSize(16, 16));
    b->setFixedSize(26, 26);
    b->setToolTip(tip);
    return b;
  };

  // file list
  v->addWidget(header(Ico::List, u8("files.listEmpty"), &fileTitle_));
  list_ = new QListWidget;
  list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // a long name is cut with an ellipsis
  list_->viewport()->installEventFilter(this);
  emptyHint_ = new QLabel(u8("files.dropHere"), list_->viewport());
  emptyHint_->setObjectName("muted");
  emptyHint_->setAlignment(Qt::AlignCenter);
  emptyHint_->setWordWrap(true);
  emptyHint_->setAttribute(Qt::WA_TransparentForMouseEvents);
  v->addWidget(list_, 3);
  auto* lb = new QHBoxLayout;
  lb->setContentsMargins(12, 6, 12, 8);
  lb->setSpacing(6);
  auto* dup = new QPushButton(u8("common.copy"));
  auto* del = new QPushButton(u8("common.delete"));
  del->setObjectName("danger");
  tips_.push_back({dup, "edit.duplicate"});
  tips_.push_back({del, "edit.delete"});
  lb->addWidget(dup);
  lb->addWidget(del);
  v->addLayout(lb);
  v->addWidget(separator(false));

  // configuration: the print profiles of the current printer
  QWidget* cfgHead = header(Ico::Gear, u8("profile.config"), nullptr);
  auto* newB = smallButton(Ico::Plus, u8("profile.newCopy"));
  auto* impB = smallButton(Ico::Import, u8("profile.import.tip"));
  auto* expB = smallButton(Ico::Export, u8("profile.export.tip"));
  auto* expMenu = new QMenu(expB);
  expMenu->addAction(u8("profile.current"), this, [this] { profileExport(false); });
  expMenu->addAction(u8("profile.all"), this, [this] { profileExport(true); });
  expB->setMenu(expMenu);
  expB->setPopupMode(QToolButton::InstantPopup);
  for (auto* b : {newB, impB, expB}) cfgHead->layout()->addWidget(b);
  // the middle of the panel: the print profiles, or the supports in the "Опоры" mode
  rightStack_ = new QStackedWidget;
  auto* cfgPage = new QWidget;
  auto* cv = new QVBoxLayout(cfgPage);
  cv->setContentsMargins(0, 0, 0, 0);
  cv->setSpacing(0);
  cv->addWidget(cfgHead);
  profileList_ = new QListWidget;
  followPickedRow(profileList_);
  profileList_->setContextMenuPolicy(Qt::CustomContextMenu);
  cv->addWidget(profileList_, 1);
  rightStack_->addWidget(cfgPage);
  rightStack_->addWidget(buildSupportPage(header(Ico::Layers, u8("mode.supports"), nullptr)));
  rightStack_->addWidget(buildRepairPage(header(Ico::List, u8("errors.list"), nullptr)));
  v->addWidget(rightStack_, 2);
  connect(newB, &QToolButton::clicked, this, &MainWindow::profileNew);
  connect(impB, &QToolButton::clicked, this, &MainWindow::profileImport);
  connect(profileList_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (updatingList_ || row < 0 || row == state_.profileIndex) return;
    state_.applyProfile(row);
    // the list itself stays as it is (rebuilding it would drop the hovered row's buttons and a double click)
    refreshStatus();
    slicePage_->markStale();
    refreshSlicePageIfShown();
  });
  connect(profileList_, &QListWidget::customContextMenuRequested, this, &MainWindow::profileMenu);
  connect(profileList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int row = profileList_->row(it);
    QTimer::singleShot(0, this, [this, row] { profileSettings(row); });
  });
  v->addWidget(separator(false));

  // slice
  auto* sliceBox = new QWidget;  // hidden in the supports mode (the mode tab slices as well)
  auto* sv = new QVBoxLayout(sliceBox);
  sv->setContentsMargins(0, 0, 0, 0);
  sv->setSpacing(0);
  sv->addWidget(header(Ico::Layers, u8("mode.slice"), nullptr));
  sliceBtn_ = new QPushButton(u8("slice.button"));
  sliceBtn_->setObjectName("primary");
  sliceBtn_->setMinimumHeight(40);
  auto* sr = new QHBoxLayout;
  sr->setContentsMargins(12, 4, 12, 14);
  sr->addWidget(sliceBtn_);
  sv->addLayout(sr);
  v->addWidget(sliceBox);
  connect(sliceBtn_, &QPushButton::clicked, this, [this] { modes_->setCurrentIndex(kModeSlice); });
  return panel;
}

QWidget* MainWindow::buildPrinterBar() {
  auto* bar = new QWidget;
  bar->setObjectName("printerBar");
  bar->setFixedHeight(36);
  auto* h = new QHBoxLayout(bar);
  h->setContentsMargins(8, 0, 8, 0);
  h->setSpacing(4);
  printers_ = new QTabBar;
  printers_->setObjectName("printers");
  printers_->setDrawBase(false);
  printers_->setExpanding(false);
  printers_->setUsesScrollButtons(true);
  printers_->setElideMode(Qt::ElideRight);
  printers_->setContextMenuPolicy(Qt::CustomContextMenu);
  h->addWidget(printers_, 1);
  auto* plus = new QToolButton;
  plus->setObjectName("iconBtn");
  plus->setIcon(makeIcon(Ico::Plus, 16));
  plus->setIconSize(QSize(16, 16));
  plus->setFixedSize(26, 26);
  plus->setToolTip(u8("printers.add.tip"));
  h->addWidget(plus);
  connect(plus, &QToolButton::clicked, this, &MainWindow::addPrinterToList);
  auto* barSep = separator(true);
  barSep->setFixedHeight(20);
  h->addSpacing(4);
  h->addWidget(barSep);
  h->addSpacing(4);
  auto barButton = [&](Ico ic, const QString& tip) {
    auto* b = new QToolButton;
    b->setObjectName("iconBtn");
    b->setIcon(makeIcon(ic, 16));
    b->setIconSize(QSize(16, 16));
    b->setFixedSize(26, 26);
    b->setToolTip(tip);
    h->addWidget(b);
    return b;
  };
  shadingBtn_ = barButton(Ico::Shading, u8("shader.mode"));
  shadingBtn_->setPopupMode(QToolButton::InstantPopup);
  overlapBtn_ = barButton(Ico::Overlap, u8("overlap.tip"));
  overlapBtn_->setCheckable(true);
  rebuildPrinterTabs();
  connect(printers_, &QTabBar::currentChanged, this, [this](int i) {
    if (i < 0) return;
    const std::string id = printers_->tabData(i).toString().toStdString();
    if (id != state_.printerId) selectPrinter(id);
  });
  connect(printers_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const int i = printers_->tabAt(pos);
    if (i < 0) return;
    const std::string id = printers_->tabData(i).toString().toStdString();
    QMenu menu(this);
    menu.addAction(u8("printer.params"), this, [this, id] {
      if (id != state_.printerId) selectPrinter(id);
      runCommand("printer.settings");
    });
    menu.addAction(u8("printers.remove"), this, [this, id] {
      if (!state_.removePrinter(id)) {
        statusBar()->showMessage(u8("printers.keepOne"), 5000);
        return;
      }
      if (id == state_.printerId) {
        state_.profiles.clear();
        selectPrinter(state_.myPrinters.first().toStdString());
      } else {
        state_.save();
        rebuildPrinterTabs();
      }
    });
    menu.exec(printers_->mapToGlobal(pos));
  });
  return bar;
}

// Right click on the 3D view: what can be done with the plate under the cursor.
void MainWindow::plateMenu(int p, const QPoint& globalPos) {
  QMenu menu(this);
  if (p >= 0) {
    menu.addSection(u8("plate.title").arg(scene_.plateName(p)).arg(scene_.plateModelCount(p)));
    if (p != scene_.currentPlate()) {
      menu.addAction(u8("plate.makeCurrent"), this, [this, p] { if (!supportBusy()) scene_.setCurrentPlate(p); });
      QAction* move = menu.addAction(u8("plate.moveSelectedHere"), this, [this, p] { if (!supportBusy()) scene_.moveSelectedToPlate(p); });
      move->setEnabled(scene_.selectedCount() > 0);
    }
    menu.addAction(scene_.plateCount() > 1 ? u8("plate.delete") : u8("plate.clear"), this,
                   [this, p] { if (!supportBusy()) scene_.removePlate(p); });
    menu.addSeparator();
  }
  menu.addAction(makeIcon(Ico::Plate, 16), u8("plate.add"), this, [this] { scene_.addPlate(); });
  menu.exec(globalPos);
}

void MainWindow::rebuildPrinterTabs() {
  const QSignalBlocker block(printers_);
  while (printers_->count() > 0) printers_->removeTab(0);
  for (const QString& id : state_.myPrinters)
    if (const rs::CatalogEntry* e = state_.catalog.find(id.toStdString())) {
      const int i = printers_->addTab(QString::fromStdString(e->printer.name));
      printers_->setTabData(i, id);
    }
  for (int i = 0; i < printers_->count(); ++i)
    if (printers_->tabData(i).toString().toStdString() == state_.printerId) printers_->setCurrentIndex(i);
}

void MainWindow::addPrinterToList() {
  AddPrinterDialog dlg(state_, this);
  if (dlg.exec() == QDialog::Accepted && !dlg.chosenId().empty()) {
    selectPrinter(dlg.chosenId());
    if (dlg.createdCustom()) {  // a new custom printer: its parameters are the first thing to set
      PrinterDialog edit(state_, this, 0);
      if (edit.exec() == QDialog::Accepted) printerChanged();
    }
  } else {
    state_.save();
    rebuildPrinterTabs();
  }
}

QWidget* MainWindow::buildTransformPages() {
  transformPages_ = new QStackedWidget;

  posX_ = dspin(-5000, 5000, 1);
  posY_ = dspin(-5000, 5000, 1);
  lift_ = dspin(0, 500, 0.5);
  auto* pos = new QWidget;
  auto* pf = new QFormLayout(pos);
  pf->setContentsMargins(14, 6, 14, 8);
  pf->addRow("X, " + u8("unit.mmPlain"), posX_);
  pf->addRow("Y, " + u8("unit.mmPlain"), posY_);
  pf->addRow(u8("transform.lift"), lift_);
  auto* centerBtn = new QPushButton(u8("transform.center"));
  connect(centerBtn, &QPushButton::clicked, this, &MainWindow::centerSelection);
  pf->addRow(centerBtn);
  transformPages_->addWidget(pos);

  rotX_ = dspin(-360, 360, 5, 1);
  rotY_ = dspin(-360, 360, 5, 1);
  rotZ_ = dspin(-360, 360, 5, 1);
  auto* rot = new QWidget;
  auto* rf = new QFormLayout(rot);
  rf->setContentsMargins(14, 6, 14, 8);
  rf->addRow(u8("transform.rotateX"), rotX_);
  rf->addRow(u8("transform.rotateY"), rotY_);
  rf->addRow(u8("transform.rotateZ"), rotZ_);
  auto* resetRot = new QPushButton(u8("transform.resetRotation"));
  connect(resetRot, &QPushButton::clicked, this, [this] {
    const int i = scene_.selected();
    if (i < 0) return;
    scene_.pushUndo();
    scene_.at(i).pl.rotationDeg = {0, 0, 0};
    scene_.touch(i);
  });
  rf->addRow(resetRot);
  transformPages_->addWidget(rot);

  scaleX_ = dspin(1, 5000, 5, 1, " %");
  scaleY_ = dspin(1, 5000, 5, 1, " %");
  scaleZ_ = dspin(1, 5000, 5, 1, " %");
  auto* scl = new QWidget;
  auto* sf = new QFormLayout(scl);
  sf->setContentsMargins(14, 6, 14, 8);
  auto* lock = new QCheckBox(u8("transform.keepProportions"));
  lock->setChecked(true);
  connect(lock, &QCheckBox::toggled, this, [this](bool on) {
    lockScale_ = on;
    view_->setUniformScale(on);
  });
  sf->addRow(lock);
  sf->addRow("X", scaleX_);
  sf->addRow("Y", scaleY_);
  sf->addRow("Z", scaleZ_);
  transformPages_->addWidget(scl);

  for (auto* s : {posX_, posY_, lift_, rotX_, rotY_, rotZ_, scaleX_, scaleY_, scaleZ_})
    connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, s](double) {
      if (updatingFields_) return;
      if (lockScale_ && (s == scaleX_ || s == scaleY_ || s == scaleZ_)) {
        updatingFields_ = true;
        for (auto* o : {scaleX_, scaleY_, scaleZ_}) o->setValue(s->value());
        updatingFields_ = false;
      }
      applyFields();
    });
  transformPages_->addWidget(buildHollowPage());
  transformPages_->addWidget(buildHolePage());
  transformPages_->addWidget(buildCopyPage());
  transformPages_->addWidget(buildCutPage());
  // arrange all the models: the gap, then in the middle of the plate or against its X (front) or Y (left) side
  auto* arr = new QWidget;
  auto* af = new QFormLayout(arr);
  af->setContentsMargins(14, 6, 14, 8);
  gap_ = dspin(0, 100, 1, 1);
  gap_->setValue(5);
  af->addRow(u8("arrange.gap"), gap_);
  const std::pair<const char*, Scene::ArrangeAlign> arrangeBtns[] = {{"transform.center", Scene::ArrangeAlign::Center},
                                                                     {"arrange.sideX", Scene::ArrangeAlign::XSide},
                                                                     {"arrange.sideY", Scene::ArrangeAlign::YSide}};
  for (const auto& [label, align] : arrangeBtns) {  // one under another: three in a row do not fit the panel
    auto* b = new QPushButton(u8(label));
    if (align == Scene::ArrangeAlign::Center) b->setObjectName("primary");
    connect(b, &QPushButton::clicked, this, [this, align = align] { autoArrange(align); });
    af->addRow(b);
  }
  transformPages_->addWidget(arr);
  return transformPages_;
}

void MainWindow::buildOverlays() {
  // tool parameters: a floating window in the corner of the 3D view, as in the reference
  floatPanel_ = new QFrame(view_);
  floatPanel_->setObjectName("floatPanel");
  floatPanel_->setFixedWidth(250);
  auto* fv = new QVBoxLayout(floatPanel_);
  fv->setContentsMargins(0, 0, 0, 6);
  fv->setSpacing(0);
  floatTitle_ = new QLabel;
  floatTitle_->setObjectName("section");
  floatTitle_->setContentsMargins(14, 10, 14, 2);
  fv->addWidget(floatTitle_);
  fv->addWidget(buildTransformPages());
  floatPanel_->hide();

  cube_ = new ViewCube(view_);
  connect(cube_, &ViewCube::faceClicked, this, [this](int preset) { view_->setPreset(preset); });
  connect(view_, &Viewport::cameraChanged, cube_, &ViewCube::setCamera);
  cube_->setCamera(view_->eyeDir(), view_->upDir());

  // layer slider: drag down to see the model as it will be at that layer
  layerPanel_ = new QWidget(view_);
  layerPanel_->setFixedWidth(static_cast<int>(std::lround(46 * theme::fontScale())) + 6);  // "20.00 mm" in the larger font
  auto* lp = new QVBoxLayout(layerPanel_);
  lp->setContentsMargins(0, 0, 0, 0);
  lp->setSpacing(4);
  layerNum_ = new QSpinBox;
  layerNum_->setButtonSymbols(QAbstractSpinBox::NoButtons);
  layerNum_->setAlignment(Qt::AlignHCenter);
  layerNum_->setKeyboardTracking(false);  // go to the layer on Enter, not on every digit
  layerNum_->setToolTip(u8("layer.enterNumber"));
  layerNum_->setObjectName("layerNum");
  layerMm_ = new QLabel;
  layerMm_->setObjectName("hud");
  layerMm_->setAlignment(Qt::AlignHCenter);
  layerSlider_ = new QSlider(Qt::Vertical);
  layerSlider_->setRange(1, 1);
  lp->addWidget(layerNum_);
  lp->addWidget(layerMm_);
  lp->addWidget(layerSlider_, 1, Qt::AlignHCenter);
  layerPanel_->hide();
  connect(layerSlider_, &QSlider::valueChanged, this, [this](int v) {
    const double h = state_.print.layerHeight;
    const bool whole = v >= layerSlider_->maximum();
    const QSignalBlocker block(layerNum_);
    layerNum_->setRange(layerSlider_->minimum(), layerSlider_->maximum());
    layerNum_->setValue(v);
    layerMm_->setText(u8("unit.mmValue").arg(v * h, 0, 'f', 2));
    view_->setClipHeight(whole ? -1.0 : v * h + 1e-4);
  });
  connect(layerNum_, qOverload<int>(&QSpinBox::valueChanged), layerSlider_, &QSlider::setValue);
  connect(layerNum_, &QSpinBox::editingFinished, view_, [this] {  // on Enter, back to the view: the arrows step layers again
    if (layerNum_->hasFocus()) view_->setFocus();
  });

  viewTools_ = new QWidget(view_);
  auto* vt = new QHBoxLayout(viewTools_);
  vt->setContentsMargins(0, 0, 0, 0);
  vt->setSpacing(4);
  shadowBtn_ = viewButton(Ico::ShadowView, u8("view.shaded.tip"), true);
  detailBtn_ = viewButton(Ico::DetailView, u8("view.detailed.tip"), true);
  connect(shadowBtn_, &QToolButton::clicked, this, [this] { runCommand("view.light.shadow"); });
  connect(detailBtn_, &QToolButton::clicked, this, [this] { runCommand("view.light.detail"); });
  vt->addWidget(shadowBtn_);
  vt->addWidget(detailBtn_);
  overhangBtn_ = viewButton(Ico::Overhang, u8("view.overhangs.tip"), true);
  connect(overhangBtn_, &QToolButton::clicked, this,
          [this](bool on) { runCommand(on ? "view.shade.overhangs" : "view.shade.standard"); });
  vt->addWidget(overhangBtn_);
  layersBtn_ = viewButton(Ico::Layers, u8("view.printLayers.tip"), true);
  connect(layersBtn_, &QToolButton::clicked, this, [this] { runCommand("view.layers"); });
  vt->addWidget(layersBtn_);
  auto* isoBtn = viewButton(Ico::Iso, u8("view.isometric.tip"));
  connect(isoBtn, &QToolButton::clicked, this, [this] { runCommand("view.iso"); });
  vt->addWidget(isoBtn);
  orthoBtn_ = viewButton(Ico::Persp, u8("view.projection.tip"));
  xrayBtn_ = viewButton(Ico::Xray, u8("view.xray.tip"), true);
  auto* home = viewButton(Ico::Home, u8("view.default.tip"));
  auto* fit = viewButton(Ico::Fit, u8("view.fitAll.tip"));
  for (auto* b : {orthoBtn_, xrayBtn_, home, fit}) vt->addWidget(b);
  {  // supports mode: what of the supports is shown, a column of tiles under the button (SupportSet::SupportView)
    const std::tuple<Ico, const char*, const char*> views[] = {
        {Ico::SupAll, "support.show.all.title", "support.show.all.tip"},
        {Ico::SupNoRaft, "support.show.noRaft.title", "support.show.noRaft.tip"},
        {Ico::SupTipsBases, "support.show.tipsBases.title", "support.show.tipsBases.tip"},
        {Ico::SupTips, "support.show.tips.title", "support.show.tips.tip"},
        {Ico::SupTipsMid, "support.show.tipsColumns.title", "support.show.tipsColumns.tip"},
        {Ico::SupContact, "support.show.contact.title", "support.show.contact.tip"},
        {Ico::SupLine, "support.show.lines.title", "support.show.lines.tip"}};
    supViewBtn_ = viewButton(Ico::SupAll, u8("support.show.tip"));
    supViewBtn_->setPopupMode(QToolButton::InstantPopup);
    supViewBtn_->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0; }");
    auto* menu = new QMenu(supViewBtn_);
    menu->setObjectName("supViewMenu");
    auto* col = new QWidget;
    auto* cl = new QVBoxLayout(col);
    cl->setContentsMargins(4, 4, 4, 4);
    cl->setSpacing(2);
    supViewGroup_ = new QButtonGroup(col);
    for (int v = 0; v < static_cast<int>(std::size(views)); ++v) {
      const auto& [ico, text, tip] = views[v];
      auto* b = new QToolButton;
      b->setIcon(makeIcon(ico, 26));
      b->setIconSize(QSize(26, 26));
      b->setText(u8(text));
      b->setToolTip(u8(tip));
      b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
      b->setCheckable(true);
      b->setChecked(v == SupportSet::ViewAll);
      b->setFixedWidth(92);
      supViewGroup_->addButton(b, v);
      cl->addWidget(b);
    }
    connect(supViewGroup_, &QButtonGroup::idClicked, this, [this, menu, views](int v) {
      supViewBtn_->setIcon(makeIcon(std::get<0>(views[v]), 18));
      view_->setSupportView(v);
      menu->close();
    });
    auto* wa = new QWidgetAction(menu);
    wa->setDefaultWidget(col);
    menu->addAction(wa);
    supViewBtn_->setMenu(menu);
    supViewBtn_->hide();
    vt->addWidget(supViewBtn_);
  }
  connect(orthoBtn_, &QToolButton::clicked, this, [this] { runCommand("view.projection"); });
  connect(xrayBtn_, &QToolButton::clicked, this, [this] { runCommand("view.xray"); });
  connect(home, &QToolButton::clicked, this, [this] { runCommand("view.default"); });
  connect(fit, &QToolButton::clicked, this, [this] { runCommand("view.fit"); });

  infoPanel_ = new QWidget(view_);
  infoPanel_->setAttribute(Qt::WA_TransparentForMouseEvents);
  auto* ig = new QGridLayout(infoPanel_);
  ig->setContentsMargins(0, 0, 0, 0);
  ig->setHorizontalSpacing(28);
  ig->setVerticalSpacing(3);
  struct Row {
    const char* label;
    QLabel** out;
  };
  const Row rows[] = {{"info.project", &ovProject_},   {"info.resin", &ovResin_},        {"info.layerHeight", &ovLayerH_},
                      {"info.layers", &ovLayers_},     {"info.exposure", &ovExposure_}, {"info.printTime", &ovTime_},
                      {"info.filmLoad", &ovLoad_}};
  int r = 0;
  for (const Row& row : rows) {
    auto* l = new QLabel(u8(row.label));
    l->setObjectName("hud");
    auto* v = new QLabel;
    v->setObjectName("hudValue");
    v->setAlignment(Qt::AlignRight);
    ig->addWidget(l, r, 0);
    ig->addWidget(v, r, 1);
    *row.out = v;
    ++r;
  }

  hudBanner_ = new QLabel(view_);
  hudBanner_->setObjectName("hudBanner");
  hudBanner_->setAttribute(Qt::WA_TransparentForMouseEvents);
  hudBanner_->hide();
  connect(view_, &Viewport::gizmoInfo, this, [this](const QString& t) {
    hudBanner_->setText(t);
    hudBanner_->setVisible(!t.isEmpty());
    layoutOverlays();
  });

  // results of background work (quick actions, start-up problems) appear here instead of in a dialog
  toast_ = new QLabel(view_);
  toast_->setObjectName("hudBanner");
  toast_->setTextFormat(Qt::RichText);
  toast_->setWordWrap(true);
  toast_->setAttribute(Qt::WA_TransparentForMouseEvents);
  toast_->hide();
  toastTimer_ = new QTimer(this);
  toastTimer_->setSingleShot(true);
  connect(toastTimer_, &QTimer::timeout, toast_, &QWidget::hide);

  view_->installEventFilter(this);
  for (QWidget* w : {static_cast<QWidget*>(floatPanel_), static_cast<QWidget*>(cube_), viewTools_, layerPanel_, infoPanel_,
                     static_cast<QWidget*>(hudBanner_), static_cast<QWidget*>(toast_)})
    w->raise();
}

void MainWindow::showToast(const QStringList& lines, bool ok) {
  QStringList html;
  for (const QString& l : lines) {
    QColor color = ok ? theme::color(theme::Text) : theme::signal(QColor("#f0b4b4"));
    if (l.startsWith(QString::fromUtf8("✔"))) color = theme::signal(QColor("#4cc38a"));
    else if (l.startsWith(QString::fromUtf8("✖"))) color = theme::signal(QColor("#e26a6a"));
    else if (l.startsWith(QString::fromUtf8("—"))) color = theme::color(theme::Muted);
    html << QString("<span style='color:%1'>%2</span>").arg(color.name(), l.toHtmlEscaped());
  }
  toast_->setMaximumWidth(std::max(300, view_->width() - 40));
  toast_->setText(html.join("<br>"));
  toast_->adjustSize();
  toast_->show();
  toast_->raise();
  layoutOverlays();
  toastTimer_->start(std::max(6000, 2500 * static_cast<int>(lines.size())));
}

void MainWindow::showProgress(const QString& text, int value, int maximum, std::function<void()> cancel) {
  cancelAction_ = std::move(cancel);
  if (busyDim_->isHidden()) QApplication::setOverrideCursor(Qt::BusyCursor);
  busyText_->setText(text);
  busyBar_->setRange(0, std::max(0, maximum));  // 0..0 is the busy indicator
  if (maximum > 0) busyBar_->setValue(std::clamp(value, 0, maximum));
  busyCancel_->setVisible(static_cast<bool>(cancelAction_));
  busyDim_->show();
  placeBusyCard();
}

void MainWindow::placeBusyCard() {
  if (!busyDim_ || busyDim_->isHidden()) return;
  busyDim_->setGeometry(stack_->rect());
  busyDim_->raise();
}

void MainWindow::warn(const QString& title, const QString& text) {
  if (skipClosePrompt_) {  // scripted: a message box would wait for a click that nobody makes
    qWarning("%s: %s", qPrintable(title), qPrintable(text));
    return;
  }
  QMessageBox::warning(this, title, text);
}

void MainWindow::hideProgress() {
  cancelAction_ = nullptr;
  if (!busyDim_->isHidden()) QApplication::restoreOverrideCursor();
  busyDim_->hide();
}

void MainWindow::runBusy(const QString& text, const std::function<void()>& work) {
  // another job's timer may change the scene while `work` reads it: then the old way, here
  if (busy_ || load_ || supportJob_ || meshJob_ || boolJob_ || quickRunning_) {
    work();
    return;
  }
  busy_ = true;
  QApplication::setOverrideCursor(Qt::WaitCursor);
  showProgress(text, 0, 0);
  std::future<void> done = std::async(std::launch::async, work);
  while (done.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready)
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
  hideProgress();
  QApplication::restoreOverrideCursor();
  busy_ = false;
  done.get();  // what `work` threw
}

void MainWindow::buildUi() {
  auto* root = new QWidget;
  root->setObjectName("root");
  setCentralWidget(root);
  auto* col = new QVBoxLayout(root);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  col->addWidget(buildTopBar());
  stack_ = new QStackedWidget;
  col->addWidget(stack_, 1);

  auto* prepare = new QWidget;
  auto* ph = new QHBoxLayout(prepare);
  ph->setContentsMargins(0, 0, 0, 0);
  ph->setSpacing(0);
  ph->addWidget(buildRail());
  auto* center = new QWidget;
  auto* cv = new QVBoxLayout(center);
  cv->setContentsMargins(0, 0, 0, 0);
  cv->setSpacing(0);
  toolbars_ = new QStackedWidget;
  toolbars_->setFixedHeight(62);
  toolbars_->addWidget(buildToolbar());
  toolbars_->addWidget(buildRepairToolbar());
  cv->addWidget(toolbars_);
  view_ = new Viewport(&scene_);
  cv->addWidget(view_, 1);
  cv->addWidget(buildPrinterBar());
  connect(view_, &Viewport::plateMenuRequested, this, &MainWindow::plateMenu);
  ph->addWidget(center, 1);
  ph->addWidget(buildRightPanel());
  stack_->addWidget(prepare);

  slicePage_ = new SlicePage(&scene_, &state_);
  stack_->addWidget(slicePage_);
  sitePage_ = new QWidget;
  constexpr int kEdge = 6;  // of the window, dragged to resize it: the web view would take the mouse there
  (new QVBoxLayout(sitePage_))->setContentsMargins(kEdge, 0, kEdge, 0);
  stack_->addWidget(sitePage_);
  connect(slicePage_, &SlicePage::openInManager, this, &MainWindow::openInManager);
  handTimer_ = new QTimer(this);
  handTimer_->setSingleShot(true);
  handTimer_->setInterval(kHandOverMs);
  connect(handTimer_, &QTimer::timeout, this, &MainWindow::showHandedFile);
  connect(slicePage_, &SlicePage::finished, this, [this] { refreshStatus(); });  // the film load of the new slice
  loadTimer_ = new QTimer(this);
  loadTimer_->setSingleShot(true);
  loadTimer_->setInterval(kLoadDelayMs);
  connect(loadTimer_, &QTimer::timeout, this, &MainWindow::startLoadEstimate);
  connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {  // a running estimate stops instead of being waited for
    if (loadCancel_) *loadCancel_ = true;
  });

  buildOverlays();

  // status bar
  sbSel_ = new QLabel;
  sbFit_ = new QLabel;
  sbVerts_ = new QLabel;
  sbTris_ = new QLabel;
  sbVolume_ = new QLabel;
  // a long job: a card over the dimmed work area, seen at once (a bar in the status bar looked like a hang)
  constexpr int kBusyCardWidth = 420;
  constexpr int kBusyDimAlpha = 120;
  busyDim_ = new QWidget(stack_);
  busyDim_->setAutoFillBackground(true);  // a style sheet background is not drawn over the GL view
  QPalette dim = busyDim_->palette();
  dim.setColor(QPalette::Window, QColor(0, 0, 0, kBusyDimAlpha));
  busyDim_->setPalette(dim);
  auto* card = new QFrame;
  card->setObjectName("floatPanel");
  card->setFixedWidth(kBusyCardWidth);
  (new QGridLayout(busyDim_))->addWidget(card, 0, 0, Qt::AlignCenter);
  auto* bv = new QVBoxLayout(card);
  bv->setContentsMargins(18, 14, 18, 14);
  bv->setSpacing(10);
  busyText_ = new QLabel;
  busyText_->setObjectName("section");
  busyText_->setWordWrap(true);
  busyBar_ = new QProgressBar;
  busyBar_->setObjectName("bigProgress");
  busyCancel_ = new QPushButton(u8("common.abort"));
  connect(busyCancel_, &QPushButton::clicked, this, [this] {
    if (cancelAction_) cancelAction_();
  });
  bv->addWidget(busyText_);
  bv->addWidget(busyBar_);
  bv->addWidget(busyCancel_, 0, Qt::AlignRight);
  busyDim_->hide();
  statusBar()->addWidget(sbSel_);
  statusBar()->addWidget(sbFit_);
  for (auto* l : {sbVerts_, sbTris_, sbVolume_}) statusBar()->addPermanentWidget(l);
  statusBar()->setSizeGripEnabled(false);
  hideProgress();

  printerChanged();
  buildCommands();
  qApp->installEventFilter(this);  // the mouse buttons bound to commands, wherever in the window they are pressed

  // wiring
  connect(modes_, &QTabBar::currentChanged, this, [this](int i) {
    rightStack_->setCurrentIndex(i == kModeSupports ? 1 : i == kModeRepair ? 2 : 0);
    if (auto* rl = qobject_cast<QVBoxLayout*>(rightStack_->parentWidget()->layout())) {  // the supports page needs its height
      rl->setStretchFactor(list_, i == kModeSupports ? 1 : 3);
      rl->setStretchFactor(rightStack_, i == kModeSupports ? 5 : 2);
    }
    toolbars_->setCurrentIndex(i == kModeRepair ? 1 : 0);
    view_->setSupportEdit(i == kModeSupports);
    sliceBtn_->parentWidget()->setVisible(i != kModeSupports);
    // the chosen look of the supports is for their mode only: elsewhere they are shown whole
    supViewBtn_->setVisible(i == kModeSupports);
    view_->setSupportView(i == kModeSupports ? supViewGroup_->checkedId() : SupportSet::ViewAll);
    layoutOverlays();
    prepareSupportTarget();
    if (i != kModePrepare && panel_ != ToolPanel::None) setPanel(ToolPanel::None);
    if (i == kModeSlice) {
      showSlicePage();
      if (!scripted_) slicePage_->sliceIfStale();  // opening the tab slices what changed, without saving
    } else if (i == kModeManager) {
      showManagerSite();
    } else {
      stack_->setCurrentIndex(0);
    }
    refreshRepairPanel();
  });
  connect(stack_, &QStackedWidget::currentChanged, this, [this](int) { updatePrepareActions(); });
  updatePrepareActions();
  connect(list_, &QListWidget::itemSelectionChanged, this, [this] {
    if (updatingList_) return;
    std::vector<int> rows;
    for (auto* it : list_->selectedItems()) rows.push_back(list_->row(it));
    std::sort(rows.begin(), rows.end());
    // the item the user just clicked becomes the primary one (last in the list)
    const int cur = list_->currentRow();
    auto at = std::find(rows.begin(), rows.end(), cur);
    if (at != rows.end()) std::rotate(at, at + 1, rows.end());
    scene_.setSelection(rows);
  });
  connect(list_, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
    const int i = list_->row(it);
    if (i < 0 || i >= scene_.count()) return;
    const bool vis = it->checkState() == Qt::Checked;
    if (scene_.at(i).visible == vis) return;
    scene_.pushUndo();
    scene_.at(i).visible = vis;
    scene_.touch(i);
  });
  connect(slicePage_, &SlicePage::profileChanged, this, [this] {
    refreshProfiles();
    refreshStatus();
  });
  connect(slicePage_, &SlicePage::progressChanged, this, [this](int done, int total, double elapsed) {
    if (done >= total) return showProgress(u8("slice.writing"), 0, 0, nullptr);  // hundreds of MB take a while
    const double left = done > 0 ? elapsed * (total - done) / done : 0.0;
    showProgress(u8("slice.statusLeft").arg(done).arg(total).arg(left, 0, 'f', 0), done, total,
                 [this] { slicePage_->cancelRunning(); });
  });
  connect(slicePage_, &SlicePage::busyChanged, this, [this](bool busy) {
    if (busy) {  // seen at once, and the estimate of the film load leaves the cores to the slice, which gives it exactly
      loadTimer_->stop();
      if (loadCancel_) *loadCancel_ = true;
      return showProgress(u8("slice.preparing"), 0, 0, [this] { slicePage_->cancelRunning(); });
    }
    hideProgress();
    if (!slicePage_->filmLoad() && liveKgf_ < 0 && hasModels()) loadTimer_->start();
  });
  setTool(Viewport::Tool::None);
}

void MainWindow::setProjectName(const QString& name) {
  projectName_ = name;
  if (ovProject_) ovProject_->setText(shownProjectName());
}

QString MainWindow::shownProjectName() const {
  const QString n = projectName_.isEmpty() ? u8("project.untitled") : projectName_;
  return QFontMetrics(ovProject_->font()).elidedText(n, Qt::ElideMiddle, 190);
}

void MainWindow::setTool(Viewport::Tool t) {
  tool_ = t;
  panel_ = ToolPanel::None;
  view_->setHoleEdit(false);
  view_->setCopyGhosts({}, 0);  // leaving copying drops its preview
  view_->setTool(t);
  // the buttons form an exclusive group: checking one unchecks the others
  (t == Viewport::Tool::Move     ? moveBtn_
   : t == Viewport::Tool::Rotate ? rotBtn_
   : t == Viewport::Tool::Scale  ? sclBtn_
                                 : selectBtn_)
      ->setChecked(true);
  const int page = t == Viewport::Tool::Move ? 0 : t == Viewport::Tool::Rotate ? 1 : t == Viewport::Tool::Scale ? 2 : -1;
  if (page >= 0) showToolPage(page, page == 0 ? u8("transform.move") : page == 1 ? u8("transform.rotate") : u8("transform.scale"));
  updateFloatPanel();
}

void MainWindow::showToolPage(int page, const QString& title) {
  transformPages_->setCurrentIndex(page);
  // only the visible page sizes the floating window
  for (int i = 0; i < transformPages_->count(); ++i)
    transformPages_->widget(i)->setSizePolicy(i == page ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                                              i == page ? QSizePolicy::Preferred : QSizePolicy::Ignored);
  floatTitle_->setText(title);
}

void MainWindow::setPanel(ToolPanel p) {
  setTool(Viewport::Tool::None);
  panel_ = p;
  view_->setHoleEdit(p == ToolPanel::Hole);
  if (p == ToolPanel::Hollow) showToolPage(kPageHollow, u8("tool.hollow"));
  if (p == ToolPanel::Hole) showToolPage(kPageHole, u8("tool.hole"));
  if (p == ToolPanel::Copy) showToolPage(kPageCopy, u8("copy.title"));
  if (p == ToolPanel::Cut) showToolPage(kPageCut, u8("cut.title"));
  if (p == ToolPanel::Arrange) showToolPage(kPageArrange, u8("tool.arrange"));
  refreshToolPanels();
  updateFloatPanel();
}

void MainWindow::togglePanel(ToolPanel p) {
  if (modes_->currentIndex() != kModePrepare) modes_->setCurrentIndex(kModePrepare);
  setPanel(panel_ == p ? ToolPanel::None : p);
}

void MainWindow::updateFloatPanel() {
  const bool show = panel_ != ToolPanel::None || (tool_ != Viewport::Tool::None && scene_.selectedCount() > 0);
  floatPanel_->setVisible(show);
  if (show) {
    // a page just switched asks for a new layout by a posted event: run it first, or the size is the old tool's
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    floatPanel_->adjustSize();
  }
  layoutOverlays();
}

void MainWindow::layoutOverlays() {
  if (!view_) return;
  const int W = view_->width(), H = view_->height();
  if (setupDim_) setupDim_->setGeometry(0, 0, W, H);
  placeBusyCard();
  floatPanel_->move(12, 12);
  cube_->move(W - cube_->width() - 10, 10);
  viewTools_->adjustSize();
  viewTools_->move(cube_->x() - viewTools_->width() - 10, 14);
  const int ly = cube_->y() + cube_->height() + 10;
  layerPanel_->setGeometry(W - layerPanel_->width() - 14, ly, layerPanel_->width(), std::max(80, H - ly - 14));
  infoPanel_->layout()->invalidate();  // the longest value decides the width: re-measure before sizing
  infoPanel_->layout()->activate();
  infoPanel_->adjustSize();
  infoPanel_->move(14, H - infoPanel_->height() - 12);
  hudBanner_->adjustSize();
  hudBanner_->move((W - hudBanner_->width()) / 2, 12);
  if (toast_->isVisible()) {
    toast_->adjustSize();
    toast_->move((W - toast_->width()) / 2, hudBanner_->isVisible() ? 52 : 12);
  }
}

void MainWindow::layoutEmptyHint() {
  if (!emptyHint_) return;
  emptyHint_->setGeometry(8, 0, list_->viewport()->width() - 16, list_->viewport()->height());
  emptyHint_->setVisible(scene_.count() == 0);
}

void MainWindow::updateMaxButton() {
  if (!maxBtn_) return;
  maxBtn_->setIcon(makeIcon(filled_ ? Ico::Restore : Ico::Maximize, 16));
  maxBtn_->setToolTip(u8(filled_ ? "window.restore" : "window.maximize"));
}

void MainWindow::toggleMaximize() {
  if (isMaximized() || isFullScreen()) showNormal();
  if (filled_) {
    filled_ = false;
    setGeometry(restore_);
  } else {
    restore_ = geometry();
    setGeometry(screen()->availableGeometry());
    filled_ = true;
  }
  updateMaxButton();
}

// Resizing or moving the window by hand ends the "maximised" state.
void MainWindow::resizeEvent(QResizeEvent* e) {
  QMainWindow::resizeEvent(e);
  const QSize d = geometry().size() - screen()->availableGeometry().size();
  if (filled_ && std::abs(d.width()) + std::abs(d.height()) > 2) {
    filled_ = false;
    updateMaxButton();
  }
}

void MainWindow::moveEvent(QMoveEvent* e) {
  QMainWindow::moveEvent(e);
  if (filled_ && (geometry().topLeft() - screen()->availableGeometry().topLeft()).manhattanLength() > 2) {
    filled_ = false;
    updateMaxButton();
  }
}

#ifdef _WIN32
bool MainWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
  if (type != "windows_generic_MSG") return false;
  const MSG* msg = static_cast<const MSG*>(message);
  if (msg->message == WM_NCCALCSIZE && msg->wParam) {  // no non-client area: the whole window is ours
    *result = 0;
    return true;
  }
  if (msg->message == WM_NCACTIVATE) {  // activation changes; lParam -1: without drawing the system frame over ours
    *result = DefWindowProcW(msg->hwnd, msg->message, msg->wParam, -1);
    return true;
  }
  if (msg->message == WM_NCLBUTTONDBLCLK && msg->wParam == HTCAPTION) {  // double click on the bar
    toggleMaximize();
    *result = 0;
    return true;
  }
  if (msg->message != WM_NCHITTEST) return false;
  const qreal dpr = devicePixelRatioF();
  const QPoint p = mapFromGlobal(QPoint(qRound(GET_X_LPARAM(msg->lParam) / dpr), qRound(GET_Y_LPARAM(msg->lParam) / dpr)));
  if (const int hit = frameHit(p)) {
    *result = hit;
    return true;
  }
  return false;
}

// What the point `p` of the window is for the system: a side or corner of the resize border, the caption (the empty
// parts of the top bar and the title drag the window), or 0 for the rest. A window that fills the screen has neither.
int MainWindow::frameHit(const QPoint& p) const {
  if (filled_) return 0;
  const int b = 6;
  const bool l = p.x() < b, r = p.x() >= width() - b, t = p.y() < b, d = p.y() >= height() - b;
  const int hit = t && l ? HTTOPLEFT : t && r ? HTTOPRIGHT : d && l ? HTBOTTOMLEFT : d && r ? HTBOTTOMRIGHT
                  : l ? HTLEFT : r ? HTRIGHT : t ? HTTOP : d ? HTBOTTOM : 0;
  if (hit) return hit;
  if (topBar_) {
    const QPoint q = topBar_->mapFrom(this, p);
    if (topBar_->rect().contains(q)) {
      const QWidget* w = topBar_->childAt(q);
      if (!w || qobject_cast<const QLabel*>(w)) return HTCAPTION;
    }
  }
  return 0;
}

// A frameless Qt window has no sizing border style; without it Windows ignores resize hit-test results.
void MainWindow::showEvent(QShowEvent* e) {
  QMainWindow::showEvent(e);
  if (styled_) return;
  styled_ = true;
  const HWND h = reinterpret_cast<HWND>(winId());
  SetWindowLongPtrW(h, GWL_STYLE, (GetWindowLongPtrW(h, GWL_STYLE) | WS_THICKFRAME | WS_MINIMIZEBOX) & ~static_cast<LONG_PTR>(WS_MAXIMIZEBOX));
  SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

QString MainWindow::windowSelfCheck() {
  const HWND h = reinterpret_cast<HWND>(winId());
  QStringList out;
  const LONG_PTR st = GetWindowLongPtrW(h, GWL_STYLE);
  out << QString("thickframe=%1 caption=%2 maxbox=%3").arg((st & WS_THICKFRAME) != 0).arg((st & WS_CAPTION) == WS_CAPTION).arg((st & WS_MAXIMIZEBOX) != 0);
  RECT wr, cr;
  GetWindowRect(h, &wr);
  GetClientRect(h, &cr);
  out << QString("window %1x%2, client %3x%4").arg(wr.right - wr.left).arg(wr.bottom - wr.top).arg(cr.right).arg(cr.bottom);
  auto hit = [&](int x, int y) { return static_cast<long>(SendMessageW(h, WM_NCHITTEST, 0, MAKELPARAM(x, y))); };
  const int L = wr.left, T = wr.top, R = wr.right, B = wr.bottom;
  out << QString("hit: left edge=%1 (expect %2), bottom-right=%3 (%4), top edge=%5 (%6), top bar empty=%7 (%8), toolbar=%9")
             .arg(hit(L + 2, (T + B) / 2)).arg(HTLEFT).arg(hit(R - 2, B - 2)).arg(HTBOTTOMRIGHT).arg(hit((L + R) / 2, T + 2))
             .arg(HTTOP).arg(hit(L + 330, T + 18)).arg(HTCAPTION).arg(hit(L + 100, T + 80));
  toggleMaximize();
  QCoreApplication::processEvents();
  GetWindowRect(h, &wr);
  GetClientRect(h, &cr);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
  POINT tl{0, 0};
  ClientToScreen(h, &tl);
  out << QString("maximised: window (%1,%2)-(%3,%4), client at (%5,%6) size %7x%8, work area (%9,%10)-(%11,%12), dpi %13")
             .arg(wr.left).arg(wr.top).arg(wr.right).arg(wr.bottom).arg(tl.x).arg(tl.y).arg(cr.right).arg(cr.bottom)
             .arg(mi.rcWork.left).arg(mi.rcWork.top).arg(mi.rcWork.right).arg(mi.rcWork.bottom).arg(GetDpiForWindow(h));
  const bool inside = wr.left >= mi.rcWork.left && wr.top >= mi.rcWork.top && wr.right <= mi.rcWork.right && wr.bottom <= mi.rcWork.bottom;
  out << QString("window exactly on the work area: %1, never outside it: %2, button shows restore: %3")
             .arg(wr.left == mi.rcWork.left && wr.top == mi.rcWork.top && wr.right == mi.rcWork.right && wr.bottom == mi.rcWork.bottom)
             .arg(inside).arg(filled_);
  toggleMaximize();
  GetWindowRect(h, &wr);
  out << QString("restored: %1x%2, back to the old size: %3").arg(wr.right - wr.left).arg(wr.bottom - wr.top).arg(!filled_);
  return out.join('\n');
}
#endif

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
  // Up / Down and PageUp / PageDown step the layer slider of the 3D view wherever the focus is in the window, but in a
  // field or a list, which take these keys themselves
  if (e->type() == QEvent::KeyPress && layerPanel_ && layerPanel_->isVisible()) {
    const auto* k = static_cast<QKeyEvent*>(e);
    QWidget* f = QApplication::focusWidget();
    const bool stepKey = (k->key() == Qt::Key_Up || k->key() == Qt::Key_Down || k->key() == Qt::Key_PageUp ||
                          k->key() == Qt::Key_PageDown) && (k->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier;
    const bool typing = qobject_cast<QAbstractSpinBox*>(f) || qobject_cast<QLineEdit*>(f) || qobject_cast<QTextEdit*>(f) ||
                        qobject_cast<QPlainTextEdit*>(f) || qobject_cast<QComboBox*>(f) || qobject_cast<QAbstractItemView*>(f);
    if (stepKey && !typing && o == (f ? static_cast<QObject*>(f) : this) && f != layerSlider_ &&
        (!f || f->window() == this)) {
      QCoreApplication::sendEvent(layerSlider_, e);
      return true;
    }
  }
  // a side button of the mouse anywhere in this window: the command it is bound to (see mouseKey)
  if (e->type() == QEvent::MouseButtonPress && o->isWidgetType() && static_cast<QWidget*>(o)->window() == this)
    if (const QKeySequence s = mouseShortcut(static_cast<QMouseEvent*>(e)); !s.isEmpty())
      for (const Cmd& c : cmds_)
        if (c.act->isEnabled() && c.act->shortcut() == s) {
          c.act->trigger();
          return true;
        }
  if (o == topBar_ && e->type() == QEvent::MouseButtonDblClick && !topBar_->childAt(static_cast<QMouseEvent*>(e)->position().toPoint())) {
    toggleMaximize();
    return true;
  }
#ifdef _WIN32
  // A left press on the resize border or the free top bar is answered by the hit test (nativeEvent) and never comes
  // here. One that does was let through as a plain click (as after the web view of the manager tab appeared, until
  // the window was minimised or maximised): the system move or size starts from here then.
  if (e->type() == QEvent::MouseButtonPress && o->isWidgetType() && static_cast<QWidget*>(o)->window() == this &&
      static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton)
    if (const int hit = frameHit(mapFromGlobal(static_cast<QMouseEvent*>(e)->globalPosition().toPoint()))) {
      ReleaseCapture();
      // SC_SIZE takes the side as WMSZ_LEFT..WMSZ_BOTTOMRIGHT, in the order of HTLEFT..HTBOTTOMRIGHT
      const WPARAM cmd = hit == HTCAPTION ? SC_MOVE | HTCAPTION : SC_SIZE | static_cast<WPARAM>(hit - HTLEFT + WMSZ_LEFT);
      SendMessageW(reinterpret_cast<HWND>(winId()), WM_SYSCOMMAND, cmd, 0);
      return true;
    }
#endif
#ifndef _WIN32
  if (o == topBar_ && e->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton &&
      !filled_ && !topBar_->childAt(static_cast<QMouseEvent*>(e)->position().toPoint())) {
    if (windowHandle()) windowHandle()->startSystemMove();
    return true;
  }
#endif
  if (o == view_ && e->type() == QEvent::Resize) layoutOverlays();
  if (e->type() == QEvent::Enter || e->type() == QEvent::Leave) {  // operations of a hovered profile row
    const QVariant ops = o->property("ops");
    if (ops.isValid())
      if (auto* w = qobject_cast<QWidget*>(ops.value<QObject*>())) w->setVisible(e->type() == QEvent::Enter);
  }
  if (list_ && o == list_->viewport()) {
    if (e->type() == QEvent::Resize) layoutEmptyHint();
    if (e->type() == QEvent::MouseButtonDblClick && scene_.count() == 0) {
      runCommand("file.open");
      return true;
    }
  }
  return QMainWindow::eventFilter(o, e);
}

// --------------------------------------------------------------------------- commands and shortcuts

QAction* MainWindow::addCmd(QMenu* menu, const QString& group, const QString& id, const QString& title,
                            const QString& def, std::function<void()> fn, bool prepareOnly, bool checkable) {
  auto* a = new QAction(title, this);
  a->setCheckable(checkable);
  a->setShortcutContext(Qt::WindowShortcut);
  const QKeySequence defSeq = QKeySequence::fromString(def, QKeySequence::PortableText);
  const QSettings s = appSettings();
  const QString key = "shortcuts/" + id;
  a->setShortcut(s.contains(key) ? QKeySequence::fromString(s.value(key).toString(), QKeySequence::PortableText) : defSeq);
  connect(a, &QAction::triggered, this, [fn] { fn(); });
  addAction(a);
  if (menu) menu->addAction(a);
  Cmd c;
  c.id = id;
  c.title = title;
  c.group = group;
  c.def = defSeq;
  c.act = a;
  c.prepareOnly = prepareOnly;
  cmds_.push_back(std::move(c));
  return a;
}

void MainWindow::buildCommands() {
  const QString gFile = u8("menu.file"), gEdit = u8("menu.edit"), gModel = u8("menu.model"), gView = u8("menu.view"),
                gQuick = u8("menu.quick"), gHelp = u8("menu.help"), gSupport = u8("mode.supports"),
                gSettings = u8("menu.settings");
  QMenu* mFile = hamburger_->addMenu(gFile);
  QMenu* mEdit = hamburger_->addMenu(gEdit);
  QMenu* mModel = hamburger_->addMenu(gModel);
  QMenu* mView = hamburger_->addMenu(gView);
  QMenu* mQuick = hamburger_->addMenu(gQuick);
  QMenu* mSettings = hamburger_->addMenu(gSettings);
  QMenu* mHelp = hamburger_->addMenu(gHelp);

  auto need = [this] {
    if (scene_.selectedCount() > 0) return true;
    statusBar()->showMessage(u8("common.selectModel"), 4000);
    return false;
  };
  auto syncView = [this] {
    orthoBtn_->setIcon(makeIcon(view_->ortho() ? Ico::Ortho : Ico::Persp, 18));  // the icon says which projection is on
    xrayBtn_->setChecked(view_->xray());
    for (const Cmd& c : cmds_)
      if (c.id == "view.xray") c.act->setChecked(view_->xray());
  };

  // File
  addCmd(mFile, gFile, "file.new", u8("project.new"), "Ctrl+N", [this] { newProject(); });
  addCmd(mFile, gFile, "file.openProject", u8("project.openDots"), "", [this] {
    const QString p = QFileDialog::getOpenFileName(this, u8("project.open"), state_.lastDir, u8("project.filter"));
    if (!p.isEmpty()) loadModels({p});
  }, false);
  addCmd(mFile, gFile, "file.save", u8("project.save"), "Ctrl+S", [this] { saveProject(false); }, false);
  addCmd(mFile, gFile, "file.saveAs", u8("project.saveAs"), "", [this] { saveProject(true); }, false);
  mFile->addSeparator();
  addCmd(mFile, gFile, "file.open", u8("file.openModels"), "Ctrl+O", [this] { openFiles(); });
  addCmd(mFile, gFile, "file.openFolder", u8("file.openFolder"), "Ctrl+Shift+O", [this] { openFolder(); });
  addCmd(mFile, gFile, "file.export", u8("export.stlDots"), "Ctrl+E", [this] { exportStl(StlExport::All); });
  addCmd(mFile, gFile, "file.exportSelected", u8("export.selectedOne"), {},
         [this] { exportStl(StlExport::Selected); });
  addCmd(mFile, gFile, "file.exportEach", u8("export.separateDots"), {},
         [this] { exportStl(StlExport::Each); });
  addCmd(mFile, gFile, "file.exportLychee", u8("export.lycheeDots"), {}, [this] { exportLychee(); });
  addCmd(mFile, gFile, "support.importLychee", u8("support.importLycheeDots"), "",
         [this] { importLycheeSupports(); }, false);
  addCmd(mFile, gFile, "calib.matrix", u8("calibration.menu"), "", [this] { calibrationDialog(); }, false);
  mFile->addSeparator();
  addCmd(mFile, gFile, "printer.add", u8("printers.addDots"), "", [this] { addPrinterToList(); }, false);
  addCmd(mFile, gFile, "printer.settings", u8("printer.params"), "", [this] {
    PrinterDialog dlg(state_, this);
    if (dlg.exec() == QDialog::Accepted) printerChanged();
  }, false);
  addCmd(mFile, gFile, "file.slice", u8("mode.slice"), "Ctrl+Shift+S",
         [this] {
           if (stack_->currentWidget() != slicePage_) modes_->setCurrentIndex(kModeSlice);
           else if (!slicePage_->running()) slicePage_->startSlice();
         },
         false);

  // Edit
  addCmd(mEdit, gEdit, "edit.undo", u8("edit.undo"), "Ctrl+Z", [this] {
    if (supportBusy()) return;
    toast_->hide();
    if (!scene_.undo()) statusBar()->showMessage(u8("edit.nothingToUndo"), 3000);
  });
  addCmd(mEdit, gEdit, "edit.redo", u8("edit.redo"), "Ctrl+Y", [this] {
    if (supportBusy()) return;
    toast_->hide();
    if (!scene_.redo()) statusBar()->showMessage(u8("edit.nothingToRedo"), 3000);
  });
  mEdit->addSeparator();
  addCmd(mEdit, gEdit, "edit.copy", u8("edit.copy"), "Ctrl+C", [this, need] {
    if (!need()) return;
    scene_.copySelection();
    statusBar()->showMessage(u8("edit.copied").arg(scene_.selectedCount()), 3000);
  });
  addCmd(mEdit, gEdit, "edit.paste", u8("edit.paste"), "Ctrl+V", [this] { pasteModels(); });
  addCmd(mEdit, gEdit, "edit.copyDialog", u8("edit.copyArray"), "Ctrl+Shift+C",
         [this] { togglePanel(ToolPanel::Copy); });
  addCmd(mEdit, gEdit, "edit.duplicate", u8("edit.duplicate"), "", [this, need] {
    if (need()) scene_.duplicateSelected();
  });
  addCmd(mEdit, gEdit, "edit.delete", u8("common.delete"), "Delete", [this, need] {
    if (view_->supportEdit()) {  // placing supports: Delete is for the picked supports, never for the model
      deletePickedSupports();
      return;
    }
    if (need() && !supportBusy()) scene_.removeSelected();
  });
  addCmd(mEdit, gEdit, "edit.selectAll", u8("edit.selectAll"), "Ctrl+A", [this] {
    if (view_->supportEdit()) view_->selectAllSupports();  // editing supports: all of them
    else scene_.selectAll();
  });
  mEdit->addSeparator();
  addCmd(mEdit, gEdit, "plate.add", u8("plate.add"), "", [this] { scene_.addPlate(); });
  addCmd(mEdit, gEdit, "plate.next", u8("plate.next"), "Ctrl+PgDown",
         [this] {
           if (!supportBusy()) scene_.setCurrentPlate((scene_.currentPlate() + 1) % scene_.plateCount());
         });
  addCmd(mEdit, gEdit, "plate.prev", u8("plate.previous"), "Ctrl+PgUp", [this] {
    if (!supportBusy()) scene_.setCurrentPlate((scene_.currentPlate() + scene_.plateCount() - 1) % scene_.plateCount());
  });
  addCmd(mEdit, gEdit, "plate.moveNext", u8("plate.moveToNext"), "", [this, need] {
    if (!need() || supportBusy()) return;
    if (scene_.plateCount() < 2) {  // the only plate: a second one is made for the models
      scene_.addPlate();
      scene_.setCurrentPlate(0);
    }
    scene_.moveSelectedToPlate((scene_.currentPlate() + 1) % scene_.plateCount());
  });
  addCmd(mEdit, gEdit, "plate.remove", u8("plate.deleteCurrent"), "", [this] {
    if (!supportBusy()) scene_.removePlate(scene_.currentPlate());
  });

  // Model
  addCmd(mModel, gModel, "tool.select", u8("edit.selection"), "", [this] { setTool(Viewport::Tool::None); });
  addCmd(mModel, gModel, "tf.move", u8("transform.move"), "Ctrl+M", [this] { setTool(Viewport::Tool::Move); });
  addCmd(mModel, gModel, "tf.center", u8("transform.centerSelected"), "", [this, need] {
    if (need()) centerSelection();
  });
  addCmd(mModel, gModel, "tf.rotate",u8("transform.rotate"), "Ctrl+R", [this] { setTool(Viewport::Tool::Rotate); });
  addCmd(mModel, gModel, "tf.scale", u8("transform.scale"), "Ctrl+Alt+S", [this] { setTool(Viewport::Tool::Scale); });
  addCmd(mModel, gModel, "tf.mirror", u8("transform.mirrorX"), "Ctrl+I", [this, need] {
    if (need()) scene_.mirrorSelected();
  });
  addCmd(mModel, gModel, "model.cut", u8("model.cutDots"), "Ctrl+Shift+X", [this, need] {
    if (need()) togglePanel(ToolPanel::Cut);
  });
  for (const auto& [id, op, title] : {std::tuple<const char*, rs::BoolOp, QString>{"model.union", rs::BoolOp::Union, u8("model.unionSelected")},
                                      {"model.subtract", rs::BoolOp::Difference, u8("model.subtractRest")},
                                      {"model.intersect", rs::BoolOp::Intersection, u8("model.keepCommon")}})
    addCmd(mModel, gModel, id, title, "", [this, op = op] {
      runBooleanJob(op);
    });
  addCmd(mModel, gModel, "model.split", u8("model.split"), "", [this, need] {
    if (!need()) return;
    scene_.beginBatch();
    int made = 0, models = 0;
    const std::vector<int> rows = scene_.selection();
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {  // from the end: the rows before stay where they are
      const int n = scene_.splitModel(*it);
      if (n > 1) {
        made += n;
        ++models;
      }
    }
    scene_.endBatch();
    const QString line = made ? u8("model.splitDone").arg(models).arg(made)
                              : u8("model.splitNothing");
    showToast({line}, made > 0);
    statusBar()->showMessage(line, 5000);
  });
  // Auto-orientation: each selected model turned about its own place the way rs::autoOrient finds best for a resin
  // print (less to support, a smaller largest layer, a lower print); copies of one mesh share the work.
  addCmd(mModel, gModel, "model.autoOrient", u8("model.autoOrient"), "", [this, need] {
    if (!need()) return;
    rs::OrientOptions o;
    if (supPreset_)
      if (const rs::AutoSupportPreset* p = supportCat_.preset(supPreset_->currentData().toString().toStdString()))
        o.overhangAngle = p->ignoreOverhangUnder;
    const std::vector<int> rows = scene_.selection();
    std::map<const rs::Mesh*, rs::OrientResult> found;
    for (int i : rows)
      if (scene_.at(i).local) found[scene_.at(i).local.get()];
    runBusy(u8("model.autoOrient.running"), [&] {
      for (auto& [mesh, r] : found) r = rs::autoOrient(*mesh, o);
    });
    std::vector<std::pair<int, rs::OrientResult>> turns;
    for (int i : rows) {
      const auto f = scene_.at(i).local ? found.find(scene_.at(i).local.get()) : found.end();
      if (f != found.end() && f->second.turned) turns.push_back({i, f->second});
    }
    if (turns.empty()) {
      showToast({u8("model.autoOrient.kept")}, true);
      statusBar()->showMessage(u8("model.autoOrient.kept"), 5000);
      return;
    }
    scene_.pushUndo();
    rs::OrientScore before, after;
    for (const auto& [i, r] : turns) {
      ModelItem& m = scene_.at(i);
      Scene::rotateItem(m, r.rotation, m.pl.position);
      scene_.touch(i);
      before.supportArea += r.before.supportArea;
      after.supportArea += r.after.supportArea;
      before.maxSection += r.before.maxSection;
      after.maxSection += r.after.maxSection;
      before.height = std::max(before.height, r.before.height);
      after.height = std::max(after.height, r.after.height);
    }
    const QString line = u8("model.autoOrient.done")
                              .arg(static_cast<int>(turns.size()))
                              .arg(before.supportArea, 0, 'f', 0)
                              .arg(after.supportArea, 0, 'f', 0)
                              .arg(before.maxSection, 0, 'f', 0)
                              .arg(after.maxSection, 0, 'f', 0)
                              .arg(before.height, 0, 'f', 1)
                              .arg(after.height, 0, 'f', 1);
    showToast({line}, true);
    statusBar()->showMessage(line, 8000);
  });
  addCmd(mModel, gModel, "model.replace", u8("model.replaceDots"), "", [this, need] {
    if (!need()) return;
    const int i = scene_.selected();
    const QString path = QFileDialog::getOpenFileName(this, u8("model.replace"), state_.lastDir,
                                                      u8("file.filter.model").arg(RS_MODEL_GLOBS));
    if (path.isEmpty() || i < 0 || i >= scene_.count()) return;
    state_.lastDir = QFileInfo(path).absolutePath();
    rs::Mesh mesh;
    std::string err;
    bool ok = false;
    runBusy(u8("model.loading"), [&] { ok = rs::loadMesh(path.toStdString(), mesh, err); });
    if (!ok || mesh.empty()) {
      warn(u8("model.openFailed"), QString::fromStdString(err));
      return;
    }
    const bool had = scene_.at(i).supports != nullptr;
    const int gone = scene_.replaceMesh(i, std::move(mesh), QFileInfo(path).completeBaseName(), QFileInfo(path).fileName());
    QString line = u8("model.replaced");
    if (had) line += gone ? u8("model.replacedRemoved").arg(gone) : u8("model.replacedAllKept");
    showToast({line}, gone == 0);
    statusBar()->showMessage(line, 6000);
  });
  addCmd(mModel, gModel, "tf.align", u8("transform.toPlatform"), "Ctrl+F", [this, need] {
    if (need()) scene_.dropSelectedToPlatform();
  });
  addCmd(mModel, gModel, "tf.centerPlatform", u8("transform.toPlatformCenter"), "", [this, need] {
    if (!need()) return;
    scene_.pushUndo();
    double ax0, ay0, ax1, ay1;
    state_.printer.usableArea(ax0, ay0, ax1, ay1);
    for (int i : scene_.selection()) {
      scene_.at(i).pl.position.x = (ax0 + ax1) / 2;
      scene_.at(i).pl.position.y = (ay0 + ay1) / 2;
      scene_.touch(i);
    }
  });
  mModel->addSeparator();
  addCmd(mModel, gModel, "tf.hide", u8("view.hideSelected"), "H", [this, need] {
    if (need()) scene_.setSelectedVisible(false);
  });
  addCmd(mModel, gModel, "tf.showAll", u8("view.showAll"), "Alt+H", [this] { scene_.showAll(); });
  addCmd(mModel, gModel, "tf.arrange", u8("arrange.auto"), "Shift+A", [this] { autoArrange(); });
  addCmd(mModel, gModel, "tf.arrangePanel", u8("arrange.dots"), "", [this] { togglePanel(ToolPanel::Arrange); });
  addCmd(mModel, gModel, "tf.arrangeX", u8("arrange.autoX"), "",
         [this] { autoArrange(Scene::ArrangeAlign::XSide); });
  addCmd(mModel, gModel, "tf.arrangeY", u8("arrange.autoY"), "",
         [this] { autoArrange(Scene::ArrangeAlign::YSide); });
  if (auto* pm = findChild<QMenu*>("primitiveMenu")) {
    mModel->addSeparator();
    mModel->addMenu(pm);
  }

  // Quick actions
  addCmd(mQuick, gQuick, "quick.run", u8("quick.run"), "Ctrl+D", [this] { runQuickActions(); });
  addCmd(mQuick, gQuick, "quick.settings", u8("quick.settings"), "", [this] { editQuickActions(); });
  addCmd(mQuick, gQuick, "quick.next", u8("quick.nextProfile"), "Ctrl+Shift+D", [this] {
    quick_.current = (quick_.current + 1) % static_cast<int>(quick_.profiles.size());
    QString err;
    quick_.save(&err);
    statusBar()->showMessage(u8("quick.profileIs").arg(quick_.active().name), 5000);
  });
  addCmd(mQuick, gQuick, "quick.log", u8("quick.log"), "", [this] {
    if (lastJournal_.isEmpty()) statusBar()->showMessage(u8("quick.notRunYet"), 4000);
    else showToast(lastJournal_);
  }, false);

  // Supports
  auto* mSupport = new QMenu(gSupport, hamburger_);
  hamburger_->insertMenu(mView->menuAction(), mSupport);
  addCmd(mSupport, gSupport, "support.mode", u8("support.mode"), "", [this] { modes_->setCurrentIndex(kModeSupports); });
  addCmd(mSupport, gSupport, "support.auto", u8("support.autoSelected"), "",
         [this] { runAutoSupports(); });
  // Олежка: the placement learned on our Lychee projects, points and sizes as people put them
  addCmd(mSupport, gSupport, "support.oleg", u8("support.oleg.tip"), "", [this] {
    const int i = supPreset_->findData(QStringLiteral("oleg"));
    if (i < 0) {  // a supports file of the user's own without it
      statusBar()->showMessage(u8("support.oleg.missing"), 4000);
      return;
    }
    supPreset_->setCurrentIndex(i);
    runAutoSupports();
  });
  addCmd(mSupport, gSupport, "support.mirrorX", u8("support.mirror.leftRight.tip"), "",
         [this] { supMirror_[0]->toggle(); });
  addCmd(mSupport, gSupport, "support.mirrorY", u8("support.mirror.frontBack.tip"), "",
         [this] { supMirror_[1]->toggle(); });
  addCmd(mSupport, gSupport, "support.braces", u8("support.braces.add"), "Alt+B",
         [this] { bracesCommand(true); });
  addCmd(mSupport, gSupport, "support.merge", u8("support.joinToOneBase"), "Alt+N",
         [this] { mergePickedSupports(); });
  addCmd(mSupport, gSupport, "support.bracesOff", u8("support.braces.remove"), "", [this] { bracesCommand(false); });
  addCmd(mSupport, gSupport, "support.realign", u8("support.baseUnderTips"), "Alt+V",
         [this] { realignPickedSupports(); });
  addCmd(mSupport, gSupport, "support.raft", u8("support.raft.add"), "", [this] { raftCommand(true); });
  addCmd(mSupport, gSupport, "support.raftOff", u8("support.raft.remove"), "", [this] { raftCommand(false); });
  addCmd(mSupport, gSupport, "support.clear", u8("support.deleteFromModels"), "", [this] {
    const int n = scene_.clearSupports(supportTargets());
    statusBar()->showMessage(n ? u8("support.deletedFrom").arg(n) : u8("support.none"), 4000);
  });

  // Repair, hollowing, drain holes
  const QString gTools = u8("repair.menu");
  auto* mTools = new QMenu(gTools, hamburger_);
  hamburger_->insertMenu(mView->menuAction(), mTools);
  rs::RepairOptions holesOnly, orientOnly, shellsOnly;
  orientOnly.closeHoles = false;
  shellsOnly.orient = shellsOnly.closeHoles = false;
  shellsOnly.removeExcess = true;
  addCmd(mTools, gTools, "repair.mode", u8("repair.mode"), "", [this] { modes_->setCurrentIndex(kModeRepair); });
  addCmd(mTools, gTools, "repair.detect", u8("repair.findErrors"), "",
         [this] { runMeshJob(MeshAction::Check); });
  addCmd(mTools, gTools, "repair.basic", u8("repair.basic"), "",
         [this] { runMeshJob(MeshAction::Repair); });
  addCmd(mTools, gTools, "repair.holes", u8("repair.closeHoles"), "", [this, holesOnly] { runMeshJob(MeshAction::Repair, holesOnly); });
  addCmd(mTools, gTools, "repair.orient", u8("repair.fixNormals"), "",
         [this, orientOnly] { runMeshJob(MeshAction::Repair, orientOnly); });
  addCmd(mTools, gTools, "repair.shells", u8("repair.removeShells"), "",
         [this, shellsOnly] { runMeshJob(MeshAction::Repair, shellsOnly); });
  addCmd(mTools, gTools, "repair.extended", u8("repair.extended"), "",
         [this] { runMeshJob(MeshAction::Repair, extendedRepairOptions()); });
  addCmd(mTools, gTools, "repair.wrap", u8("repair.wrap"), "", [this] { runMeshJob(MeshAction::Wrap); });
  mTools->addSeparator();
  addCmd(mTools, gTools, "hollow.panel", u8("hollow.dots"), "", [this] { togglePanel(ToolPanel::Hollow); });
  addCmd(mTools, gTools, "hollow.run", u8("hollow.make"), "",
         [this] { runMeshJob(MeshAction::Hollow); });
  addCmd(mTools, gTools, "hollow.remove", u8("hollow.remove"), "", [this] { removeHollow(); });
  addCmd(mTools, gTools, "hole.panel", u8("hole.dots"), "", [this] { togglePanel(ToolPanel::Hole); });
  addCmd(mTools, gTools, "hole.clear", u8("hole.removeFrom"), "", [this] {
    const int n = scene_.clearHoles(supportTargets());
    statusBar()->showMessage(n ? u8("hole.removedFrom").arg(n) : u8("hole.none"), 4000);
  });

  // View
  measureAct_ = addCmd(mView, gView, "measure.mode", u8("ruler.menu"), "M",
                       [this] { view_->setMeasure(measureAct_->isChecked()); }, false, true);
  addCmd(mView, gView, "measure.clear", u8("ruler.clear"), "", [this] { view_->clearMeasurements(); }, false);
  dimsAct_ = addCmd(mView, gView, "measure.dims", u8("view.showSizes"), "",
                    [this] {
                      view_->setShowDimensions(dimsAct_->isChecked());
                      appSettings().setValue("view/dimensions", dimsAct_->isChecked());
                    },
                    false, true);
  addCmd(mView, gView, "view.default", u8("view.default"), "Shift+V", [this] { view_->setPreset(0); }, false);
  addCmd(mView, gView, "view.front", u8("view.front"), "Shift+F", [this] { view_->setPreset(2); }, false);
  addCmd(mView, gView, "view.back", u8("view.back"), "Shift+B", [this] { view_->setPreset(4); }, false);
  addCmd(mView, gView, "view.left", u8("view.left"), "Shift+L", [this] { view_->setPreset(3); }, false);
  addCmd(mView, gView, "view.right", u8("view.right"), "Shift+R", [this] { view_->setPreset(5); }, false);
  addCmd(mView, gView, "view.top", u8("view.top"), "Shift+T", [this] { view_->setPreset(1); }, false);
  addCmd(mView, gView, "view.bottom", u8("view.bottom"), "Shift+G", [this] { view_->setPreset(6); }, false);
  mView->addSeparator();
  addCmd(mView, gView, "view.projection", u8("view.projection"), "Shift+P", [this, syncView] {
    view_->setOrtho(!view_->ortho());
    syncView();
  });
  addCmd(mView, gView, "view.iso", u8("view.isometric"), "Shift+I", [this, syncView] {
    view_->setPreset(7);
    view_->setOrtho(true);
    syncView();
  }, false);
  {
    // the light: always one of the two, as in the reference
    auto setLight = [this](Viewport::Light l) {
      view_->setLight(l);
      shadowBtn_->setChecked(l == Viewport::Light::Shadow);
      detailBtn_->setChecked(l == Viewport::Light::Detail);
      for (const Cmd& c : cmds_) {
        if (c.id == "view.light.shadow") c.act->setChecked(l == Viewport::Light::Shadow);
        if (c.id == "view.light.detail") c.act->setChecked(l == Viewport::Light::Detail);
      }
      appSettings().setValue("view/light", static_cast<int>(l));
    };
    mView->addSeparator();
    addCmd(mView, gView, "view.light.shadow", u8("view.shaded"), "Alt+L",
           [setLight] { setLight(Viewport::Light::Shadow); }, false, true);
    addCmd(mView, gView, "view.light.detail", u8("view.detailed"), "",
           [setLight] { setLight(Viewport::Light::Detail); }, false, true);
    setLight(appSettings().value("view/light", 1).toInt() == 2 ? Viewport::Light::Detail : Viewport::Light::Shadow);
  }
  {
    // the shader: the same actions in the View menu and on the button of the printer bar
    mView->addSeparator();
    auto* menu = new QMenu(shadingBtn_);
    auto* group = new QActionGroup(this);
    const struct {
      const char* id;
      const char* title;
      Viewport::Shading mode;
    } modes[] = {{"view.shade.standard", "shader.standard", Viewport::Shading::Standard},
                 {"view.shade.edges", "shader.edges", Viewport::Shading::Edges},
                 {"view.shade.wire", "shader.wire", Viewport::Shading::Wire},
                 {"view.shade.overhangs", "shader.overhangs", Viewport::Shading::Overhangs}};
    const int saved = appSettings().value("view/shading", 0).toInt();
    for (const auto& m : modes) {
      const auto mode = m.mode;
      QAction* a = addCmd(mView, gView, m.id, u8(m.title), "", [this, mode] {
        view_->setShading(mode);
        appSettings().setValue("view/shading", static_cast<int>(mode));
        overhangBtn_->setChecked(mode == Viewport::Shading::Overhangs);
        if (mode == Viewport::Shading::Overhangs)
          statusBar()->showMessage(u8("shader.overhangs.tip"), 6000);
      }, false, true);
      group->addAction(a);
      menu->addAction(a);
      if (static_cast<int>(mode) == saved) {
        a->setChecked(true);
        view_->setShading(mode);
        overhangBtn_->setChecked(mode == Viewport::Shading::Overhangs);
      }
    }
    shadingBtn_->setMenu(menu);

    const bool layers = appSettings().value("view/layers", true).toBool();
    view_->setShowLayers(layers);
    layersBtn_->setChecked(layers);
    QAction* layersAct = addCmd(mView, gView, "view.layers", u8("view.printLayers"), "", [this] {
      const bool on = !appSettings().value("view/layers", true).toBool();
      view_->setShowLayers(on);
      layersBtn_->setChecked(on);
      for (const Cmd& c : cmds_)
        if (c.id == "view.layers") c.act->setChecked(on);
      appSettings().setValue("view/layers", on);
    }, false, true);
    layersAct->setChecked(layers);

    const bool hideRaft = appSettings().value("view/hideRaftBelow", true).toBool();
    view_->setAutoHideRaft(hideRaft);
    QAction* raftAct = addCmd(mView, gView, "view.hideRaftBelow", u8("view.hideRaftBelow"), "", [this] {
      const bool on = !view_->autoHideRaft();
      view_->setAutoHideRaft(on);
      for (const Cmd& c : cmds_)
        if (c.id == "view.hideRaftBelow") c.act->setChecked(on);
      appSettings().setValue("view/hideRaftBelow", on);
    }, false, true);
    raftAct->setChecked(hideRaft);

    const bool free = appSettings().value("view/freeOverlap", true).toBool();
    view_->setFreeOverlap(free);
    overlapBtn_->setChecked(free);
    QAction* overlap = addCmd(mView, gView, "view.overlap", u8("overlap.title"), "", [this] {
      const bool on = !view_->freeOverlap();
      view_->setFreeOverlap(on);
      overlapBtn_->setChecked(on);
      for (const Cmd& c : cmds_)
        if (c.id == "view.overlap") c.act->setChecked(on);
      appSettings().setValue("view/freeOverlap", on);
      showToast({on ? u8("overlap.on") : u8("overlap.off")});
    }, false, true);
    overlap->setChecked(free);
    connect(overlapBtn_, &QToolButton::clicked, this, [this] { runCommand("view.overlap"); });
    mView->addSeparator();
  }
  addCmd(mView, gView, "view.xray", u8("view.xray"), "Alt+Z", [this, syncView] {
    view_->setXray(!view_->xray());
    syncView();
  }, true, true);
  addCmd(mView, gView, "view.fit", u8("view.fitAll"), "Ctrl+Space", [this] { view_->fitAll(); });

  // Help
  addCmd(mSettings, gSettings, "settings.general", u8("settings.general"), "", [this] {
    GeneralSettingsDialog(state_, this).exec();
    showManager();
    refreshStatus();  // the texts with colours of their own, if the theme is another one now
    refreshRepairPanel();
  }, false);
  addCmd(mSettings, gSettings, "help.shortcuts", u8("settings.shortcuts"), "F1", [this] { editShortcuts(); }, false);
  addCmd(mSettings, gSettings, "setup.wizard", u8("settings.wizard"), "", [this] { runSetupWizard(); }, false);
  // the language takes effect on the next start (every window builds its texts once); both names stay readable
  auto* mLang = new QMenu(this);  // opens from the globe button of the title bar
  langBtn_->setMenu(mLang);
  auto* langGroup = new QActionGroup(mLang);
  for (const auto& [code, name] : lang::available()) {
    QAction* a = mLang->addAction(name);
    a->setCheckable(true);
    a->setChecked(lang::code() == code);
    langGroup->addAction(a);
    connect(a, &QAction::triggered, this, [this, code = code] {
      if (code == lang::code()) return;
      appSettings().setValue("ui/language", code);
      const auto answer = QMessageBox::question(
          this, lang::tr("lang.title"),
          lang::tr("lang.restart"));
      if (answer != QMessageBox::Yes) return;
      skipClosePrompt_ = true;
      QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
      close();
    });
  }
  // on the title bar now; the command stays for a shortcut
  addCmd(nullptr, gHelp, "help.feedback", u8("feedback.menu"), "", [this] { sendFeedback(); }, false);
  addCmd(mHelp, gHelp, "help.update", u8("update.menu"), "", [this] { upd::check(this, upd::savedChannel(), false); }, false);
  addCmd(mHelp, gHelp, "help.about", u8("about.menu"), "", [this] { showAbout(); }, false);

  // Buttons run the command they are named after.
  for (const auto& [w, id] : tips_) {
    auto* b = qobject_cast<QAbstractButton*>(w);
    if (!b) continue;
    for (const Cmd& c : cmds_)
      if (c.id == id) connect(b, &QAbstractButton::clicked, c.act, [act = c.act] { act->trigger(); });
  }
  refreshTooltips();
  showManager();
}

// What depends on the print manager chosen in the settings; only the own one has a site.
void MainWindow::showManager() {
  slicePage_->showManager();
  const bool own = sx::manager() == sx::Manager::Own;
  if (modes_->currentIndex() == kModeManager) own ? showManagerSite() : modes_->setCurrentIndex(kModePrepare);
  modes_->setTabVisible(kModeManager, own);
}

void MainWindow::showManagerSite() {
  stack_->setCurrentWidget(sitePage_);
  if (modes_->currentIndex() != kModeManager) return modes_->setCurrentIndex(kModeManager);
  if (!handing_) openSite();
}

void MainWindow::openSite() {
  ScaleXClient client(sx::loadAddress());
  const QUrl url(client.address().base());
  const QList<QNetworkCookie> cookies = client.network()->cookieJar()->cookiesForUrl(url);  // the access of this PC to the site
  QByteArray key = url.toEncoded();
  for (const QNetworkCookie& c : cookies) key += ' ' + c.name() + '=' + c.value();
  if (site_ && key == siteKey_) return;  // the page stays as it was left
  siteKey_ = key;

  while (QLayoutItem* it = sitePage_->layout()->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  auto* wait = new QLabel(u8("manager.page.opening"));  // the web view is a black area until its page is there
  wait->setAlignment(Qt::AlignCenter);
  sitePage_->layout()->addWidget(wait);
  site_ = new WebPane;
  site_->hide();
  sitePage_->layout()->addWidget(site_);
  site_->loaded = [this, wait] {
    wait->hide();
    site_->show();
  };
  site_->taken = [this] { showHandedFile(); };
  site_->failed = [this, url, wait](const QString& reason) {
    wait->hide();
    site_->hide();
    siteKey_.clear();  // the next opening of the tab tries again
    auto* box = static_cast<QVBoxLayout*>(sitePage_->layout());
    auto* text = new QLabel(reason);
    text->setWordWrap(true);
    text->setAlignment(Qt::AlignCenter);
    auto* browser = new QPushButton(u8("manager.site"));
    connect(browser, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(url); });
    box->addStretch();
    box->addWidget(text);
    box->addWidget(browser, 0, Qt::AlignHCenter);
    box->addStretch();
    showHandedFile();
  };
  site_->open(url, cookies);
}

// As if the person dropped the file on the site: it opens its own send dialog ("Массовая отправка") with it. The names
// are of the site's app.js; a page without them yet (still loading, or asking for access) is waited for.
// The composition for the warehouse is handled as the site does it for CHITUBOX (its slicer-import.js): one that leaves
// nothing to decide is stored, unless the file name has another already; any other is filled in for the person to check.
static const char* const kHandOver = R"((async () => {
  const [name, plate] = %2;
  const turn = window.resinSlicerTurn = {};
  while (typeof openBulkUploadDialog !== 'function' || !hasSuccessfulPrinterSnapshot || bulkUploadRunning) {
    await new Promise(next => setTimeout(next, 300));
    if (window.resinSlicerTurn !== turn) return;  // another file was sent meanwhile
  }
  try {
    const answer = await fetch('%1', { cache: 'no-store' });
    if (!answer.ok) throw new Error('HTTP ' + answer.status);
    const file = new File([await answer.blob()], name);
    openBulkUploadDialog(file);
    fetch('%1').catch(() => {});  // the slicer shows the page now
    const site = globalThis.ScaleXSlicer, note = document.querySelector('#bulk-slicer-import');
    if (!site || !note || !plate.warehouse) return;

    const found = Object.keys(plate).filter(context => plate[context].found);
    const context = found[0] || 'warehouse';
    let review = found.length > 0;
    const original = { ...site };
    Object.assign(site, {
      clear() {  // another file was picked in the dialog
        Object.assign(site, original);
        note.hidden = true;
        original.clear();
      },
      seedCounts: (target, where, counts) =>
        review && target.source === 'bulk' && target.fileName === name && plate[where]?.found ? { ...plate[where].counts } : counts,
      requiresReview: source => source === 'bulk' && review,
      confirmed: source => { if (source === 'bulk') review = false; }
    });
    note.textContent = 'Resin Slicer: ' + plate[context].text;
    note.hidden = false;
    if (!found.length) return;
    uploadCompositionContexts.bulk = context;
    if (found.length > 1 || !plate[context].complete) return;

    const headers = { 'X-Warehouse-Context': context };
    const counts = Object.entries(plate[context].counts);
    const catalog = await api('/api/warehouse', { headers, cache: 'no-store' });
    const stored = (catalog.ctbMappings || []).find(item => item.normalizedName === normalizeCtbCompositionName(name));
    if (stored) {
      const list = pairs => JSON.stringify(pairs.map(([id, n]) => [String(id), Number(n)]).sort((a, b) => a[0].localeCompare(b[0])));
      review = Boolean(stored.articleQuantities?.length) ||
        list((stored.componentQuantities || []).map(part => [part.componentId, part.quantity])) !== list(counts);
      return;
    }
    if (bulkUploadSelectedFile !== file) return;
    await api('/api/warehouse/ctb-mappings?assign_history=false', {
      method: 'PUT', headers: { ...headers, 'Content-Type': 'application/json' },
      body: JSON.stringify({ file_name: name, component_quantities: counts.map(([component_id, quantity]) => ({ component_id, quantity })) })
    });
    review = false;
    await refreshCtbCompositionStatus('bulk');
  } catch (error) {
    fetch('%1').catch(() => {});
    showToast('Resin Slicer: ' + error.message);
  }
})();)";

void MainWindow::openInManager(const QString& file, const QString& name, const QStringList& models) {
  handing_ = true;
  showProgress(u8("manager.page.opening"), 0, 0);
  handTimer_->start();
  openSite();
  delete plateParts_;  // a file sent before this one
  plateParts_ = new ScaleXClient(sx::loadAddress(), this);
  plateParts_->fetchComponents([this, file, name, models](const QVector<QJsonObject>& parts, const QString& error) {
    QJsonObject plate = models.isEmpty() || !error.isEmpty() ? QJsonObject() : sx::compositionForSite(models, parts);
    if (!error.isEmpty())  // the file can be sent without it
      plate["warehouse"] = QJsonObject{{"found", false}, {"text", u8("scalex.warehouseUnavailable").arg(error)}};
    const QByteArray given = QJsonDocument(QJsonArray{name, plate}).toJson(QJsonDocument::Compact);
    site_->giveFile(file, QString::fromUtf8(kHandOver).arg(QLatin1String(WebPane::kFileUrl), QString::fromUtf8(given)));
  });
}

void MainWindow::showHandedFile() {
  if (!handing_) return;
  handTimer_->stop();
  hideProgress();
  showManagerSite();
  handing_ = false;  // only now: opening the tab must not load the page anew
}

void MainWindow::refreshTooltips() {
  for (const auto& [w, id] : tips_)
    for (const Cmd& c : cmds_)
      if (c.id == id) {
        const QString k = c.act->shortcut().toString(QKeySequence::NativeText);
        w->setToolTip(k.isEmpty() ? c.title : c.title + " (" + k + ")");
      }
}

void MainWindow::updatePrepareActions() {
  const bool prepare = stack_->currentIndex() == 0;
  for (const Cmd& c : cmds_)
    if (c.prepareOnly) c.act->setEnabled(prepare);
}

void MainWindow::editShortcuts() {
  std::vector<ShortcutRow> rows;
  for (const Cmd& c : cmds_) rows.push_back({c.id, c.title, c.group, c.def, c.act->shortcut()});
  ShortcutsDialog dlg(std::move(rows), this);
  if (dlg.exec() != QDialog::Accepted) return;
  QSettings s = appSettings();
  for (const ShortcutRow& r : dlg.rows())
    for (const Cmd& c : cmds_)
      if (c.id == r.id) {
        c.act->setShortcut(r.cur);
        const QString key = "shortcuts/" + r.id;
        if (r.cur == c.def) s.remove(key);
        else s.setValue(key, r.cur.toString(QKeySequence::PortableText));
      }
  refreshTooltips();
}

void MainWindow::showAbout() {
  const QString text =
      u8("about.html")
          .replace("#8a8f98", theme::color(theme::Muted).name())
          .arg(QString(RS_VERSION), QString(RS_GIT_REV), QString::fromLatin1(__DATE__), QString::fromLatin1(qVersion()),
               QString::fromLatin1(state_.printer.format == rs::FileFormat::Ctb5 ? "CTB v5" : "Goo v5.1"))
          .arg(state_.catalog.entries().size());
  QMessageBox::about(this, u8("about.title"), text);
}

std::vector<std::pair<QString, QString>> sizeItems(const rs::SupportCatalog& cat);

// The sizes and auto-support presets of a Lychee settings backup into the catalog: those with an id we have replace
// it, the others are added.
void mergeLycheeSupports(rs::SupportCatalog& cat, const rs::LycheeSupportSettings& l) {
  for (const rs::SupportSize& z : l.sizes) {
    rs::SupportSize* e = const_cast<rs::SupportSize*>(cat.size(z.id));
    if (e) *e = z;
    else cat.sizes.push_back(z);
  }
  for (const rs::AutoSupportPreset& p : l.presets) {
    rs::AutoSupportPreset* e = const_cast<rs::AutoSupportPreset*>(cat.preset(p.id));
    if (e) *e = p;
    else cat.presets.push_back(p);
  }
}

// Settings > Backup of Lychee (.lyx): its support sizes and auto-support presets join ours, and the file is kept in the
// data folder so that they come in at every start (importing again replaces it). What was edited here in those sizes
// and presets gives way to the imported values.
void MainWindow::importLycheeSupports() {
  const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  const QString start = QDir(docs).exists("Lychee Slicer") ? QDir(docs).filePath("Lychee Slicer") : docs;
  const QString path = QFileDialog::getOpenFileName(this, u8("lychee.title"), start,
                                                    u8("lychee.filter"));
  if (path.isEmpty()) return;
  rs::LycheeSupportSettings l;
  std::string err;
  if (!rs::loadLycheeSettings(path.toStdString(), l, err)) {
    QMessageBox::warning(this, u8("lychee.importTitle"), u8("lychee.notRead").arg(QString::fromStdString(err)));
    return;
  }
  const QString dir = QDir(userDataDir()).filePath("supports"), kept = QDir(dir).filePath("lychee.lyx");
  QDir().mkpath(dir);
  if (QFileInfo(path).absoluteFilePath() != QFileInfo(kept).absoluteFilePath()) {
    QFile::remove(kept);
    if (!QFile::copy(path, kept))
      QMessageBox::warning(this, u8("lychee.importTitle"), u8("lychee.copyFailed").arg(kept));
  }
  QSettings st = appSettings();
  for (const rs::SupportSize& z : l.sizes) st.remove("supports/size/" + QString::fromStdString(z.id));
  for (const rs::AutoSupportPreset& p : l.presets) st.remove("supports/preset/" + QString::fromStdString(p.id));
  if (!l.favorites.empty()) {
    QStringList fav;
    for (const std::string& id : l.favorites) fav << QString::fromStdString(id);
    st.setValue("supports/favorites/size", fav);
  }
  mergeLycheeSupports(supportCat_, l);
  mergeLycheeSupports(supportCatDefault_, l);  // the imported values are what "reset" goes back to
  // the lists show them now
  auto refill = [](QComboBox* c, const std::vector<std::pair<QString, QString>>& items) {
    const QString cur = c->currentData().toString();
    {
      QSignalBlocker b(c);
      c->clear();
      for (const auto& [name, id] : items) c->addItem(name, id);
      c->setCurrentIndex(std::max(0, c->findData(cur)));
    }
    emit c->currentIndexChanged(c->currentIndex());
    if (c->count() > 0) emit c->model()->dataChanged(c->model()->index(0, 0), c->model()->index(c->count() - 1, 0));  // the chips
  };
  const std::vector<std::pair<QString, QString>> sizes = sizeItems(supportCat_);
  std::vector<std::pair<QString, QString>> presets;
  for (const rs::AutoSupportPreset& p : supportCat_.presets) presets.push_back({QString::fromStdString(p.name), QString::fromStdString(p.id)});
  refill(supSize_, sizes);
  refill(supPreset_, presets);
  QString line = u8("lychee.imported").arg(l.sizes.size()).arg(l.presets.size());
  if (!l.notRound.empty()) {
    QStringList names;
    for (const std::string& n : l.notRound) names << QString::fromStdString(n);
    line += "\n" + u8("lychee.roundShapes").arg(names.join(", "));
  }
  QMessageBox::information(this, u8("lychee.importTitle"), line);
}

// A letter to the author, written here and sent from the user's own mail program (nothing leaves without them
// pressing Send there). The address and the tag that starts its subject come from feedback/feedback.json.
void MainWindow::sendFeedback() {
  QFile f(QDir(QCoreApplication::applicationDirPath()).filePath("feedback/feedback.json"));
  const QJsonObject cfg = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
  const QString email = cfg["email"].toString().trimmed(), tag = cfg["subjectTag"].toString().trimmed();
  if (!email.contains('@')) {
    QMessageBox::warning(this, u8("window.feedback"), u8("feedback.noAddress").arg(f.fileName()));
    return;
  }
  QDialog d(this);
  d.setWindowTitle(u8("window.feedback"));
  auto* v = new QVBoxLayout(&d);
  auto* subject = new QLineEdit(&d);
  subject->setPlaceholderText(u8("feedback.subject"));
  auto* body = new QPlainTextEdit(&d);
  body->setPlaceholderText(u8("feedback.placeholder"));
  auto* info = new QCheckBox(u8("feedback.attachVersion"), &d);
  info->setChecked(true);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &d);
  buttons->addButton(u8("feedback.write"), QDialogButtonBox::AcceptRole);
  connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  v->addWidget(new QLabel(u8("feedback.willOpen"), &d));
  v->addWidget(subject);
  v->addWidget(body, 1);
  v->addWidget(info);
  v->addWidget(buttons);
  d.resize(520, 360);
  if (d.exec() != QDialog::Accepted) return;
  QString text = body->toPlainText();
  if (info->isChecked())
    text += QString("\n\n--\nResin Slicer %1 (%2) · Qt %3 · %4")
                .arg(QString(RS_VERSION), QString(RS_GIT_REV), QString::fromLatin1(qVersion()), QSysInfo::prettyProductName());
  QUrlQuery q;
  q.addQueryItem("subject", (tag.isEmpty() ? QString() : tag + ' ') + subject->text().trimmed());
  q.addQueryItem("body", text);
  QUrl url("mailto:" + email);
  url.setQuery(q.query(QUrl::FullyEncoded), QUrl::StrictMode);
  if (!QDesktopServices::openUrl(url))
    QMessageBox::information(this, u8("window.feedback"), u8("feedback.mailFailed").arg(email, tag));
}

// The whole selection moves as one group: the middle of its bounds goes to the middle of the plate.
void MainWindow::centerSelection() {
  const rs::Box b = scene_.selectionBox();
  if (!b.valid()) return;
  double ax0, ay0, ax1, ay1;  // to the middle of the usable part of the plate
  state_.printer.usableArea(ax0, ay0, ax1, ay1);
  const rs::Vec3 c = b.center();
  const double dx = (ax0 + ax1) / 2 - c.x, dy = (ay0 + ay1) / 2 - c.y;
  if (std::fabs(dx) > 1e-9 || std::fabs(dy) > 1e-9) scene_.translateSelected({dx, dy, 0});
}

void MainWindow::newProject() {
  scene_.clearAll();
  setProjectName({});
  projectPath_.clear();
  if (stack_->currentIndex() != 0) modes_->setCurrentIndex(kModePrepare);
  statusBar()->showMessage(u8("project.cleared"), 5000);
}

void MainWindow::pasteModels() {
  if (!scene_.hasClipboard()) {
    statusBar()->showMessage(u8("edit.clipboardEmpty"), 4000);
    return;
  }
  scene_.paste();
}

// --------------------------------------------------------------------------- copying

QWidget* MainWindow::buildCopyPage() {
  QSettings s = appSettings();
  auto* page = new QWidget;
  auto* v = new QVBoxLayout(page);
  v->setContentsMargins(14, 6, 14, 8);
  v->setSpacing(6);

  copySum_ = new QSpinBox;
  copySum_->setRange(1, 100000);
  copyMode_ = new QComboBox;
  copyMode_->addItem(u8("copy.array"));
  copyMode_->addItem(u8("copy.fillPlate"));
  auto* top = new QFormLayout;
  top->setContentsMargins(0, 0, 0, 0);
  top->addRow(u8("copy.copies"), copySum_);
  top->addRow(u8("copy.mode"), copyMode_);
  v->addLayout(top);

  copyStack_ = new QStackedWidget;
  copyNx_ = new QSpinBox;
  copyNy_ = new QSpinBox;
  for (auto* b : {copyNx_, copyNy_}) b->setRange(1, 5000);
  copyNx_->setValue(s.value("copy/nx", 2).toInt());
  copyNy_->setValue(s.value("copy/ny", 2).toInt());
  copyDx_ = dspin(-5000, 5000, 0.1, 2, u8("unit.mm"));
  copyDy_ = dspin(-5000, 5000, 0.1, 2, u8("unit.mm"));
  copyDx_->setValue(s.value("copy/dx", 0.5).toDouble());
  copyDy_->setValue(s.value("copy/dy", 0.5).toDouble());
  auto* arr = new QWidget;
  auto* ag = new QGridLayout(arr);
  ag->setContentsMargins(0, 0, 0, 0);
  ag->addWidget(new QLabel(u8("copy.count")), 0, 1, Qt::AlignHCenter);
  ag->addWidget(new QLabel(u8("copy.gap")), 0, 2, Qt::AlignHCenter);
  auto* xl = new QLabel("X");
  auto* yl = new QLabel("Y");
  xl->setObjectName("axisX");
  yl->setObjectName("axisY");
  ag->addWidget(xl, 1, 0);
  ag->addWidget(copyNx_, 1, 1);
  ag->addWidget(copyDx_, 1, 2);
  ag->addWidget(yl, 2, 0);
  ag->addWidget(copyNy_, 2, 1);
  ag->addWidget(copyDy_, 2, 2);
  copyStack_->addWidget(arr);

  copyGap_ = dspin(0, 500, 0.5, 2, u8("unit.mm"));
  copyMargin_ = dspin(0, 500, 0.5, 2, u8("unit.mm"));
  copyGap_->setValue(s.value("copy/fgap", 2.0).toDouble());
  copyMargin_->setValue(s.value("copy/fmargin", 5.0).toDouble());
  auto* fill = new QWidget;
  auto* ff = new QFormLayout(fill);
  ff->setContentsMargins(0, 0, 0, 0);
  ff->addRow(u8("copy.copiesGap"), copyGap_);
  ff->addRow(u8("copy.plateMargin"), copyMargin_);
  copyStack_->addWidget(fill);
  v->addWidget(copyStack_);

  copyNote_ = new QLabel;
  copyNote_->setObjectName("muted");
  copyNote_->setWordWrap(true);
  copyNote_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  // room for the longest note kept always, so the panel does not jump as the selection or the note changes
  constexpr int kNoteLines = 3;
  copyNote_->setFixedHeight(copyNote_->fontMetrics().lineSpacing() * kNoteLines);
  v->addWidget(copyNote_);
  copyApply_ = new QPushButton(u8("common.apply"));
  copyApply_->setObjectName("primary");
  auto* cancel = new QPushButton(u8("common.cancel"));
  auto* buttons = new QHBoxLayout;
  buttons->addWidget(copyApply_);
  buttons->addWidget(cancel);
  v->addLayout(buttons);

  connect(copyApply_, &QPushButton::clicked, this, &MainWindow::applyCopy);
  connect(cancel, &QPushButton::clicked, this, [this] { setPanel(ToolPanel::None); });
  connect(copySum_, &QSpinBox::editingFinished, this, [this] { copySumEdited_ = true; });
  connect(copySum_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
    if (copySum_->isEnabled()) refreshCopyPanel();
  });
  connect(copyMode_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    copyStack_->setCurrentIndex(i);
    for (int k = 0; k < copyStack_->count(); ++k)  // only the shown mode sizes the panel
      copyStack_->widget(k)->setSizePolicy(k == i ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                                           k == i ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    refreshCopyPanel();
  });
  copyStack_->widget(1)->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  for (auto* b : {copyNx_, copyNy_})
    connect(b, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
      copySumEdited_ = false;
      refreshCopyPanel();
    });
  for (auto* b : {copyDx_, copyDy_, copyGap_, copyMargin_})
    connect(b, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { refreshCopyPanel(); });
  return page;
}

int MainWindow::copyLoadLimit() {
  std::pair<long long, std::vector<int>> key{sceneRev_, scene_.selection()};
  if (key != copyLoadKey_) {
    copyByLoad_ = copiesWithinFilmLimit();
    copyLoadKey_ = std::move(key);
  }
  return copyByLoad_;
}

void MainWindow::refreshCopyPanel() {
  if (panel_ != ToolPanel::Copy) return;
  const bool any = scene_.selectedCount() > 0;
  copyApply_->setEnabled(any);
  if (!any) {
    copyNote_->setText(u8("common.selectModel"));
    view_->setCopyGhosts({}, 0);
    return;
  }
  double ax0, ay0, ax1, ay1;  // the usable part of the plate
  state_.printer.usableArea(ax0, ay0, ax1, ay1);
  const double platX = ax1 - ax0, platY = ay1 - ay0;
  const int byLoad = copyLoadLimit();  // -1: unknown, no limit
  const int allowed = byLoad >= 0 ? byLoad : std::numeric_limits<int>::max();
  QSignalBlocker block(copySum_);  // the count set here is no edit of the user's
  std::vector<rs::Vec3> ghosts;
  QString note;
  int ghostsAllowed = 0;
  if (copyMode_->currentIndex() == 1) {
    const int room = scene_.fillCount(platX, platY, copyGap_->value(), copyMargin_->value());
    const bool limited = byLoad >= 0 && byLoad < room;
    // what filling makes: a whole rectangle of copies within what the film takes
    ghosts = scene_.fillOffsets(platX, platY, copyGap_->value(), copyMargin_->value(), (ax0 + ax1) / 2,
                                (ay0 + ay1) / 2, allowed);
    const int made = std::max(0, static_cast<int>(ghosts.size()) - 1);
    if (limited)
      note = u8("copy.loadAllowsRect")
                 .arg(byLoad).arg(room).arg(state_.printer.filmLimitKgf, 0, 'f', 1).arg(made);
    else if (made == 0)
      note = u8("copy.noRoom");
    copySum_->setEnabled(false);
    copySum_->setValue(std::max(1, made));
    ghostsAllowed = static_cast<int>(ghosts.size());
  } else {
    copySum_->setEnabled(true);
    if (!copySumEdited_) copySum_->setValue(std::max(1, copyNx_->value() * copyNy_->value() - 1));
    ghosts = scene_.copyArrayOffsets(copyNx_->value(), copyNy_->value(), copyDx_->value(), copyDy_->value(),
                                     copySum_->value());
    ghostsAllowed = std::min(allowed, static_cast<int>(ghosts.size()));
    if (ghostsAllowed < static_cast<int>(ghosts.size()))
      note = u8("copy.loadAllowsRed")
                 .arg(byLoad).arg(state_.printer.filmLimitKgf, 0, 'f', 1);
  }
  copyNote_->setText(note);
  view_->setCopyGhosts(std::move(ghosts), ghostsAllowed);
}

void MainWindow::applyCopy() {
  if (scene_.selectedCount() == 0) {
    statusBar()->showMessage(u8("common.selectModel"), 4000);
    return;
  }
  QSettings s = appSettings();
  s.setValue("copy/nx", copyNx_->value());
  s.setValue("copy/ny", copyNy_->value());
  s.setValue("copy/dx", copyDx_->value());
  s.setValue("copy/dy", copyDy_->value());
  s.setValue("copy/fgap", copyGap_->value());
  s.setValue("copy/fmargin", copyMargin_->value());
  double ax0, ay0, ax1, ay1;
  state_.printer.usableArea(ax0, ay0, ax1, ay1);
  const int byLoad = copyLoadLimit();
  const int made = copyMode_->currentIndex() == 1
                       ? scene_.fillPlatform(ax1 - ax0, ay1 - ay0, copyGap_->value(), copyMargin_->value(),
                                             (ax0 + ax1) / 2, (ay0 + ay1) / 2,
                                             byLoad >= 0 ? byLoad : std::numeric_limits<int>::max())
                       : scene_.copyArray(copyNx_->value(), copyNy_->value(), copyDx_->value(), copyDy_->value(),
                                          copySum_->value());
  statusBar()->showMessage(made > 0 ? u8("copy.created").arg(made) : u8("copy.nothing"), 6000);
  if (made > 0) setPanel(ToolPanel::None);  // done: the copies stand where the preview was
}

// --------------------------------------------------------------------------- primitives

void MainWindow::addPrimitive(rs::PrimitiveKind kind) {
  const PrimitiveInfo* info = nullptr;
  for (const PrimitiveInfo& p : kPrimitives)
    if (p.kind == kind) info = &p;
  if (!info) return;
  const QString key = QString("primitive/%1/").arg(static_cast<int>(kind));
  QSettings s = appSettings();

  QDialog dlg(this);
  dlg.setWindowTitle(u8(info->name));
  auto* form = new QFormLayout(&dlg);
  auto* sx = dspin(0.1, 2000, 1, 2);
  auto* sy = dspin(0.1, 2000, 1, 2);
  auto* sz = dspin(0.1, 2000, 1, 2);
  sx->setValue(s.value(key + "x", 20.0).toDouble());
  sy->setValue(s.value(key + "y", 20.0).toDouble());
  sz->setValue(s.value(key + "z", 20.0).toDouble());
  form->addRow(u8(info->x), sx);
  form->addRow(u8(info->y), sy);
  form->addRow(u8(info->z), sz);
  if (kind == rs::PrimitiveKind::Torus) {
    sy->setEnabled(false);
    sy->setValue(sx->value());
    connect(sx, qOverload<double>(&QDoubleSpinBox::valueChanged), sy, &QDoubleSpinBox::setValue);
  }
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("common.add"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("common.cancel"));
  form->addRow(box);
  connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  if (dlg.exec() != QDialog::Accepted) return;
  s.setValue(key + "x", sx->value());
  s.setValue(key + "y", sy->value());
  s.setValue(key + "z", sz->value());
  addPrimitiveSized(kind, sx->value(), sy->value(), sz->value());
}

void MainWindow::addPrimitiveSized(rs::PrimitiveKind kind, double x, double y, double z) {
  const PrimitiveInfo* info = nullptr;
  for (const PrimitiveInfo& p : kPrimitives)
    if (p.kind == kind) info = &p;
  if (!info) return;
  rs::Mesh m = rs::makePrimitive(kind, x, y, z);
  scene_.beginBatch();
  scene_.add(u8(info->name), std::move(m), u8(info->name));
  if (scene_.count() > 1) autoArrange();
  scene_.endBatch();
  if (projectName_.isEmpty()) setProjectName(u8(info->name));
}

// The outlines of a text in a font, in mm, the baseline at y = 0 and y up. The font is outlined large and scaled
// down, so that the curves are flattened finely.
static std::vector<rs::Outline> textOutlines(const QString& text, QFont font, double size) {
  constexpr int kUnits = 1000;
  font.setPixelSize(kUnits);
  QPainterPath path;
  path.addText(0, 0, font, text);
  const double k = size / kUnits;
  std::vector<rs::Outline> out;
  for (const QPolygonF& poly : path.toSubpathPolygons(QTransform())) {
    rs::Outline o;
    for (const QPointF& p : poly) o.push_back({p.x() * k, -p.y() * k});
    out.push_back(std::move(o));
  }
  return out;
}

bool MainWindow::addTextSized(const QString& text, const QString& family, double size, double thickness, bool bold,
                              bool italic) {
  QFont font(family);
  font.setBold(bold);
  font.setItalic(italic);
  const rs::Mesh m = rs::extrudeOutlines(textOutlines(text, font, size), thickness);
  if (m.empty()) {
    statusBar()->showMessage(u8("text.noLetters"), 6000);
    return false;
  }
  QString name = text.simplified();
  if (name.size() > 24) name = name.left(24) + "…";
  scene_.beginBatch();
  scene_.add(name, m, name);
  if (scene_.count() > 1) autoArrange();
  scene_.endBatch();
  if (projectName_.isEmpty()) setProjectName(name);
  return true;
}

void MainWindow::addTextPrimitive() {
  QSettings s = appSettings();
  QDialog dlg(this);
  dlg.setWindowTitle(u8("text.title"));
  auto* form = new QFormLayout(&dlg);
  auto* text = new QLineEdit(s.value("text/text", "Text").toString());
  text->setMinimumWidth(260);
  auto* font = new QFontComboBox;
  font->setCurrentFont(QFont(s.value("text/family", QFont().family()).toString()));
  auto* size = dspin(1, 500, 1, 1);
  size->setValue(s.value("text/size", 10.0).toDouble());
  size->setToolTip(u8("text.size.tip"));
  auto* thick = dspin(0.1, 200, 0.5, 2);
  thick->setValue(s.value("text/thickness", 2.0).toDouble());
  auto* bold = new QCheckBox(u8("text.bold"));
  bold->setChecked(s.value("text/bold", false).toBool());
  auto* italic = new QCheckBox(u8("text.italic"));
  italic->setChecked(s.value("text/italic", false).toBool());
  form->addRow(u8("text.title"), text);
  form->addRow(u8("text.font"), font);
  form->addRow(u8("text.size"), size);
  form->addRow(u8("text.height"), thick);
  auto* style = new QHBoxLayout;
  style->addWidget(bold);
  style->addWidget(italic);
  style->addStretch(1);
  form->addRow(style);
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("common.add"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("common.cancel"));
  form->addRow(box);
  connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  if (dlg.exec() != QDialog::Accepted || text->text().trimmed().isEmpty()) return;
  s.setValue("text/text", text->text());
  s.setValue("text/family", font->currentFont().family());
  s.setValue("text/size", size->value());
  s.setValue("text/thickness", thick->value());
  s.setValue("text/bold", bold->isChecked());
  s.setValue("text/italic", italic->isChecked());
  addTextSized(text->text(), font->currentFont().family(), size->value(), thick->value(), bold->isChecked(),
               italic->isChecked());
}

// --------------------------------------------------------------------------- cut

QWidget* MainWindow::buildCutPage() {
  auto* page = new QWidget;
  auto* form = new QFormLayout(page);
  form->setContentsMargins(14, 6, 14, 8);
  auto* note = new QLabel(u8("cut.note"));
  note->setWordWrap(true);
  note->setObjectName("muted");
  form->addRow(note);
  cutAxis_ = new QComboBox;
  cutAxis_->addItem(u8("cut.horizontal"), 2);
  cutAxis_->addItem(u8("cut.acrossX"), 0);
  cutAxis_->addItem(u8("cut.acrossY"), 1);
  form->addRow(u8("cut.plane"), cutAxis_);
  cutPos_ = new QDoubleSpinBox;
  cutPos_->setDecimals(2);
  cutPos_->setSuffix(u8("unit.mm"));
  form->addRow(u8("cut.position"), cutPos_);
  cutHint_ = new QLabel;
  cutHint_->setObjectName("muted");
  cutHint_->setWordWrap(true);
  cutHint_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  constexpr int kHintLines = 2;  // the same height with or without a model: the panel does not jump
  cutHint_->setFixedHeight(cutHint_->fontMetrics().lineSpacing() * kHintLines);
  form->addRow(cutHint_);
  cutKeep_ = new QComboBox;
  cutKeep_->addItem(u8("cut.both"), static_cast<int>(Scene::CutKeep::Both));
  cutKeep_->addItem(u8("cut.upper"), static_cast<int>(Scene::CutKeep::Above));
  cutKeep_->addItem(u8("cut.lower"), static_cast<int>(Scene::CutKeep::Below));
  form->addRow(u8("cut.keep"), cutKeep_);
  constexpr int kComboChars = 10;  // long items: the combo takes the panel's width, not the text's
  for (QComboBox* c : {cutAxis_, cutKeep_}) {
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    c->setMinimumContentsLength(kComboChars);
  }
  cutApply_ = new QPushButton(u8("tool.cut.title"));
  cutApply_->setObjectName("primary");
  auto* cancel = new QPushButton(u8("common.cancel"));
  auto* buttons = new QHBoxLayout;
  buttons->addWidget(cutApply_);
  buttons->addWidget(cancel);
  form->addRow(buttons);
  connect(cutAxis_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { refreshCutPanel(); });
  connect(cutApply_, &QPushButton::clicked, this, &MainWindow::applyCut);
  connect(cancel, &QPushButton::clicked, this, [this] { setPanel(ToolPanel::None); });
  return page;
}

void MainWindow::refreshCutPanel() {
  if (panel_ != ToolPanel::Cut) return;
  const int row = scene_.selected();
  const bool any = row >= 0 && row < scene_.count();
  cutApply_->setEnabled(any);
  cutPos_->setEnabled(any);
  if (!any) {
    cutHint_->setText(u8("common.selectModel"));
    cutFor_ = {-1, -1};
    return;
  }
  const rs::Box& box = scene_.at(row).box;
  const int a = cutAxis_->currentData().toInt();
  const double lo = a == 0 ? box.mn.x : a == 1 ? box.mn.y : box.mn.z, hi = a == 0 ? box.mx.x : a == 1 ? box.mx.y : box.mx.z;
  cutPos_->setRange(lo, hi);
  if (cutFor_ != std::make_pair(row, a)) cutPos_->setValue((lo + hi) / 2);  // another model or axis: start in the middle
  cutFor_ = {row, a};
  cutHint_->setText(u8("cut.range").arg(lo, 0, 'f', 2).arg(hi, 0, 'f', 2));
}

void MainWindow::applyCut() {
  const int row = scene_.selected();
  if (row < 0 || row >= scene_.count()) return;
  const int a = cutAxis_->currentData().toInt();
  const rs::Vec3 normal{a == 0 ? 1.0 : 0.0, a == 1 ? 1.0 : 0.0, a == 2 ? 1.0 : 0.0};
  const rs::Vec3 point = normal * cutPos_->value();
  QString why;
  rs::CutResult cut;
  const rs::Mesh& world = scene_.at(row).world();
  runBusy(u8("cut.progress"), [&] { cut = rs::cutMesh(world, point, normal); });
  const int made = scene_.applyCut(row, std::move(cut), static_cast<Scene::CutKeep>(cutKeep_->currentData().toInt()), &why);
  const QString line = made ? u8("cut.progressModels").arg(made) : why;
  showToast({line}, made > 0);
  statusBar()->showMessage(line, 5000);
  if (made > 0) setPanel(ToolPanel::None);
}

// --------------------------------------------------------------------------- calibration

void MainWindow::calibrationDialog() {
  QSettings s = appSettings();
  rs::ExposureMatrixSpec def;
  QDialog dlg(this);
  dlg.setWindowTitle(u8("calibration.title"));
  auto* form = new QFormLayout(&dlg);
  auto* note = new QLabel(u8("calibration.note"));
  note->setWordWrap(true);
  note->setMinimumWidth(360);
  note->setObjectName("muted");
  form->addRow(note);
  auto* cols = new QSpinBox;
  cols->setRange(1, 16);
  cols->setValue(s.value("calibration/columns", def.columns).toInt());
  auto* rows = new QSpinBox;
  rows->setRange(1, 16);
  rows->setValue(s.value("calibration/rows", def.rows).toInt());
  auto* first = dspin(0.1, 600, 0.1, 2, u8("unit.s"));
  first->setValue(s.value("calibration/first", state_.print.exposure * 0.6).toDouble());
  first->setToolTip(u8("calibration.first.tip"));
  auto* step = dspin(0, 60, 0.1, 2, u8("unit.s"));
  step->setValue(s.value("calibration/step", def.step).toDouble());
  step->setToolTip(u8("calibration.step.tip"));
  auto* size = dspin(8, 100, 1, 1, u8("unit.mm"));
  size->setValue(s.value("calibration/size", def.brickSize).toDouble());
  auto* gap = dspin(0, 50, 1, 1, u8("unit.mm"));
  gap->setValue(s.value("calibration/gap", def.gap).toDouble());
  auto* height = dspin(0.5, 50, 0.5, 1, u8("unit.mm"));
  height->setValue(s.value("calibration/height", def.height).toDouble());
  height->setToolTip(u8("calibration.height.tip"));
  auto* summary = new QLabel;
  summary->setObjectName("muted");
  form->addRow(u8("calibration.columns"), cols);
  form->addRow(u8("calibration.rows"), rows);
  form->addRow(u8("calibration.first"), first);
  form->addRow(u8("calibration.step"), step);
  form->addRow(u8("calibration.side"), size);
  form->addRow(u8("calibration.gap"), gap);
  form->addRow(u8("calibration.height"), height);
  form->addRow(summary);
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("calibration.sliceAndSave"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("common.cancel"));
  form->addRow(box);
  auto spec = [&] {
    rs::ExposureMatrixSpec m;
    m.columns = cols->value();
    m.rows = rows->value();
    m.firstExposure = first->value();
    m.step = step->value();
    m.brickSize = size->value();
    m.gap = gap->value();
    m.height = height->value();
    return m;
  };
  auto update = [&] {
    const rs::ExposureMatrixSpec m = spec();
    const int n = m.columns * m.rows;
    const double w = m.columns * m.brickSize + (m.columns - 1) * m.gap, d = m.rows * m.brickSize + (m.rows - 1) * m.gap;
    summary->setText(u8("calibration.summary")
                         .arg(n)
                         .arg(QString::fromStdString(rs::exposureLabel(m.firstExposure)),
                              QString::fromStdString(rs::exposureLabel(rs::exposureMatrixTime(m, n - 1))))
                         .arg(w, 0, 'f', 0)
                         .arg(d, 0, 'f', 0));
    double ax0, ay0, ax1, ay1;
    state_.printer.usableArea(ax0, ay0, ax1, ay1);
    const bool fits = w <= ax1 - ax0 + 1e-6 && d <= ay1 - ay0 + 1e-6;
    if (!fits)
      summary->setText(summary->text() + u8("calibration.noRoom").arg(ax1 - ax0, 0, 'f', 0).arg(ay1 - ay0, 0, 'f', 0));
    box->button(QDialogButtonBox::Ok)->setEnabled(fits);
  };
  for (QDoubleSpinBox* w : {first, step, size, gap, height})
    connect(w, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, update);
  connect(cols, qOverload<int>(&QSpinBox::valueChanged), &dlg, update);
  connect(rows, qOverload<int>(&QSpinBox::valueChanged), &dlg, update);
  update();
  connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  if (dlg.exec() != QDialog::Accepted) return;
  const rs::ExposureMatrixSpec m = spec();
  s.setValue("calibration/columns", m.columns);
  s.setValue("calibration/rows", m.rows);
  s.setValue("calibration/first", m.firstExposure);
  s.setValue("calibration/step", m.step);
  s.setValue("calibration/size", m.brickSize);
  s.setValue("calibration/gap", m.gap);
  s.setValue("calibration/height", m.height);

  const QString ext = QString::fromLatin1(state_.printer.fileExtension());
  const QString path = QFileDialog::getSaveFileName(
      this, u8("calibration.saveTitle"),
      QDir(state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir).filePath("exposure-matrix" + ext),
      QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext));
  if (path.isEmpty()) return;
  std::string err;
  rs::SliceReport report;
  const std::string out = (path.endsWith(ext, Qt::CaseInsensitive) ? path : path + ext).toStdString();
  bool ok = false;
  runBusy(u8("calibration.titleDots"), [&] {
    ok = rs::sliceExposureMatrix(m, state_.printer, state_.print, state_.resin, out, &report, err);
  });
  if (!ok) {
    warn(u8("calibration.failed"), QString::fromStdString(err));
    return;
  }
  const QString line = u8("calibration.done")
                           .arg(m.columns * m.rows)
                           .arg(report.layerCount)
                           .arg(static_cast<int>(report.printSeconds / 60.0 + 0.5));
  showToast({line}, true);
  statusBar()->showMessage(line, 8000);
}

// --------------------------------------------------------------------------- quick actions

void MainWindow::editQuickActions() {
  QuickActionsDialog dlg(quick_, this);
  const int r = dlg.exec();
  if (r == QuickActionsDialog::Cancelled) return;
  quick_ = dlg.settings();
  QString err;
  if (!quick_.save(&err)) statusBar()->showMessage(err, 8000);
  if (r == QuickActionsDialog::RunRequested) runQuickActions();
}

// Runs the steps of the active profile in its order for the selected models (all of them when nothing is selected).
// Nothing here opens a window unless the profile asks for a path: the outcome is a notice on the 3D view.
void MainWindow::runQuickActions() {
  if (quickRunning_) return;
  std::vector<int> targets = scene_.selection();
  if (targets.empty())
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) targets.push_back(i);
  if (targets.empty()) {
    showToast({u8("quick.noModels")}, false);
    return;
  }
  if (slicePage_->running()) {
    statusBar()->showMessage(u8("quick.sliceRunning"), 5000);
    return;
  }

  struct Ctx {
    QuickProfile p;
    QStringList journal;
    std::vector<int> targets;
    QString base;
    int idx = 0;
    bool batch = false;
    int done = 0, failed = 0;
  };
  auto ctx = std::make_shared<Ctx>();
  ctx->p = quick_.active();
  ctx->p.normalizeOrder();
  ctx->targets = targets;
  ctx->base = projectName_.isEmpty() ? QString("model") : projectName_;
  quickRunning_ = true;
  scene_.beginBatch();  // the editing steps form one undo step
  ctx->batch = true;

  auto next = std::make_shared<std::function<void()>>();
  auto finish = [this, ctx, next] {
    if (ctx->batch) {
      scene_.endBatch();
      ctx->batch = false;
    }
    quickRunning_ = false;
    if (ctx->journal.isEmpty()) ctx->journal << u8("quick.noSteps");
    lastJournal_ = ctx->journal;
    // RS_QUICK_LOG: also write the journal to a file (automated checks)
    const QString logPath = qEnvironmentVariable("RS_QUICK_LOG");
    if (!logPath.isEmpty()) {
      QFile f(logPath);
      if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(ctx->journal.join("\n").toUtf8());
    }
    showToast(ctx->journal, ctx->failed == 0);
    statusBar()->showMessage(u8("quick.finished")
                                 .arg(quick_.active().name)
                                 .arg(ctx->done)
                                 .arg(ctx->failed ? u8("quick.withErrors").arg(ctx->failed) : QString()),
                             8000);
    // Breaks the reference cycle (the step function holds `next`). Done on the next turn of the event loop,
    // because this very function may still be running inside the closure being released.
    QTimer::singleShot(0, this, [next] { *next = nullptr; });
  };

  auto pickPath = [this, ctx](bool ask, const QString& dir, const QString& ext, const QString& filter,
                              const QString& title) -> QString {
    const QString d = dir.isEmpty() ? (state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir) : dir;
    const QString suggested = QDir(d).filePath(ctx->base + ext);
    if (ask) return QFileDialog::getSaveFileName(this, title, suggested, filter);
    QDir().mkpath(d);
    return suggested;
  };
  const QString okMark = QString::fromUtf8("✔ "), badMark = QString::fromUtf8("✖ ");

  *next = [this, ctx, next, finish, pickPath, okMark, badMark] {
    const QuickProfile& p = ctx->p;
    while (ctx->idx < p.order.size()) {
      const QString id = p.order[ctx->idx++];
      if (!p.enabled(id)) continue;
      const QString title = QuickProfile::stepTitle(id);

      if (id == "repair" || id == "hollow" || id == "supports") {
        // background jobs: the step goes on when the job has ended (see jobEnded). The jobs make their own undo steps,
        // so the one of the editing steps so far ends here and a new one starts after.
        scene_.setSelection(ctx->targets);
        if (ctx->batch) {
          scene_.endBatch();
          ctx->batch = false;
        }
        auto resume = [this, ctx] {
          if (!ctx->batch) {
            scene_.beginBatch();
            ctx->batch = true;
          }
        };
        jobDone_ = [this, ctx, next, resume, title, id, okMark, badMark](bool ok) {
          int n = 0;
          for (int i : ctx->targets)
            if (i < scene_.count())
              n += id == "supports" ? (scene_.at(i).supports ? 1 : 0) : id == "hollow" ? (scene_.at(i).solid ? 1 : 0) : 1;
          const QString what = id == "supports" ? u8("quick.result.supports") : id == "hollow" ? u8("quick.result.hollow")
                                                                                                  : u8("quick.result.models");
          if (ok && n > 0) {
            ctx->journal << okMark + title + ": " + what.arg(n);
            ++ctx->done;
          } else {
            ctx->journal << badMark + title + (ok ? u8("quick.result.unchanged") : u8("quick.result.failed"));
            ++ctx->failed;
          }
          QTimer::singleShot(0, this, [resume, next] {  // out of the tick that ended the job
            resume();
            if (*next) (*next)();
          });
        };
        if (id == "supports") {
          runAutoSupports();
        } else {
          rs::HollowOptions h;
          h.wall = p.hollowWall;
          h.voxel = p.hollowWall / std::max(1.0, p.hollowDetail);
          h.infill = static_cast<rs::InfillKind>(p.hollowInfill);
          {  // the steps and rods of the preset as the hollowing panel has them
            const rs::HollowOptions& rods = infillPresets_[std::clamp(p.hollowInfillPreset, 0, 2)];
            h.infillCell = rods.infillCell;
            h.infillCellZ = rods.infillCellZ;
            h.infillThickness = rods.infillThickness;
            h.infillBraceThickness = rods.infillBraceThickness;
          }
          runMeshJob(id == "repair" ? MeshAction::Repair : MeshAction::Hollow, {}, id == "hollow" ? &h : nullptr);
        }
        if (id == "supports" ? !supportJob_ : !meshJob_) {  // refused: another operation is running
          jobDone_ = nullptr;
          resume();
          ctx->journal << badMark + title + u8("quick.result.otherOperation");
          ++ctx->failed;
          continue;
        }
        return;
      } else if (id == "braces") {
        rs::BraceOptions o;
        o.stepZ = supBraceStep_->value();
        o.cross = supBraceCross_->isChecked();
        const int n = scene_.addBraces(ctx->targets, o);
        ctx->journal << (n ? okMark + title + u8("quick.result.braces").arg(n)
                           : badMark + title + u8("quick.result.noBraces"));
        n ? ++ctx->done : ++ctx->failed;
      } else if (id == "raft") {
        int made = 0;
        QString why;
        for (int i : ctx->targets) {
          QString one;
          if (scene_.setRaft(i, true, supRaftT_->value(), supRaftM_->value(), &one,
                             static_cast<rs::RaftShape>(supRaftShape_->currentData().toInt()), supRaftC_->value()))
            ++made;
          else if (why.isEmpty()) why = one;
        }
        ctx->journal << (made ? okMark + title + u8("quick.result.modelCount").arg(made) : badMark + title + ": " + why);
        made ? ++ctx->done : ++ctx->failed;
      } else if (id == "project") {
        const QString path = pickPath(p.projectAsk, p.projectDir, ".rsproj", u8("project.filter"), u8("project.save"));
        if (path.isEmpty()) {
          ctx->journal << QString::fromUtf8("— ") + title + u8("quick.result.cancelled");
          finish();
          return;
        }
        if (saveProjectTo(path)) {
          ctx->journal << okMark + title + ": " + QDir::toNativeSeparators(path);
          ++ctx->done;
        } else {
          ctx->journal << badMark + title + u8("quick.result.notWritten");
          ++ctx->failed;
        }
      } else if (id == "scale") {
        int n = 0;
        for (int i : ctx->targets) {
          scene_.setSelection({i});
          const rs::Box b = scene_.at(i).box;
          const rs::Vec3 sz = b.size();
          const double along = p.scaleAxis == 0 ? sz.x : p.scaleAxis == 1 ? sz.y : sz.z;
          const double f = p.scaleMode == 0 ? p.scalePercent / 100.0 : (along > 1e-9 ? p.scaleSize / along : 0.0);
          if (!(f > 0) || !std::isfinite(f)) continue;
          const rs::Vec3 c = b.center();
          scene_.scaleSelected({f, f, f}, {c.x, c.y, b.mn.z});
          ++n;
        }
        scene_.setSelection(ctx->targets);
        ctx->journal << (n ? okMark + title + u8("quick.result.modelCount").arg(n) : badMark + title + u8("quick.result.noSuitable"));
        n ? ++ctx->done : ++ctx->failed;
      } else if (id == "orient") {
        if (p.rotX == 0 && p.rotY == 0 && p.rotZ == 0) {
          ctx->journal << QString::fromUtf8("— ") + title + u8("quick.result.zeroAngles");
          continue;
        }
        const rs::Mat3 r = rs::Mat3::rotationXYZ(p.rotX, p.rotY, p.rotZ);
        for (int i : ctx->targets) {
          scene_.setSelection({i});
          scene_.rotateSelected(r, scene_.at(i).box.center());
        }
        scene_.setSelection(ctx->targets);
        ctx->journal << okMark + title + QString::fromUtf8(": %1°, %2°, %3°").arg(p.rotX).arg(p.rotY).arg(p.rotZ);
        ++ctx->done;
      } else if (id == "fill") {
        scene_.setSelection(ctx->targets);
        double ax0, ay0, ax1, ay1;
        state_.printer.usableArea(ax0, ay0, ax1, ay1);
        const int byLoad = copiesWithinFilmLimit();  // no more than the film takes
        const int made = scene_.fillPlatform(ax1 - ax0, ay1 - ay0, p.fillGap, p.fillMargin, (ax0 + ax1) / 2, (ay0 + ay1) / 2,
                                             byLoad >= 0 ? byLoad : std::numeric_limits<int>::max());
        if (made > 0) {
          ctx->targets = scene_.selection();  // the copies take part in the next steps
          ctx->journal << okMark + title + u8("quick.result.copies").arg(made);
          ++ctx->done;
        } else if (byLoad == 0) {
          ctx->journal << badMark + title + u8("quick.result.loadAllowsNone");
          ++ctx->failed;
        } else {
          ctx->journal << badMark + title + u8("quick.result.noRoom");
          ++ctx->failed;
        }
      } else if (id == "layout") {
        autoArrange();
        ctx->journal << okMark + title;
        ++ctx->done;
      } else if (id == "export") {
        const QString path = pickPath(p.exportAsk, p.exportDir, ".stl", "STL (*.stl)", u8("export.model"));
        if (path.isEmpty()) {
          ctx->journal << QString::fromUtf8("— ") + title + u8("quick.result.exportCancelled");
          finish();
          return;
        }
        const rs::Mesh mesh = scene_.combinedWorld();
        std::string err;
        if (mesh.empty()) {
          ctx->journal << badMark + title + u8("quick.result.noData");
          ++ctx->failed;
        } else if (rs::saveSTL(path.toStdString(), mesh, err)) {
          ctx->journal << okMark + title + ": " + QDir::toNativeSeparators(path);
          ++ctx->done;
        } else {
          ctx->journal << badMark + title + ": " + QString::fromStdString(err);
          ++ctx->failed;
        }
      } else if (id == "save") {
        if (ctx->batch) {  // the slice is cut from the scene as it is now
          scene_.setSelection(ctx->targets);
          scene_.endBatch();
          ctx->batch = false;
        }
        slicePage_->refresh();
        const QString ext = QString::fromLatin1(state_.printer.fileExtension());
        const QString path = pickPath(p.saveAsk, p.saveDir, ext, QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext),
                                      u8("slice.saveTitle"));
        if (path.isEmpty()) {
          ctx->journal << QString::fromUtf8("— ") + title + u8("quick.result.cancelled");
          finish();
          return;
        }
        slicePage_->setOutputPath(path);
        const auto conn = connect(
            slicePage_, &SlicePage::finished, this,
            [this, ctx, next, finish, path, title, okMark, badMark](bool ok, const QString& msg) {
              QString line = msg.split('\n').first();  // the page's own text starts with its own mark
              if (line.startsWith(okMark) || line.startsWith(badMark)) line = line.mid(okMark.size());
              ctx->journal << (ok ? okMark : badMark) + title + ": " + line +
                                  (ok ? " → " + QDir::toNativeSeparators(path) : QString());
              ok ? ++ctx->done : ++ctx->failed;
              if (ctx->p.openManager && sx::manager() == sx::Manager::None) {
                ctx->journal << u8("quick.sendNoManager");
              } else if (ok && ctx->p.openManager) {
                slicePage_->sendNow();
                ctx->journal << okMark + u8("quick.sendHanded");
                ++ctx->done;
              } else if (ctx->p.openManager) {
                ctx->journal << u8("quick.sendSkipped");
              }
              if (*next) (*next)();  // continue with the steps that follow the slice
              else finish();
            },
            Qt::SingleShotConnection);
        slicePage_->startSlice();
        if (!slicePage_->running()) {  // refused to start (for example, nothing to slice)
          disconnect(conn);
          ctx->journal << badMark + title + u8("quick.result.notStarted");
          ++ctx->failed;
          continue;
        }
        return;  // resumes from the finished signal
      }
    }
    finish();
  };
  (*next)();
}

// --------------------------------------------------------------------------- print profiles

// The picked row lies on the accent colour: its name and buttons take the colour that reads there.
void MainWindow::followPickedRow(QListWidget* list) {
  connect(list->selectionModel(), &QItemSelectionModel::selectionChanged, list, [list] {
    for (int i = 0; i < list->count(); ++i) {
      QWidget* row = list->itemWidget(list->item(i));
      const bool on = list->item(i)->isSelected();
      if (!row || row->property("picked").toBool() == on) continue;
      row->setProperty("picked", on);
      for (QToolButton* b : row->findChildren<QToolButton*>())
        b->setIcon(makeIcon(static_cast<Ico>(b->property("ico").toInt()), 16, on ? IconTone::OnAccent : IconTone::Strong));
      for (QLabel* l : row->findChildren<QLabel*>()) {  // the sheet looks at the property only when it polishes
        l->style()->unpolish(l);
        l->style()->polish(l);
      }
    }
  });
}

// Every row shows the profile name; with the cursor over it the operations appear: its settings, copy, rename,
// delete. The operations run on the next turn of the event loop because they rebuild this very list.
QWidget* MainWindow::hoverRow(const QString& text, const std::vector<RowOp>& ops) {
  auto* row = new QWidget;
  auto* h = new QHBoxLayout(row);
  h->setContentsMargins(12, 0, 6, 0);
  h->setSpacing(2);
  auto* name = new QLabel(text);
  name->setAttribute(Qt::WA_TransparentForMouseEvents);  // clicks and double clicks reach the list
  h->addWidget(name, 1);
  auto* box = new QWidget;
  auto* oh = new QHBoxLayout(box);
  oh->setContentsMargins(0, 0, 0, 0);
  oh->setSpacing(1);
  for (const RowOp& op : ops) {
    auto* b = new QToolButton;
    b->setObjectName("rowBtn");
    b->setIcon(makeIcon(op.icon, 16, IconTone::Strong));
    b->setProperty("ico", static_cast<int>(op.icon));
    b->setIconSize(QSize(16, 16));
    b->setFixedSize(24, 24);
    b->setToolTip(op.tip);
    // on the next turn of the event loop: the operation may rebuild the very list this button is in
    connect(b, &QToolButton::clicked, this, [this, run = op.run] { QTimer::singleShot(0, this, run); });
    oh->addWidget(b);
  }
  box->hide();
  h->addWidget(box);
  row->setProperty("ops", QVariant::fromValue(static_cast<QObject*>(box)));
  row->installEventFilter(this);  // shows the operations while the cursor is over the row
  return row;
}

// What a print profile sets, for the tooltip of its row.
static QString profileSummary(const NamedProfile& n) {
  const rs::PrintProfile& p = n.print;
  QString aa = u8("gray.off");
  if (p.grayScale) aa = QString("Gray Scale %1–%2").arg(p.grayScaleMin).arg(p.grayScaleMax);
  else if (p.antiAlias > 1) aa = p.grayLevels >= 2 ? u8("gray.levels").arg(p.grayLevels) : u8("gray.all");
  const QString waits = p.delayIsWaitTime
                            ? u8("profile.waits")
                                  .arg(p.waitAfterCure).arg(p.waitAfterLift).arg(p.waitBeforeCure)
                            : u8("profile.lightOffDelay").arg(p.lightOffDelay);
  return u8("profile.summary")
      .arg(n.name.toHtmlEscaped())
      .arg(p.layerHeight, 0, 'f', 3)
      .arg(p.bottomLayers)
      .arg(p.transitionLayers)
      .arg(p.exposure, 0, 'f', 2)
      .arg(p.bottomExposure, 0, 'f', 1)
      .arg(p.liftHeight)
      .arg(p.liftSpeed)
      .arg(p.liftHeight2)
      .arg(p.liftSpeed2)
      .arg(p.retractSpeed)
      .arg(p.retractSpeed2)
      .arg(waits)
      .arg(aa)
      .arg(QString::fromStdString(n.resin.name).toHtmlEscaped())
      .arg(n.resin.density, 0, 'f', 2);
}

void MainWindow::refreshProfiles() {
  updatingList_ = true;
  const QSignalBlocker block(profileList_);
  profileList_->clear();
  for (int i = 0; i < static_cast<int>(state_.profiles.size()); ++i) {
    auto* item = new QListWidgetItem;
    item->setSizeHint(QSize(0, 34));
    profileList_->addItem(item);
    QWidget* row = hoverRow(state_.profiles[static_cast<size_t>(i)].name,
                            {{Ico::Gear, u8("profile.settings"), [this, i] { profileSettings(i); }},
                             {Ico::Copy, u8("profile.copy"), [this, i] { profileDuplicate(i); }},
                             {Ico::Edit, u8("common.rename"), [this, i] { profileRename(i); }},
                             {Ico::Trash, u8("common.delete"), [this, i] { profileRemove(i); }}});
    row->setToolTip(profileSummary(state_.profiles[static_cast<size_t>(i)]));
    profileList_->setItemWidget(item, row);
  }
  profileList_->setCurrentRow(state_.profileIndex);
  updatingList_ = false;
}

void MainWindow::hoverProfileRow(int i) {
  QListWidgetItem* it = profileList_->item(i);
  QWidget* row = it ? profileList_->itemWidget(it) : nullptr;
  if (!row) return;
  QEnterEvent ev(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
  QCoreApplication::sendEvent(row, &ev);
}

void MainWindow::profileSettings(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  if (i != state_.profileIndex) state_.applyProfile(i);
  PrinterDialog dlg(state_, this, 2);  // opens on the print parameters of this profile
  if (dlg.exec() == QDialog::Accepted) printerChanged();
  else profilesChanged();
}

void MainWindow::profileDuplicate(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  if (i != state_.profileIndex) state_.applyProfile(i);
  state_.addProfile(state_.profiles[static_cast<size_t>(i)].name + u8("common.copySuffix"));
  profilesChanged();
}

void MainWindow::profileRename(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  bool ok = false;
  const QString name = QInputDialog::getText(this, u8("profile.print"), u8("profile.name"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(i)].name, &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  state_.renameProfile(i, name);
  refreshProfiles();
}

void MainWindow::profileRemove(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  if (state_.profiles.size() < 2) {
    statusBar()->showMessage(u8("profile.keepOne"), 4000);
    return;
  }
  if (QMessageBox::question(this, u8("profile.print"), u8("profile.deleteAsk").arg(state_.profiles[static_cast<size_t>(i)].name)) !=
      QMessageBox::Yes)
    return;
  state_.removeProfile(i);
  profilesChanged();
}

// The active print profile changed: everything that shows or uses its values follows.
void MainWindow::profilesChanged() {
  refreshStatus();
  slicePage_->markStale();
  refreshSlicePageIfShown();
  refreshProfiles();
}

// The slice page rebuilds the plate mesh for its layer preview (a third of a second on a big plate): a hidden page
// is refreshed by showSlicePage when it opens instead.
void MainWindow::refreshSlicePageIfShown() {
  if (stack_->currentWidget() == slicePage_) slicePage_->refresh();
}

void MainWindow::profileNew() {
  bool ok = false;
  const QString name = QInputDialog::getText(this, u8("profile.new"), u8("profile.name"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(state_.profileIndex)].name + u8("common.copySuffix"), &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  state_.addProfile(name);
  profilesChanged();
}

void MainWindow::profileImport() {
  const QString path = QFileDialog::getOpenFileName(this, u8("profile.import.tip"), state_.lastDir, "JSON (*.json)");
  if (path.isEmpty()) return;
  QString err;
  const int n = state_.importProfiles(path, &err);
  if (n < 0) {
    warn(u8("profile.importTitle"), err);
    return;
  }
  statusBar()->showMessage(u8("profile.added").arg(n), 5000);
  refreshProfiles();
}

void MainWindow::profileExport(bool all) {
  const QString base = all ? QString("profiles") : state_.profiles[static_cast<size_t>(state_.profileIndex)].name;
  const QString path = QFileDialog::getSaveFileName(this, u8("profile.export.tip"),
                                                    QDir(state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir).filePath(base + ".json"),
                                                    "JSON (*.json)");
  if (path.isEmpty()) return;
  QString err;
  if (!state_.exportProfiles(path, all ? -1 : state_.profileIndex, &err)) warn(u8("profile.exportTitle"), err);
}

void MainWindow::profileMenu(const QPoint& pos) {
  const QListWidgetItem* it = profileList_->itemAt(pos);
  if (!it) return;
  const int row = profileList_->row(it);
  if (row != state_.profileIndex) {
    state_.applyProfile(row);
    profilesChanged();
  }
  QMenu menu(this);
  menu.addAction(u8("common.renameDots"), this, [this] {
    bool ok = false;
    const QString name = QInputDialog::getText(this, u8("profile.print"), u8("profile.name"), QLineEdit::Normal,
                                               state_.profiles[static_cast<size_t>(state_.profileIndex)].name, &ok);
    if (ok && !name.trimmed().isEmpty()) {
      state_.renameProfile(state_.profileIndex, name);
      refreshProfiles();
    }
  });
  menu.addAction(u8("common.duplicate"), this, [this] {
    state_.addProfile(state_.profiles[static_cast<size_t>(state_.profileIndex)].name + u8("common.copySuffix"));
    profilesChanged();
  });
  menu.addAction(u8("profile.reset"), this, [this] {
    state_.resetProfile(state_.profileIndex);
    profilesChanged();
  });
  menu.addAction(u8("common.exportDots"), this, [this] { profileExport(false); });
  menu.addSeparator();
  QAction* del = menu.addAction(u8("common.delete"), this, [this] {
    if (!state_.removeProfile(state_.profileIndex)) statusBar()->showMessage(u8("profile.keepOne"), 4000);
    else profilesChanged();
  });
  del->setEnabled(state_.profiles.size() > 1);
  menu.exec(profileList_->mapToGlobal(pos));
}

// --------------------------------------------------------------------------- refresh

void MainWindow::refreshList() {
  updatingList_ = true;
  list_->blockSignals(true);
  list_->clear();
  for (int i = 0; i < scene_.count(); ++i) {
    const ModelItem& m = scene_.at(i);
    auto* it = new QListWidgetItem(m.name + "\n" + dims(m.box));
    it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
    it->setCheckState(m.visible ? Qt::Checked : Qt::Unchecked);
    list_->addItem(it);
  }
  syncListSelection(list_, scene_);
  list_->blockSignals(false);
  updatingList_ = false;
  fileTitle_->setText(u8("files.list").arg(scene_.count()));
  layoutEmptyHint();
}

void MainWindow::refreshFields() {
  const int i = scene_.selected();
  updatingFields_ = true;
  const bool has = i >= 0 && i < scene_.count();
  for (auto* s : {posX_, posY_, lift_, rotX_, rotY_, rotZ_, scaleX_, scaleY_, scaleZ_}) s->setEnabled(has);
  if (has) {
    const ModelItem& m = scene_.at(i);
    // the middle of the model's box, as "Center" puts it: the point it turns about moves away from it once it is turned
    posX_->setValue(m.box.center().x);
    posY_->setValue(m.box.center().y);
    lift_->setValue(m.lift);
    rotX_->setValue(m.pl.rotationDeg.x);
    rotY_->setValue(m.pl.rotationDeg.y);
    rotZ_->setValue(m.pl.rotationDeg.z);
    scaleX_->setValue(std::fabs(m.pl.scale.x) * 100);
    scaleY_->setValue(std::fabs(m.pl.scale.y) * 100);
    scaleZ_->setValue(std::fabs(m.pl.scale.z) * 100);
  }
  updatingFields_ = false;
}

void MainWindow::applyFields() {
  const int i = scene_.selected();
  if (i < 0 || i >= scene_.count()) return;
  scene_.pushUndo("fields");  // a run of spin-box edits is one undo step
  ModelItem& m = scene_.at(i);
  m.pl.position.x += posX_->value() - m.box.center().x;  // the fields hold the middle of the box (refreshFields)
  m.pl.position.y += posY_->value() - m.box.center().y;
  m.lift = lift_->value();
  m.pl.rotationDeg = {rotX_->value(), rotY_->value(), rotZ_->value()};
  auto sgn = [](double v) { return v < 0 ? -1.0 : 1.0; };
  m.pl.scale = {sgn(m.pl.scale.x) * scaleX_->value() / 100, sgn(m.pl.scale.y) * scaleY_->value() / 100,
                sgn(m.pl.scale.z) * scaleZ_->value() / 100};
  scene_.touch(i);
}

// Keeps the slider at the top (whole model) when it was there, otherwise at the same layer if it still exists.
void MainWindow::updateLayerSlider(int layers) {
  const bool atTop = layerSlider_->value() >= layerSlider_->maximum();
  {
    const QSignalBlocker block(layerSlider_);
    layerSlider_->setRange(1, std::max(1, layers));
    layerSlider_->setValue(atTop ? layerSlider_->maximum() : std::min(layerSlider_->value(), layerSlider_->maximum()));
  }
  layerPanel_->setVisible(layers > 1);
  // refresh the labels and the clip height for the new range
  emit layerSlider_->valueChanged(layerSlider_->value());
}

// The volume of a model: that of its mesh (worked out once per mesh, copies share it) times its scale, which is all a
// placement changes about it. Going over every triangle of every model at each change made big plates lag.
double MainWindow::itemVolume(const ModelItem& it) const {
  if (!it.base) return 0;
  auto [entry, fresh] = baseVolume_.try_emplace(it.base.get());
  if (fresh || entry->second.first.expired()) entry->second = {it.base, std::fabs(it.base->volume())};
  return entry->second.second * std::fabs(it.pl.scale.x * it.pl.scale.y * it.pl.scale.z);
}

// How many copies of the selection the film still takes: the most with which the heaviest layer of the plate (the
// other models, the selection and its copies) stays within the printer's limit. -1 when it cannot tell (nothing
// selected or nothing to slice); 0 when even the plate as it is goes over.
int MainWindow::copiesWithinFilmLimit() const {
  constexpr int kMostCopies = 100000;
  const double h = state_.print.layerHeight;
  const std::vector<float> sel = groupAreas(loadGroups(scene_, [](const ModelItem& m) { return m.selected; }), h, nullptr);
  if (sel.empty()) return -1;
  const std::vector<float> rest = groupAreas(loadGroups(scene_, [](const ModelItem& m) { return !m.selected; }), h, nullptr);
  auto fits = [&](int copies) {  // the selection and `copies` more of it, with the rest of the plate
    float peak = 0;
    for (size_t k = 0; k < std::max(sel.size(), rest.size()); ++k)
      peak = std::max(peak, (k < rest.size() ? rest[k] : 0.f) + (k < sel.size() ? sel[k] : 0.f) * (copies + 1));
    return rs::filmPeelKgf(state_.printer.film, peak) <= state_.printer.filmLimitKgf;
  };
  if (!fits(0)) return 0;
  int lo = 0, hi = 1;  // fits(lo), and the search widens until hi does not fit
  while (hi < kMostCopies && fits(hi)) lo = hi, hi *= 2;
  if (hi >= kMostCopies) {
    if (fits(kMostCopies)) return kMostCopies;
    hi = kMostCopies;
  }
  while (hi - lo > 1) {  // fits(lo), not fits(hi)
    const int mid = lo + (hi - lo) / 2;
    (fits(mid) ? lo : hi) = mid;
  }
  return lo;
}

// The area of every layer of the scene, worked out in the background; the heaviest layer's force on the film shows in
// the info panel. A newer scene cancels the run before it.
void MainWindow::startLoadEstimate() {
  // forget the runs that ended; a cancelled one still running is kept (its future would wait for it when dropped)
  loadJobs_.erase(std::remove_if(loadJobs_.begin(), loadJobs_.end(),
                                 [](std::future<void>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }),
                  loadJobs_.end());
  if (loadCancel_) *loadCancel_ = true;
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  loadCancel_ = cancel;
  const QString key = loadKey_;
  const double h = state_.print.layerHeight;
  const rs::FilmType film = state_.printer.film;
  std::vector<LoadGroup> groups = loadGroups(scene_, [](const ModelItem&) { return true; });
  loadJobs_.push_back(std::async(std::launch::async, [this, groups = std::move(groups), h, film, cancel, key] {
    QElapsedTimer t;
    if (profile::on()) t.start();
    const std::vector<float> areas = groupAreas(groups, h, cancel.get());
    if (areas.empty()) return;
    if (t.isValid()) profile::note("filmEstimate", static_cast<double>(t.elapsed()));
    const auto peak = std::max_element(areas.begin(), areas.end());
    const int layer = static_cast<int>(peak - areas.begin());
    const double kgf = rs::filmPeelKgf(film, *peak);
    QMetaObject::invokeMethod(this, [this, key, kgf, layer] {
      if (key != loadKey_) return;  // the scene changed again meanwhile
      liveKgf_ = kgf;
      liveLayer_ = layer;
      refreshStatus();
    }, Qt::QueuedConnection);
  }));
}

void MainWindow::refreshStatus() {
  const rs::PrintProfile& p = state_.print;
  const rs::Box b = scene_.combinedBox();
  int layers = 0;
  double secs = 0, volume = 0;
  size_t verts = 0, tris = 0, supportTris = 0;
  if (b.valid()) {
    layers = rs::MeshSlicer::layerCountFor(b.mx.z, p.layerHeight);
    secs = rs::estimateJobSeconds(p, state_.printer, layers);
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) {
        volume += itemVolume(scene_.at(i));
        verts += scene_.at(i).local ? scene_.at(i).local->v.size() : 0;
        tris += scene_.at(i).local ? scene_.at(i).local->t.size() : 0;
        if (const auto& s = scene_.at(i).supports; s && s->mesh) supportTris += s->mesh->t.size();
      }
  }
  const int m = static_cast<int>(secs / 60.0 + 0.5);
  updateLayerSlider(layers);
  view_->setLayerHeight(p.layerHeight);
  ovResin_->setText(QString::fromStdString(state_.resin.name));
  ovLayerH_->setText(u8("unit.mmValue").arg(p.layerHeight, 0, 'f', 2));
  ovLayers_->setText(QString::number(layers));
  ovExposure_->setText(u8("unit.seconds").arg(p.exposure, 0, 'f', 1));
  ovTime_->setText(layers ? u8("unit.hoursMinutes").arg(m / 60).arg(m % 60) : u8("unit.zeroTime"));
  ovProject_->setText(shownProjectName());
  // the film load: exact from a slice of this very scene, otherwise estimated from the contours in the background a
  // moment after the scene stops changing (a model being dragged is not sliced at every step)
  const QString key = QString("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10")
                          .arg(b.mn.x).arg(b.mn.y).arg(b.mn.z).arg(b.mx.x).arg(b.mx.y).arg(b.mx.z)
                          .arg(tris + supportTris).arg(sceneRev_).arg(p.layerHeight).arg(static_cast<int>(state_.printer.film));
  if (key != loadKey_) {
    loadKey_ = key;
    liveKgf_ = -1;
    if (loadCancel_) *loadCancel_ = true;
    if (b.valid() && loadTimer_) loadTimer_->start();
  }
  double shownKgf = -1;
  if (slicePage_) slicePage_->setLoadEstimate(liveKgf_, liveLayer_);
  if (const rs::SliceReport* load = slicePage_ ? slicePage_->filmLoad() : nullptr) {
    shownKgf = load->peakKgf;
    ovLoad_->setText(u8("unit.loadLayer").arg(load->peakKgf, 0, 'f', 1).arg(load->peakLayer + 1));
  } else if (liveKgf_ >= 0) {
    shownKgf = liveKgf_;
    ovLoad_->setText(u8("unit.loadLayerAbout").arg(liveKgf_, 0, 'f', 1).arg(liveLayer_ + 1));
  } else {
    ovLoad_->setText(b.valid() ? u8("common.calculating") : QString::fromUtf8("—"));
  }
  ovLoad_->setStyleSheet(shownKgf > state_.printer.filmLimitKgf ? "color: #e5534b;" : "");  // over the film's limit
  layoutOverlays();
  if (!overlayPending_) {  // once the labels have their final fonts and sizes: measure the panel again
    overlayPending_ = true;
    QTimer::singleShot(0, this, [this] {
      overlayPending_ = false;
      layoutOverlays();
    });
  }

  sbSel_->setText(u8("selection.models").arg(scene_.selectedCount()));
  sbVerts_->setText(u8("selection.vertices").arg(verts));
  sbTris_->setText(u8("selection.triangles").arg(tris));
  sbVolume_->setText(u8("selection.volume").arg(volume / 1000.0, 0, 'f', 2)
                         .arg(volume / 1000.0 * state_.resin.density, 0, 'f', 1));

  const rs::PrinterProfile& pr = state_.printer;
  bool outside = false;
  if (b.valid())
    outside = !pr.fitsArea(b.mn.x, b.mn.y, b.mx.x, b.mx.y) || b.mx.z > pr.sizeZ;
  sbFit_->setText(outside ? u8("selection.outside")
                              .replace("#e26a6a", theme::signal(QColor("#e26a6a")).name())
                          : u8("selection.platform").arg(pr.sizeX, 0, 'f', 1).arg(pr.sizeY, 0, 'f', 2));
  sliceBtn_->setEnabled(scene_.count() > 0);
}

// --------------------------------------------------------------------------- loading

bool MainWindow::loadModel(const QString& path) {
  const int before = scene_.count();
  loadModels({path});
  waitForLoading();
  return scene_.count() > before;
}

bool MainWindow::waitForLoading(int timeoutMs) {
  QElapsedTimer t;
  t.start();
  while (load_ && t.elapsed() < timeoutMs) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    QThread::msleep(5);
  }
  return !load_;
}

bool MainWindow::isProject(const QString& path) {
  for (const char* ext : {".rsproj", ".lys", ".chitubox"})
    if (path.endsWith(QLatin1String(ext), Qt::CaseInsensitive)) return true;
  return false;
}

MainWindow::ProjectPlace MainWindow::askProjectPlace(QWidget* parent, const QStringList& projects) {
  QMessageBox box(parent);
  box.setIcon(QMessageBox::Question);
  box.setWindowTitle(u8("project.open"));
  box.setText(projects.size() == 1 ? u8("project.runningAskOne").arg(QFileInfo(projects.first()).fileName())
                                   : u8("project.runningAskMany").arg(projects.size()));
  auto* window = box.addButton(u8("project.inNewWindow"), QMessageBox::AcceptRole);
  auto* import = box.addButton(u8("project.importToPlate"), QMessageBox::ActionRole);
  box.addButton(u8("common.cancel"), QMessageBox::RejectRole);
  box.exec();
  return box.clickedButton() == window   ? ProjectPlace::NewWindow
         : box.clickedButton() == import ? ProjectPlace::Import
                                         : ProjectPlace::Cancel;
}

void MainWindow::receiveFiles(const QStringList& paths) {
  constexpr int kRetryMs = 500;
  if (busy_ || load_ || supportJob_ || meshJob_ || boolJob_ || quickRunning_ || QApplication::activeModalWidget()) {
    QTimer::singleShot(kRetryMs, this, [this, paths] { receiveFiles(paths); });
    return;
  }
  loadModels(paths, true);
}

int MainWindow::loadModels(const QStringList& asked, bool import) {
  QStringList given = asked, projects;
  std::copy_if(given.begin(), given.end(), std::back_inserter(projects), isProject);
  if (!import && !scripted_ && !projects.isEmpty() && hasModels()) {
    const ProjectPlace place = askProjectPlace(this, projects);
    import = place == ProjectPlace::Import;
    if (!import) given.removeIf(isProject);
    if (place == ProjectPlace::NewWindow)
      for (const QString& p : projects)
        if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--new-window", p}))
          warn(u8("project.open"), u8("project.windowFailed"));
  }
  // a project among the files opens as a project
  QStringList paths;
  for (const QString& p : given) {
    if (p.endsWith(".rsproj", Qt::CaseInsensitive)) import && hasModels() ? importProject(p) : openProject(p);
    else if (SliceFileView::isSliceFile(p)) openSliceFile(p);
    else paths << p;
  }
  if (paths.isEmpty()) return 0;
  const QStringList files = expandPaths(paths);
  if (files.isEmpty()) {
    statusBar()->showMessage(u8("load.notFound").arg("STL, OBJ, 3MF, PLY" RS_STEP_NAME), 5000);
    return 0;
  }
  if (load_) {  // more files while loading: they join the queue
    load_->files += files;
    return static_cast<int>(files.size());
  }
  auto st = std::make_shared<LoadState>();
  st->files = files;
  st->paths = paths;
  st->wasEmpty = scene_.count() == 0;
  st->firstNew = scene_.count();
  st->timer.start();
  load_ = st;
  scene_.beginBatch();
  showProgress(u8("load.models"), 0, files.size() > 1 ? static_cast<int>(files.size()) : 0,
               [this] {
                 if (load_) load_->cancelled = true;
               });
  connect(&st->tick, &QTimer::timeout, this, &MainWindow::loadTick);
  st->tick.start(30);
  return static_cast<int>(files.size());
}

// Decoding runs on worker threads (a few files at a time); the scene itself is only touched here.
void MainWindow::loadTick() {
  if (!load_) return;
  LoadState& st = *load_;
  const int width = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 2u, 8u));
  const size_t total = static_cast<size_t>(st.files.size());
  while (!st.cancelled && st.launched < total && st.launched - st.consumed < static_cast<size_t>(width)) {
    st.futs.push_back(std::async(std::launch::async, decodeModelSafe, st.files[static_cast<int>(st.launched)]));
    ++st.launched;
  }
  while (st.consumed < st.launched && st.futs[st.consumed].wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    Loaded l = st.futs[st.consumed].get();
    ++st.consumed;
    const QFileInfo fi(l.path);
    if (l.ok) {
      st.lychee |= l.lychee;
      st.lycheeBare |= l.lycheeBare;
      if (!l.lycheeWhy.empty()) st.lycheeWhy = QString::fromStdString(l.lycheeWhy);
      st.lycheeSupports += l.lycheeSupports;
      for (const std::string& name : l.lycheeSkipped)
        st.errors << fi.fileName() + ": " + u8("load.lycheeNoMesh").arg(QString::fromStdString(name).simplified());
      for (Loaded::Part& part : l.parts) {
        const int idx = scene_.add(part.name, std::move(part.mesh), fi.fileName());
        if (part.lychee) {
          // Lychee puts a mesh point p at R * (scale * p) + (x, y, height); the scene keeps the mesh moved by
          // `origin`, so its position makes up for that
          const rs::LycheeObject& o = *part.lychee;
          const rs::Mat3 r = rs::Mat3::rotationXYZ(o.rotationDeg.x, o.rotationDeg.y, o.rotationDeg.z);
          const rs::Vec3 back = r.apply({part.origin.x * o.scale.x, part.origin.y * o.scale.y, part.origin.z * o.scale.z});
          ModelItem& it = scene_.at(idx);
          it.pl.rotationDeg = o.rotationDeg;
          it.pl.scale = o.scale;
          it.pl.position.x = o.position.x + back.x;
          it.pl.position.y = o.position.y + back.y;
          it.lift = part.lift;
          scene_.touch(idx);
          const rs::Vec3 shift = scene_.at(idx).pl.position - back;
          if (!o.supports.empty()) scene_.setSupportList(idx, rs::lycheeSupports(o, shift));
          // the foundation is our raft in the shape that fits the Lychee kind best (measured on exports of Lychee):
          // "vectoriel" and "pixelateRound" follow the bases (discs a little larger, more with the kind's scale),
          // "rectangle" and "cube" are the rectangle around them, anything else the convex plate with a margin
          if (o.foundation && !o.supports.empty()) {
            const bool discs = o.foundationType == "vectoriel" || o.foundationType == "pixelateRound";
            const bool rect = o.foundationType == "rectangle" || o.foundationType == "cube";
            const double margin = o.foundationType == "vectoriel"       ? 0.85
                                  : o.foundationType == "pixelateRound" ? 1.25 + 0.0075 * (o.foundationScale - 100)
                                  : rect                                ? 0.0
                                                                        : 1.0;
            if (scene_.setRaft(idx, true, std::max(0.3, o.foundationSize), margin, nullptr,
                               discs ? rs::RaftShape::Discs : rect ? rs::RaftShape::Rect : rs::RaftShape::Hull))
              ++st.lycheeRafts;
          }
          for (const rs::LycheeHole& h : o.holes) {  // a point and a direction of the mesh, turned and placed like the supports
            const rs::Vec3 p = r.apply({h.tip.x * o.scale.x, h.tip.y * o.scale.y, h.tip.z * o.scale.z}) + shift;
            rs::Vec3 n = r.apply({h.tipNormal.x / o.scale.x, h.tipNormal.y / o.scale.y, h.tipNormal.z / o.scale.z});
            const double nl = rs::length(n);
            if (nl < 1e-9) continue;
            scene_.addHole(idx, p, n * (-1.0 / nl), h.diameter / 2, h.depth);  // into the model
            ++st.lycheeHoles;
          }
          if (o.hollow) st.hollow.push_back({idx, o.hollowWall});
          st.keepLayout = true;
        } else if (part.placed) {
          ModelItem& it = scene_.at(idx);
          it.pl.position.x = part.x;
          it.pl.position.y = part.y;
          it.lift = part.lift;
          scene_.touch(idx);
          st.keepLayout = true;
        }
        ++st.added;
      }
    } else {
      st.errors << fi.fileName() + ": " + QString::fromStdString(l.err);
    }
  }
  if (st.consumed < st.launched) {
    const QString name = QFileInfo(st.files[static_cast<int>(st.consumed)]).fileName();
    showProgress(u8("load.progress").arg(st.consumed + 1).arg(total).arg(name),
                 static_cast<int>(st.consumed), total > 1 ? static_cast<int>(total) : 0, [this] {
                   if (load_) load_->cancelled = true;
                 });
  }
  if (st.consumed == st.launched && (st.launched == total || st.cancelled)) finishLoading();
}

// The models Lychee has hollowed are hollowed here too, one wall thickness after another (the job works on the selection).
void MainWindow::runLycheeHollow(std::vector<std::pair<int, double>> jobs) {
  if (jobs.empty()) return;
  const double wall = jobs.front().second;
  std::vector<int> rows;
  std::vector<std::pair<int, double>> rest;
  for (const auto& j : jobs) {
    if (j.second == wall && j.first < scene_.count()) rows.push_back(j.first);
    else if (j.second != wall) rest.push_back(j);
  }
  if (rows.empty()) {
    runLycheeHollow(rest);
    return;
  }
  scene_.setSelection(rows);
  rs::HollowOptions h;
  h.wall = wall;
  h.voxel = wall / 3.0;
  jobDone_ = [this, rest](bool) { QTimer::singleShot(0, this, [this, rest] { runLycheeHollow(rest); }); };
  runMeshJob(MeshAction::Hollow, {}, &h);
  if (!meshJob_) jobDone_ = nullptr;  // refused: another operation is running
}

void MainWindow::finishLoading() {
  const std::shared_ptr<LoadState> st = load_;
  st->tick.stop();
  profile::note("loadDecoded", static_cast<double>(st->timer.elapsed()));
  const profile::Scope placeNote("loadPlace");
  if (st->added > 0) {
    if (st->keepLayout) scene_.placeBeside(st->firstNew, state_.printer, gap_ ? gap_->value() : 5.0);
    else if (scene_.count() > 1) autoArrange();
    std::vector<int> fresh;
    for (int i = st->firstNew; i < scene_.count(); ++i) fresh.push_back(i);
    scene_.setSelection(fresh);
  }
  scene_.endBatch();
  hideProgress();
  load_.reset();

  if (st->added > 0) {
    state_.lastDir = QFileInfo(st->files.first()).absolutePath();
    if (st->wasEmpty) {
      const QString name = st->added == 1 ? QFileInfo(st->files.first()).completeBaseName()
                           : (st->paths.size() == 1 && QFileInfo(st->paths.first()).isDir())
                               ? QFileInfo(st->paths.first()).fileName()
                               : u8("load.count").arg(st->added);
      setProjectName(name);
    }
    QString msg = u8("load.done").arg(st->added).arg(st->timer.elapsed() / 1000.0, 0, 'f', 1);
    if (st->lycheeBare)
      msg += u8("load.lycheeRaw") +
             (st->lycheeWhy.isEmpty() ? QString() : " (" + st->lycheeWhy + ")");
    else if (st->lychee)
      msg += u8("load.lycheePlaced").arg(st->lycheeSupports);
    if (st->lycheeRafts) msg += u8("load.rafts").arg(st->lycheeRafts);
    if (st->lycheeHoles) msg += u8("load.holes").arg(st->lycheeHoles);
    if (!st->hollow.empty()) msg += u8("load.hollow").arg(st->hollow.size());
    statusBar()->showMessage(msg, st->lychee ? 15000 : 6000);
  } else if (st->cancelled) {
    statusBar()->showMessage(u8("load.stopped"), 5000);
  }
  if (!st->hollow.empty()) QTimer::singleShot(0, this, [this, jobs = st->hollow] { runLycheeHollow(jobs); });
  if (!st->errors.isEmpty()) {
    const int shown = std::min<int>(8, static_cast<int>(st->errors.size()));
    QString text = st->errors.mid(0, shown).join("\n");
    if (st->errors.size() > shown) text += u8("load.more").arg(st->errors.size() - shown);
    warn(u8("load.someFailed"), text);
  }
}

void MainWindow::openFiles() {
  const QStringList files = QFileDialog::getOpenFileNames(
      this, u8("load.openModels"), state_.lastDir,
      u8("file.filter.open").arg(RS_MODEL_GLOBS));
  if (files.isEmpty()) return;
  loadModels(files);
  state_.save();
}

void MainWindow::openSliceFile(const QString& path) {
  auto* v = new SliceFileView(path, this);
  if (!v->error().isEmpty()) {
    warn(u8("load.sliceFileFailed"), v->error());
    delete v;
    return;
  }
  if (scripted_) {  // smoke runs never take the focus or show on screen
    v->setAttribute(Qt::WA_ShowWithoutActivating);
    v->move(-20000, -20000);
  }
  v->show();
}

void MainWindow::openFolder() {
  const QString dir = QFileDialog::getExistingDirectory(this, u8("load.folder"), state_.lastDir);
  if (dir.isEmpty()) return;
  loadModels({dir});
  state_.save();
}

void MainWindow::exportStl(StlExport mode) {
  constexpr int kMessageMs = 4000, kHolesMessageMs = 8000;
  std::vector<int> rows;  // the models that go out
  for (int i = 0; i < scene_.count(); ++i)
    if (scene_.at(i).visible && (mode != StlExport::Selected || scene_.at(i).selected)) rows.push_back(i);
  if (rows.empty()) {
    statusBar()->showMessage(mode == StlExport::Selected ? u8("export.noSelected") : u8("export.noModels"),
                             kMessageMs);
    return;
  }
  QStringList paths;  // one per model in the Each mode, else the single file
  if (mode == StlExport::Each) {
    const QString dir = !exportDir.isEmpty() ? exportDir
                        : QFileDialog::getExistingDirectory(this, u8("export.folder"), state_.lastDir);
    if (dir.isEmpty()) return;
    QStringList names;
    for (int i : rows) names << scene_.at(i).name;
    for (const QString& stem : uniqueFileStems(names)) paths << QDir(dir).filePath(stem + ".stl");
  } else {
    const QString p = !exportDir.isEmpty() ? QDir(exportDir).filePath("export.stl")
                      : QFileDialog::getSaveFileName(this, u8("export.stl"), state_.lastDir + "/export.stl", "STL (*.stl)");
    if (p.isEmpty()) return;
    paths << p;
  }
  std::string err;
  bool ok = true;
  // the meshes are put together in the background too: a full plate is millions of triangles
  runBusy(u8("export.stlDots"), [&] {
    if (mode != StlExport::Each) {
      ok = rs::saveSTL(paths[0].toStdString(), scene_.combinedWorld(mode == StlExport::Selected), err);
      return;
    }
    for (size_t k = 0; k < rows.size() && ok; ++k) {
      rs::Mesh m = placedCopy(scene_.at(rows[k]));
      m.append(scene_.supportWorld(rows[k]));
      ok = rs::saveSTL(paths[static_cast<int>(k)].toStdString(), m, err);
    }
  });
  if (!ok) return warn("STL", QString::fromStdString(err));
  if (!scene_.combinedCuts().empty())
    statusBar()->showMessage(u8("export.holesNote"), kHolesMessageMs);
  else if (mode == StlExport::Each)
    statusBar()->showMessage(u8("export.saved").arg(paths.size()), kMessageMs);
}

// The visible models of the plate with their supports, holes and rafts, for Lychee Slicer.
void MainWindow::exportLychee(QString path) {
  std::vector<rs::LycheeExportModel> models;
  for (int i = 0; i < scene_.count(); ++i) {
    const ModelItem& it = scene_.at(i);
    if (!it.visible) continue;
    rs::LycheeExportModel m;
    m.name = it.name.toStdString();
    m.mesh = it.base;
    m.pl = it.pl;
    m.supports = scene_.supportsWorld(i);
    m.holes = it.holes;
    if (it.supports && it.supports->raft) {
      m.raft = true;
      m.raftThickness = it.supports->raftThickness;
      m.raftMargin = it.supports->raftMargin;
      m.raftShape = static_cast<rs::RaftShape>(it.supports->raftShape);
    }
    models.push_back(std::move(m));
  }
  if (models.empty()) {
    statusBar()->showMessage(u8("export.noModels"), 4000);
    return;
  }
  const QString name = projectName_.isEmpty() ? "export" : uniqueFileStems({projectName_}).first();
  if (!exportDir.isEmpty()) path = QDir(exportDir).filePath("export.lys");
  else if (path.isEmpty())
    path = QFileDialog::getSaveFileName(this, u8("export.lychee"), state_.lastDir + "/" + name + ".lys", u8("export.lycheeFilter"));
  if (path.isEmpty()) return;
  std::string err;
  bool ok = false;
  const std::string scene = QDir(QCoreApplication::applicationDirPath()).filePath("lychee/scene.json").toStdString();
  runBusy(u8("export.lycheeBusy"), [&] {
    constexpr int kPreview = 512;  // as Lychee's own
    std::vector<uint8_t> rgb;
    rs::renderPreviewRGB(scene_.combinedWorld(false), kPreview, rgb);
    QByteArray png;
    QBuffer out(&png);
    out.open(QIODevice::WriteOnly);
    QImage(rgb.data(), kPreview, kPreview, kPreview * 3, QImage::Format_RGB888).save(&out, "PNG");
    ok = rs::saveLycheeProject(QDir::toNativeSeparators(path).toStdString(), scene, models, {png.begin(), png.end()}, err);
  });
  if (!ok) return warn("Lychee", QString::fromStdString(err));
  statusBar()->showMessage(u8("export.lycheeSaved").arg(QDir::toNativeSeparators(path)), 8000);
}

void MainWindow::autoArrange(Scene::ArrangeAlign align) {
  std::vector<std::string> warnings;
  scene_.arrange(state_.printer, gap_ ? gap_->value() : 5.0, &warnings, align);
  if (!warnings.empty()) statusBar()->showMessage(u8("arrange.noRoom"), 5000);
}

void MainWindow::printerChanged() {
  view_->setPrinter(state_.printer);
  rebuildPrinterTabs();
  refreshProfiles();
  refreshStatus();
  slicePage_->markStale();
  refreshSlicePageIfShown();
}

void MainWindow::runSetupWizard() {
  constexpr int kCardWidth = 560;
  constexpr int kDimAlpha = 140;
  if (setupDim_) return setupDim_->raise();
  // a card over the dimmed 3D view, not a window of its own
  setupDim_ = new QWidget(view_);
  setupDim_->setAttribute(Qt::WA_NoMousePropagation);  // clicks on the card never reach the 3D view under it
  setupDim_->setAutoFillBackground(true);  // a style sheet background is not drawn over the GL view
  QPalette dim = setupDim_->palette();
  dim.setColor(QPalette::Window, QColor(0, 0, 0, kDimAlpha));
  setupDim_->setPalette(dim);
  auto* wiz = new SetupWizard(state_, setupDim_);
  wiz->setWindowFlags(Qt::Widget);
  wiz->setObjectName("setupCard");
  wiz->setFixedWidth(kCardWidth);
  (new QGridLayout(setupDim_))->addWidget(wiz, 0, 0, Qt::AlignCenter);
  connect(wiz, &QWizard::finished, this, [this] {
    state_.save();
    printerChanged();
    showManager();
    setupDim_->deleteLater();
  });
  layoutOverlays();
  setupDim_->show();
}

void MainWindow::selectPrinter(const std::string& id) {
  const profile::Scope note("printer.select");
  if (!state_.selectPrinter(id)) return;
  state_.save();
  printerChanged();
}

void MainWindow::showSlicePage() {
  slicePage_->refresh();
  stack_->setCurrentIndex(1);
  slicePage_->setFocusPolicy(Qt::StrongFocus);  // so Up / Down / PageUp / PageDown reach the layer slider
  slicePage_->setFocus();
  if (modes_->currentIndex() != kModeSlice) modes_->setCurrentIndex(kModeSlice);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
  if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
  QStringList paths;
  for (const QUrl& u : e->mimeData()->urls())
    if (u.isLocalFile()) paths << u.toLocalFile();
  if (!paths.isEmpty()) loadModels(paths);
}

// --- repair, hollowing, drain holes

struct MainWindow::MeshJob {
  // One per distinct mesh (and, for hollowing, size): copies of a model stay copies.
  struct Task {
    std::vector<int> rows;
    std::shared_ptr<rs::Mesh> base, solid;
    rs::Vec3 scale;
    std::shared_ptr<rs::Mesh> result, resultSolid;
    rs::MeshCheck check;
    std::vector<uint32_t> crossing;  // the triangles of `base` that cross others (Check)
    rs::RepairReport repair;
    rs::HollowReport hollow;
    rs::WrapReport wrap;
  };
  MeshAction action = MeshAction::Check;
  std::vector<Task> tasks;
  rs::RepairOptions repairOptions;
  rs::HollowOptions hollowOptions;
  rs::WrapOptions wrapOptions;
  rs::HollowControl ctl;
  std::atomic<int> current{0};
  std::future<void> fut;
  QTimer tick;
  QElapsedTimer timer;
  ~MeshJob() {
    ctl.cancel = true;
    if (fut.valid()) fut.wait();
  }
};

namespace {

rs::Mat3 diagonal(double x, double y, double z) {
  rs::Mat3 m;
  m.m[0] = x;
  m.m[4] = y;
  m.m[8] = z;
  return m;
}

}  // namespace

QWidget* MainWindow::buildRepairPage(QWidget* header) {
  auto* detect = new QPushButton(u8("repair.find"));
  detect->setObjectName("primary");
  tips_.push_back({detect, "repair.detect"});
  header->layout()->addWidget(detect);

  auto* page = new QWidget;
  auto* v = new QVBoxLayout(page);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(0);
  v->addWidget(header);
  auto* body = new QWidget;
  auto* f = new QVBoxLayout(body);
  f->setContentsMargins(14, 2, 12, 8);
  f->setSpacing(8);
  repairInfo_ = new QLabel;
  repairInfo_->setObjectName("muted");
  repairInfo_->setWordWrap(true);
  repairInfo_->setTextFormat(Qt::RichText);
  repairInfo_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  f->addWidget(repairInfo_);
  auto* basic = new QPushButton(u8("repair.basicButton"));
  basic->setObjectName("primary");
  basic->setMinimumHeight(34);
  basic->setToolTip(u8("repair.basicButton.tip"));
  tips_.push_back({basic, "repair.basic"});
  f->addWidget(basic);
  // the extended repair: the basic one, the cracks sewn up, the dust and the parts inside removed
  auto* extTitle = new QLabel(u8("repair.extended.title"));
  extTitle->setObjectName("section");
  f->addSpacing(6);
  f->addWidget(extTitle);
  auto* extNote = new QLabel(u8("repair.extended.note"));
  extNote->setObjectName("muted");
  extNote->setWordWrap(true);
  f->addWidget(extNote);
  auto number = [&](const char* label, const char* tip, const char* key, double lo, double hi, double step, int dec,
                    double first) {
    auto* r = new QHBoxLayout;
    r->addWidget(new QLabel(u8(label)));
    QDoubleSpinBox* s = dspin(lo, hi, step, dec, u8("unit.mm"));
    s->setValue(appSettings().value(key, first).toDouble());
    s->setToolTip(u8(tip));
    const QString k = key;
    connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [k](double x) { appSettings().setValue(k, x); });
    r->addWidget(s, 1);
    f->addLayout(r);
    return s;
  };
  repairStitch_ = number("repair.extended.stitch", "repair.extended.stitch.tip", "repair/stitch", 0.01, 2, 0.01, 2, 0.05);
  repairDust_ = number("repair.extended.dust", "repair.extended.dust.tip", "repair/minPart", 0, 20, 0.5, 1, 1.0);
  auto* extended = new QPushButton(u8("repair.extended.button"));
  extended->setMinimumHeight(30);
  tips_.push_back({extended, "repair.extended"});
  f->addWidget(extended);
  // the wrap: one closed outer surface, the narrow gaps closed over and what lies inside filled
  auto* wrapTitle = new QLabel(u8("repair.wrap.title"));
  wrapTitle->setObjectName("section");
  f->addSpacing(6);
  f->addWidget(wrapTitle);
  auto* wrapNote = new QLabel(u8("repair.wrap.note"));
  wrapNote->setObjectName("muted");
  wrapNote->setWordWrap(true);
  f->addWidget(wrapNote);
  auto* gr = new QHBoxLayout;
  gr->addWidget(new QLabel(u8("repair.wrap.gap")));
  wrapGap_ = dspin(0.1, 10, 0.1, 1, u8("unit.mm"));
  wrapGap_->setValue(appSettings().value("repair/wrapGap", rs::WrapOptions{}.gap).toDouble());
  wrapGap_->setToolTip(u8("repair.wrap.gap.tip"));
  connect(wrapGap_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
          [](double g) { appSettings().setValue("repair/wrapGap", g); });
  gr->addWidget(wrapGap_, 1);
  f->addLayout(gr);
  auto* wrap = new QPushButton(u8("repair.wrap.button"));
  wrap->setMinimumHeight(30);
  tips_.push_back({wrap, "repair.wrap"});
  f->addWidget(wrap);
  f->addStretch(1);
  v->addWidget(body, 1);
  return page;
}

namespace {

// the infill presets in the settings (hollow/preset/<id>/<key>) and on the screen, in the order of rs::InfillPreset
constexpr const char* kInfillPresetIds[3] = {"light", "medium", "strong"};
constexpr const char* kInfillPresetNames[3] = {"hollow.infillPreset.light", "hollow.infillPreset.medium",
                                               "hollow.infillPreset.strong"};
// the numbers of a preset: their key in the settings, their label, where they go and what they may be
struct InfillNumber {
  const char* key;
  const char* label;
  double rs::HollowOptions::*member;
  double lo, hi;
};
const InfillNumber kInfillNumbers[4] = {{"cell", "hollow.infillCell", &rs::HollowOptions::infillCell, 3, 50},
                                        {"cellZ", "hollow.infillCellZ", &rs::HollowOptions::infillCellZ, 3, 50},
                                        {"post", "hollow.infillThickness", &rs::HollowOptions::infillThickness, 0.5, 10},
                                        {"brace", "hollow.infillBraceThickness",
                                         &rs::HollowOptions::infillBraceThickness, 0.5, 10}};

}  // namespace

rs::RepairOptions MainWindow::extendedRepairOptions() const {
  rs::RepairOptions o;
  o.removeExcess = true;
  o.stitch = repairStitch_ ? repairStitch_->value() : 0.05;
  o.minPartSize = repairDust_ ? repairDust_->value() : 1.0;
  return o;
}

rs::HollowOptions MainWindow::hollowInfillOptions() const {
  rs::HollowOptions o = infillPresets_[infillPreset_];
  o.wall = rs::HollowOptions{}.wall;
  o.infill = static_cast<rs::InfillKind>(hollowInfill_->currentData().toInt());
  return o;
}

void MainWindow::loadInfillPresets() {
  QSettings st = appSettings();
  for (int i = 0; i < 3; ++i) rs::applyInfillPreset(infillPresets_[i], static_cast<rs::InfillPreset>(i));
  // the one set of numbers the lattice had before its presets: the medium preset takes it
  if ((st.contains("hollow/infillCell") || st.contains("hollow/infillThickness")) &&
      !st.contains("hollow/preset/medium/cell")) {
    const double cell = st.value("hollow/infillCell", 8.0).toDouble();
    const double rod = st.value("hollow/infillThickness", 1.2).toDouble();
    st.setValue("hollow/preset/medium/cell", cell);
    st.setValue("hollow/preset/medium/cellZ", cell);
    st.setValue("hollow/preset/medium/post", rod);
    st.setValue("hollow/preset/medium/brace", rod);
    st.remove("hollow/infillCell");
    st.remove("hollow/infillThickness");
  }
  for (int i = 0; i < 3; ++i)
    for (const InfillNumber& n : kInfillNumbers) {
      const QString key = QString("hollow/preset/%1/%2").arg(kInfillPresetIds[i], n.key);
      if (!st.contains(key)) continue;
      const double x = st.value(key).toDouble();
      if (std::isfinite(x) && x >= n.lo && x <= n.hi) infillPresets_[i].*n.member = x;
    }
  infillPreset_ = std::clamp(st.value("hollow/infillPreset", 1).toInt(), 0, 2);
}

// One row per preset; the cursor over a row shows its numbers and its operations: its window, its numbers back.
void MainWindow::refreshInfillPresetList() {
  const QSignalBlocker block(infillPresetList_);
  infillPresetList_->clear();
  for (int i = 0; i < 3; ++i) {
    auto* item = new QListWidgetItem;
    item->setSizeHint(QSize(0, 30));
    infillPresetList_->addItem(item);
    auto reset = [this, i] {
      rs::applyInfillPreset(infillPresets_[i], static_cast<rs::InfillPreset>(i));
      appSettings().remove(QString("hollow/preset/%1").arg(kInfillPresetIds[i]));
      QTimer::singleShot(0, this, &MainWindow::refreshInfillPresetList);  // out of the click on the row's own button
    };
    QWidget* row = hoverRow(u8(kInfillPresetNames[i]),
                            {{Ico::Gear, u8("hollow.preset.settings"), [this, i] { infillPresetSettings(i); }},
                             {Ico::Reset, u8("hollow.preset.reset"), reset}});
    QString tip = QString("<b>%1</b>").arg(u8(kInfillPresetNames[i]).toHtmlEscaped());
    for (const InfillNumber& n : kInfillNumbers)
      tip += QString("<br>%1: %2%3").arg(u8(n.label)).arg(infillPresets_[i].*n.member, 0, 'f', 1).arg(u8("unit.mm"));
    row->setToolTip(tip);
    infillPresetList_->setItemWidget(item, row);
  }
  infillPresetList_->setCurrentRow(infillPreset_);
  // as tall as its rows: the panel scrolls, not the list
  infillPresetList_->setFixedHeight(30 * infillPresetList_->count() + 2 * infillPresetList_->frameWidth());
}

void MainWindow::pickInfillPreset(int i) {
  if (i < 0 || i > 2) return;
  infillPreset_ = i;
  appSettings().setValue("hollow/infillPreset", i);
  const QSignalBlocker block(infillPresetList_);
  infillPresetList_->setCurrentRow(i);
}

void MainWindow::infillPresetSettings(int i) {
  if (i < 0 || i > 2) return;
  pickInfillPreset(i);
  QDoubleSpinBox* const boxes[4] = {hollowInfillCell_, hollowInfillCellZ_, hollowInfillThickness_,
                                    hollowInfillBraceThickness_};
  for (int k = 0; k < 4; ++k) {
    const QSignalBlocker block(boxes[k]);
    boxes[k]->setMinimum(kInfillNumbers[k].lo);  // syncInfillFields sets the braces' own again
    boxes[k]->setValue(infillPresets_[i].*kInfillNumbers[k].member);
  }
  syncInfillFields();
  infillPresets_[i].infillCellZ = hollowInfillCellZ_->value();  // as the window shows it (raised for the braces)
  infillPresetDlg_->setWindowTitle(u8("hollow.preset.title").arg(u8(kInfillPresetNames[i])));
  infillPresetDlg_->exec();
  refreshInfillPresetList();  // the tooltips show the numbers as they are now
}

void MainWindow::syncInfillFields() {
  const auto kind = static_cast<rs::InfillKind>(hollowInfill_->currentData().toInt());
  const bool on = kind != rs::InfillKind::None, rods = on && kind != rs::InfillKind::Posts;
  infillPresetList_->setEnabled(on);
  hollowInfillCellZ_->setEnabled(rods);
  hollowInfillBraceThickness_->setEnabled(rods);
  hollowInfillBraceLabel_->setText(
      u8(kind == rs::InfillKind::Cubic ? "hollow.infillBarThickness" : "hollow.infillBraceThickness"));
  // braces lower than 45 degrees are not made: in the window the height step of the braces is never under the cell.
  // Quiet: the fields may still show another preset than the one picked since; the window stores what it raised.
  const QSignalBlocker block(hollowInfillCellZ_);
  hollowInfillCellZ_->setMinimum(kind == rs::InfillKind::Braced ? hollowInfillCell_->value() : kInfillNumbers[1].lo);
}

QWidget* MainWindow::buildHollowPage() {
  auto* page = new QWidget;
  auto* f = new QVBoxLayout(page);
  f->setContentsMargins(14, 6, 14, 8);
  f->setSpacing(6);
  auto* wr = new QHBoxLayout;
  wr->addWidget(new QLabel(u8("hollow.wall")));
  hollowWall_ = dspin(0.5, 20, 0.5, 1, u8("unit.mm"));
  hollowWall_->setValue(appSettings().value("hollow/wall", 2.0).toDouble());
  wr->addWidget(hollowWall_, 1);
  f->addLayout(wr);
  auto* dr = new QHBoxLayout;
  dr->addWidget(new QLabel(u8("hollow.accuracy")));
  hollowDetail_ = new QComboBox;
  hollowDetail_->addItem(u8("hollow.draft"), 2.0);
  hollowDetail_->addItem(u8("hollow.normal"), 3.0);
  hollowDetail_->addItem(u8("hollow.high"), 5.0);
  hollowDetail_->setCurrentIndex(1);
  hollowDetail_->setToolTip(u8("hollow.accuracy.tip"));
  dr->addWidget(hollowDetail_, 1);
  f->addLayout(dr);
  auto* ir = new QHBoxLayout;
  ir->addWidget(new QLabel(u8("hollow.infill")));
  hollowInfill_ = new QComboBox;
  hollowInfill_->addItem(u8("hollow.infill.none"), static_cast<int>(rs::InfillKind::None));
  hollowInfill_->addItem(u8("hollow.infill.braced"), static_cast<int>(rs::InfillKind::Braced));
  hollowInfill_->addItem(u8("hollow.infill.cubic"), static_cast<int>(rs::InfillKind::Cubic));
  hollowInfill_->addItem(u8("hollow.infill.posts"), static_cast<int>(rs::InfillKind::Posts));
  hollowInfill_->setCurrentIndex(std::max(
      0, hollowInfill_->findData(appSettings().value("hollow/infill", static_cast<int>(rs::InfillKind::Braced)).toInt())));
  hollowInfill_->setToolTip(u8("hollow.infill.tip"));
  ir->addWidget(hollowInfill_, 1);
  f->addLayout(ir);
  // the infill presets, listed as the support presets are: pick one, the cursor over a row shows its numbers and its
  // operations; the steps and rods of a preset are in a window of their own, as the numbers of a support preset
  loadInfillPresets();
  auto* presetsTitle = new QLabel(u8("hollow.infillPreset"));
  presetsTitle->setObjectName("muted");
  presetsTitle->setToolTip(u8("hollow.infillPreset.tip"));
  f->addWidget(presetsTitle);
  infillPresetList_ = new QListWidget;
  followPickedRow(infillPresetList_);
  infillPresetList_->setObjectName("presetList");
  f->addWidget(infillPresetList_);
  {
    hollowInfillCell_ = dspin(3, 50, 0.5, 1, u8("unit.mm"));
    hollowInfillCellZ_ = dspin(3, 50, 0.5, 1, u8("unit.mm"));
    hollowInfillThickness_ = dspin(0.5, 10, 0.1, 1, u8("unit.mm"));
    hollowInfillBraceThickness_ = dspin(0.5, 10, 0.1, 1, u8("unit.mm"));
    auto withTip = [](QLabel* l, QWidget* field, const char* tip) {
      l->setToolTip(u8(tip));
      field->setToolTip(u8(tip));
      return l;
    };
    std::vector<std::pair<QWidget*, QString>> sections;
    auto* steps = new QWidget;
    FieldGrid sg(steps);
    withTip(sg.add(u8("hollow.infillCell"), hollowInfillCell_), hollowInfillCell_, "hollow.infillCell.tip");
    withTip(sg.add(u8("hollow.infillCellZ"), hollowInfillCellZ_), hollowInfillCellZ_, "hollow.infillCellZ.tip");
    sg.stretch();
    sections.push_back({steps, u8("hollow.section.steps")});
    auto* rods = new QWidget;
    FieldGrid rg(rods);
    withTip(rg.add(u8("hollow.infillThickness"), hollowInfillThickness_), hollowInfillThickness_,
            "hollow.infillThickness.tip");
    hollowInfillBraceLabel_ = withTip(rg.add(u8("hollow.infillBraceThickness"), hollowInfillBraceThickness_),
                                      hollowInfillBraceThickness_, "hollow.infillBraceThickness.tip");
    rg.stretch();
    sections.push_back({rods, u8("hollow.section.rods")});
    infillPresetDlg_ = new QDialog(this);
    infillPresetDlg_->resize(560, 300);
    auto* done = new QPushButton(u8("common.done"));
    done->setObjectName("primary");
    done->setDefault(true);
    connect(done, &QPushButton::clicked, infillPresetDlg_, &QDialog::accept);
    auto* dv = new QVBoxLayout(infillPresetDlg_);
    dv->setContentsMargins(0, 0, 0, 0);
    dv->setSpacing(0);
    dv->addWidget(sideNavPages(sections), 1);
    dv->addWidget(dialogFoot({done}));
  }
  // an edit goes to the chosen preset, here and next time
  QDoubleSpinBox* const infillBoxes[4] = {hollowInfillCell_, hollowInfillCellZ_, hollowInfillThickness_,
                                          hollowInfillBraceThickness_};
  for (int k = 0; k < 4; ++k)
    connect(infillBoxes[k], qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, k](double v) {
      infillPresets_[infillPreset_].*kInfillNumbers[k].member = v;
      appSettings().setValue(QString("hollow/preset/%1/%2").arg(kInfillPresetIds[infillPreset_], kInfillNumbers[k].key), v);
      if (k != 0) return;
      syncInfillFields();  // the cell is the lowest height step of the braces: it may have raised it
      infillPresets_[infillPreset_].infillCellZ = hollowInfillCellZ_->value();
      appSettings().setValue(QString("hollow/preset/%1/cellZ").arg(kInfillPresetIds[infillPreset_]),
                             hollowInfillCellZ_->value());
    });
  connect(hollowInfill_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
    appSettings().setValue("hollow/infill", hollowInfill_->currentData().toInt());
    syncInfillFields();
  });
  connect(infillPresetList_, &QListWidget::currentRowChanged, this, [this](int row) { pickInfillPreset(row); });
  connect(infillPresetList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int row = infillPresetList_->row(it);
    QTimer::singleShot(0, this, [this, row] { infillPresetSettings(row); });
  });
  refreshInfillPresetList();
  syncInfillFields();
  auto* run = new QPushButton(u8("hollow.makeButton"));
  run->setObjectName("primary");
  run->setMinimumHeight(30);
  auto* remove = new QPushButton(u8("hollow.remove"));
  tips_.push_back({run, "hollow.run"});
  tips_.push_back({remove, "hollow.remove"});
  f->addWidget(run);
  f->addWidget(remove);
  hollowInfo_ = new QLabel;
  hollowInfo_->setObjectName("muted");
  hollowInfo_->setWordWrap(true);
  f->addWidget(hollowInfo_);
  connect(hollowWall_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
          [](double w) { appSettings().setValue("hollow/wall", w); });
  return page;
}

QWidget* MainWindow::buildHolePage() {
  auto* page = new QWidget;
  auto* f = new QVBoxLayout(page);
  f->setContentsMargins(14, 6, 14, 8);
  f->setSpacing(6);
  auto* hint = new QLabel(u8("hole.click.tip"));
  hint->setObjectName("muted");
  hint->setWordWrap(true);
  f->addWidget(hint);
  auto* dr = new QHBoxLayout;
  dr->addWidget(new QLabel(u8("hole.diameter")));
  holeDiameter_ = dspin(0.5, 30, 0.5, 1, u8("unit.mm"));
  holeDiameter_->setValue(appSettings().value("hole/diameter", 3.0).toDouble());
  dr->addWidget(holeDiameter_, 1);
  f->addLayout(dr);
  auto* lr = new QHBoxLayout;
  lr->addWidget(new QLabel(u8("hole.depth")));
  holeDepth_ = dspin(0.5, 100, 0.5, 1, u8("unit.mm"));
  holeDepth_->setValue(appSettings().value("hole/depth", 5.0).toDouble());
  holeDepth_->setToolTip(u8("hole.depth.tip"));
  lr->addWidget(holeDepth_, 1);
  f->addLayout(lr);
  auto* clear = new QPushButton(u8("hole.remove"));
  tips_.push_back({clear, "hole.clear"});
  f->addWidget(clear);
  holeInfo_ = new QLabel;
  holeInfo_->setObjectName("muted");
  holeInfo_->setWordWrap(true);
  f->addWidget(holeInfo_);
  connect(holeDiameter_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
          [](double d) { appSettings().setValue("hole/diameter", d); });
  connect(holeDepth_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
          [](double d) { appSettings().setValue("hole/depth", d); });
  connect(view_, &Viewport::holeAddRequested, this, &MainWindow::addHoleAt);
  connect(view_, &Viewport::holeRemoveRequested, this, [this](int i, int k) {
    scene_.removeHole(i, k);
    statusBar()->showMessage(u8("hole.removed"), 3000);
  });
  return page;
}

void MainWindow::refreshToolPanels() {
  if (panel_ == ToolPanel::None) return;
  if (panel_ == ToolPanel::Copy) return refreshCopyPanel();
  if (panel_ == ToolPanel::Cut) return refreshCutPanel();
  const std::vector<int> rows = supportTargets();
  if (panel_ == ToolPanel::Hollow && hollowInfo_) {
    if (rows.empty()) {
      hollowInfo_->setText(u8("common.noModels"));
    } else {
      double now = 0, solid = 0;
      int hollow = 0;
      for (int i : rows) {
        const ModelItem& m = scene_.at(i);
        const double v = m.local ? std::fabs(m.local->volume()) : 0;
        now += v;
        if (m.solid) {
          ++hollow;
          solid += std::fabs(m.solid->volume() * m.pl.scale.x * m.pl.scale.y * m.pl.scale.z);
        } else {
          solid += v;
        }
      }
      hollowInfo_->setText(hollow ? u8("hollow.savedResin")
                                        .arg(now / 1000.0, 0, 'f', 1)
                                        .arg(solid / 1000.0, 0, 'f', 1)
                                        .arg(hollow)
                                        .arg(rows.size())
                                  : u8("hollow.solid")
                                        .arg(now / 1000.0, 0, 'f', 1));
    }
  }
  if (panel_ == ToolPanel::Hole && holeInfo_) {
    int holes = 0;
    bool hollowWithout = false;
    for (int i : rows) {
      const ModelItem& m = scene_.at(i);
      holes += static_cast<int>(m.holes.size());
      hollowWithout |= m.solid && m.holes.empty();
    }
    QString t = u8("hole.count").arg(holes);
    if (hollowWithout) t += u8("hole.needed");
    holeInfo_->setText(t);
  }
  if (floatPanel_->isVisible()) floatPanel_->adjustSize();
}

void MainWindow::showCrossings() {
  if (!view_) return;
  rs::Mesh marks;
  if (!crossings_.empty() && modes_ && modes_->currentIndex() == kModeRepair)
    for (int i : supportTargets()) {
      const ModelItem& m = scene_.at(i);
      const auto found = crossings_.find(m.base.get());
      if (found == crossings_.end() || found->second.first != m.base) continue;  // changed since the check
      for (uint32_t k : found->second.second) {
        if (k >= m.base->t.size()) continue;
        const rs::Tri& t = m.base->t[k];
        const uint32_t n = static_cast<uint32_t>(marks.v.size());
        for (uint32_t v : {t.a, t.b, t.c}) marks.v.push_back(rs::placePoint(m.pl, m.base->v[v]));
        marks.t.push_back({n, n + 1, n + 2});
      }
    }
  view_->setCrossingMarks(marks);
}

void MainWindow::refreshRepairPanel() {
  showCrossings();  // they follow the models, and go with the repair mode
  if (!repairInfo_ || !modes_ || modes_->currentIndex() != kModeRepair) return;
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    repairInfo_->setText(u8("common.noModels"));
    return;
  }
  const QString plain = theme::neutral(QColor("#d8dade")).name(), bad = theme::signal(QColor("#e26a6a")).name();
  QString html;
  std::map<const rs::Mesh*, bool> shown;
  int listed = 0, hidden = 0;
  bool crossing = false;
  for (int i : rows) {
    const ModelItem& m = scene_.at(i);
    if (shown[m.base.get()]) continue;  // copies have the same errors
    shown[m.base.get()] = true;
    if (listed == 6) {
      ++hidden;
      continue;
    }
    ++listed;
    html += "<p style='margin:8px 0 2px 0; color:" + plain + "'>" + m.name.toHtmlEscaped() + "</p>";
    const auto found = checks_.find(m.base.get());
    if (found == checks_.end()) {
      html += "<p style='margin:0'>" + u8("repair.notChecked") + "</p>";
      continue;
    }
    const rs::MeshCheck& c = found->second.second;
    html += "<table width='100%' cellspacing='0' cellpadding='1'>";
    auto row = [&](const QString& name, int n) {
      html += QString("<tr><td>%1</td><td align='right' style='color:%2'>%3</td></tr>")
                  .arg(name, n ? bad : plain)
                  .arg(n);
    };
    row(u8("tool.shells"), c.excessShells);
    row(u8("repair.holes"), c.holes);
    row(u8("repair.badEdges"), c.badEdges);
    row(u8("repair.flippedEdges"), c.flippedEdges);
    row(u8("repair.duplicates"), c.duplicates);
    if (c.selfIntersections >= 0) row(u8("repair.selfIntersections"), c.selfIntersections);
    crossing |= c.selfIntersections > 0;
    html += "</table>";
  }
  if (hidden) html += "<p>" + u8("repair.more").arg(hidden) + "</p>";
  if (crossing) html += "<p>" + u8("repair.selfIntersections.note") + "</p>";
  repairInfo_->setText(html);
}

void MainWindow::jobEnded(bool ok) {
  auto done = std::move(jobDone_);
  jobDone_ = nullptr;
  if (done) done(ok);
}

// --- boolean operations: the long part runs on another thread; the operands are copies, the result is applied only
// when the models are still as they were.

struct MainWindow::BoolJob {
  std::vector<int> rows;
  int primary = -1;
  rs::BoolOp op = rs::BoolOp::Union;
  std::vector<std::shared_ptr<rs::Mesh>> bases;  // of the rows, to see whether a model was replaced meanwhile
  std::vector<rs::Placement> places;
  std::vector<rs::Mesh> operands;  // the main model first
  rs::Mesh result;
  rs::BoolReport report;
  std::atomic<bool> cancel{false};
  bool failed = false;
  bool big = false;  // many triangles: the calculation may take minutes
  std::future<void> fut;
  QTimer tick;
};

void MainWindow::runBooleanJob(rs::BoolOp op) {
  if (boolJob_ || meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("common.waitOperation"), 4000);
    return;
  }
  if (scene_.selectedCount() < 2) {
    showToast({u8("boolean.needTwo")}, false);
    return;
  }
  size_t triangles = 0;
  for (int r : scene_.selection()) {
    const rs::MeshCheck c = rs::checkMesh(scene_.at(r).world());
    if (c.openEdges > 0 || c.flippedEdges > 0) {  // the result of a boolean on such a model is garbage
      showToast({u8("boolean.notClosed").arg(scene_.at(r).name)}, false);
      return;
    }
    triangles += scene_.at(r).local ? scene_.at(r).local->t.size() : 0;
  }
  auto job = std::make_shared<BoolJob>();
  job->big = triangles > 60000;
  job->rows = scene_.selection();
  job->primary = scene_.selected();
  job->op = op;
  job->operands.push_back(placedCopy(scene_.at(job->primary)));
  for (int r : job->rows) {
    job->bases.push_back(scene_.at(r).base);
    job->places.push_back(scene_.at(r).pl);
    if (r != job->primary) job->operands.push_back(placedCopy(scene_.at(r)));
  }
  job->fut = std::async(std::launch::async, [j = job.get()] {
    try {
      rs::Mesh acc = std::move(j->operands[0]);
      for (size_t k = 1; k < j->operands.size(); ++k) {
        acc = rs::booleanMesh(acc, j->operands[k], j->op, &j->report, 400000, &j->cancel);
        if (j->report.tooBig || j->report.cancelled || acc.empty()) break;
      }
      j->result = std::move(acc);
    } catch (const std::exception&) {  // out of memory on a huge pair
      j->failed = true;
    }
  });
  boolJob_ = job;
  connect(&job->tick, &QTimer::timeout, this, &MainWindow::boolTick);
  job->tick.start(100);
  boolTick();
}

void MainWindow::boolTick() {
  const std::shared_ptr<BoolJob> job = boolJob_;
  if (!job) return;
  if (job->fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    showProgress(job->big ? u8("boolean.runningLong") : u8("boolean.running"), 0, 0,
                 [job] { job->cancel = true; });
    return;
  }
  job->tick.stop();
  job->fut.get();
  boolJob_.reset();
  hideProgress();
  bool same = true;  // the operands must be what they were when the job started
  for (size_t i = 0; i < job->rows.size() && same; ++i) {
    const int r = job->rows[i];
    if (r >= scene_.count()) {
      same = false;
      break;
    }
    const rs::Placement& a = scene_.at(r).pl;
    const rs::Placement& b = job->places[i];
    same = scene_.at(r).base == job->bases[i] && rs::length(a.position - b.position) < 1e-9 &&
           rs::length(a.rotationDeg - b.rotationDeg) < 1e-9 && rs::length(a.scale - b.scale) < 1e-9;
  }
  QString line;
  bool ok = false;
  if (job->failed) line = u8("boolean.noMemory");
  else if (job->report.cancelled) line = u8("common.cancelledDone");
  else if (job->report.tooBig) line = u8("boolean.tooBig");
  else if (job->result.empty()) line = u8("boolean.empty");
  else if (!same) line = u8("boolean.changed");
  else ok = scene_.replaceByBoolean(job->rows, job->primary, job->op, std::move(job->result));
  if (ok) line = u8("boolean.done");
  showToast({line}, ok);
  statusBar()->showMessage(line, 5000);
}

void MainWindow::runMeshJob(MeshAction action, const rs::RepairOptions& options, const rs::HollowOptions* hollow) {
  if (boolJob_ || meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("common.waitOperation"), 4000);
    return;
  }
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    statusBar()->showMessage(u8("common.noModels"), 4000);
    return;
  }
  auto job = std::make_shared<MeshJob>();
  job->action = action;
  job->repairOptions = options;
  if (action == MeshAction::Hollow) {
    if (hollow) {
      job->hollowOptions = *hollow;
    } else {
      job->hollowOptions.wall = hollowWall_->value();
      job->hollowOptions.voxel = hollowWall_->value() / hollowDetail_->currentData().toDouble();
      const rs::HollowOptions infill = hollowInfillOptions();
      job->hollowOptions.infill = infill.infill;
      job->hollowOptions.infillCell = infill.infillCell;
      job->hollowOptions.infillCellZ = infill.infillCellZ;
      job->hollowOptions.infillThickness = infill.infillThickness;
      job->hollowOptions.infillBraceThickness = infill.infillBraceThickness;
    }
  }
  if (action == MeshAction::Wrap && wrapGap_) job->wrapOptions.gap = wrapGap_->value();
  // the wall of a cavity and the gap of a wrap are meant in mm on the plate: copies of another size are apart
  const bool bySize = action == MeshAction::Hollow || action == MeshAction::Wrap ||
                      (action == MeshAction::Repair && (options.stitch > 0 || options.minPartSize > 0));
  for (int i : rows) {
    const ModelItem& m = scene_.at(i);
    const rs::Vec3 size{std::fabs(m.pl.scale.x), std::fabs(m.pl.scale.y), std::fabs(m.pl.scale.z)};
    auto same = std::find_if(job->tasks.begin(), job->tasks.end(), [&](const MeshJob::Task& t) {
      return t.base == m.base && (!bySize || rs::length(t.scale - size) < 1e-9);
    });
    if (same == job->tasks.end()) {
      job->tasks.emplace_back();
      same = job->tasks.end() - 1;
      same->base = m.base;
      same->solid = m.solid;
      same->scale = size;
    }
    same->rows.push_back(i);
  }
  MeshJob* j = job.get();
  job->timer.start();
  job->fut = std::async(std::launch::async, [j] {
    for (size_t k = 0; k < j->tasks.size() && !j->ctl.cancel; ++k) {
      j->current = static_cast<int>(k);
      j->ctl.percent = 0;
      MeshJob::Task& t = j->tasks[k];
      if (j->action == MeshAction::Check) {
        t.check = rs::checkMesh(*t.base);
        rs::SelfIntersections si = rs::findSelfIntersections(*t.base);
        t.check.selfIntersections = static_cast<int>(si.pairs);
        t.crossing = std::move(si.triangles);
      } else if (j->action == MeshAction::Repair) {
        // the distances of the extended repair are mm on the plate: in the mesh they are smaller when it is enlarged
        rs::RepairOptions ro = j->repairOptions;
        const double grow = std::max({std::fabs(t.scale.x), std::fabs(t.scale.y), std::fabs(t.scale.z)});
        if (grow > 0) {
          ro.stitch /= grow;
          ro.minPartSize /= grow;
        }
        t.result = std::make_shared<rs::Mesh>(rs::repairMesh(*t.base, &t.repair, ro));
        if (t.solid) t.resultSolid = std::make_shared<rs::Mesh>(rs::repairMesh(*t.solid, nullptr, ro));
      } else if (j->action == MeshAction::Wrap) {
        // a hollow model is wrapped as the solid it was: the wrap would fill its cavity anyway
        rs::Mesh sized = t.solid ? *t.solid : *t.base;
        sized.transform(diagonal(t.scale.x, t.scale.y, t.scale.z));
        rs::Mesh wrapped = rs::wrapMesh(sized, j->wrapOptions, &t.wrap, &j->ctl);
        if (wrapped.empty()) continue;
        // the wrap lies within a cell of the mesh, below it too: the bottom goes back where it was
        wrapped.translate({0, 0, sized.bounds().mn.z - wrapped.bounds().mn.z});
        wrapped.transform(diagonal(1.0 / t.scale.x, 1.0 / t.scale.y, 1.0 / t.scale.z));
        t.result = std::make_shared<rs::Mesh>(std::move(wrapped));
      } else {
        // the wall is meant in mm on the plate, so the cavity is worked out at the size the model has now
        const std::shared_ptr<rs::Mesh> source = t.solid ? t.solid : t.base;
        rs::Mesh closed = *source;
        if (!rs::checkMesh(closed).ok() || closed.volume() <= 0) closed = rs::repairMesh(closed, &t.repair);
        rs::Mesh sized = closed;
        sized.transform(diagonal(t.scale.x, t.scale.y, t.scale.z));
        rs::Mesh shell = rs::hollowShell(sized, j->hollowOptions, &t.hollow, &j->ctl);
        if (shell.empty()) continue;
        shell.transform(diagonal(1.0 / t.scale.x, 1.0 / t.scale.y, 1.0 / t.scale.z));
        closed.append(shell);
        t.result = std::make_shared<rs::Mesh>(std::move(closed));
        t.resultSolid = source;
      }
    }
  });
  meshJob_ = job;
  connect(&job->tick, &QTimer::timeout, this, &MainWindow::meshTick);
  job->tick.start(100);
  meshTick();
}

void MainWindow::meshTick() {
  const std::shared_ptr<MeshJob> job = meshJob_;
  if (!job) return;
  if (job->fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    const int n = static_cast<int>(job->tasks.size()), k = job->current + 1;
    const QString what = job->action == MeshAction::Check    ? u8("repair.check")
                         : job->action == MeshAction::Repair ? u8("mode.repair")
                         : job->action == MeshAction::Wrap   ? u8("tool.wrap")
                                                             : u8("tool.hollow");
    if (job->action == MeshAction::Hollow || job->action == MeshAction::Wrap)
      showProgress(u8("repair.progress").arg(what).arg(k).arg(n), (k - 1) * 100 + job->ctl.percent, n * 100,
                   [job] { job->ctl.cancel = true; });
    else
      showProgress(u8("repair.progress").arg(what).arg(k).arg(n), 0, 0, {});
    return;
  }
  job->tick.stop();
  job->fut.get();
  meshJob_.reset();
  hideProgress();
  if (job->ctl.cancel) {
    statusBar()->showMessage(u8("common.cancelledDone"), 4000);
    jobEnded(false);
    return;
  }

  if (job->action == MeshAction::Check) {
    checks_.clear();
    crossings_.clear();
    int problems = 0;
    for (const MeshJob::Task& t : job->tasks) {
      checks_[t.base.get()] = {t.base, t.check};
      if (!t.crossing.empty()) crossings_[t.base.get()] = {t.base, t.crossing};
      problems += t.check.ok() && t.check.excessShells == 0 ? 0 : 1;
    }
    refreshRepairPanel();
    const QString line = problems ? u8("repair.found").arg(problems).arg(job->tasks.size())
                                  : u8("repair.noErrors").arg(job->tasks.size());
    showToast({line}, problems == 0);
    statusBar()->showMessage(line, 6000);
    jobEnded(true);
    return;
  }

  // the models may have been changed or removed meanwhile: those stay as they are
  bool any = false;
  for (const MeshJob::Task& t : job->tasks)
    for (int r : t.rows) any |= t.result && r < scene_.count() && scene_.at(r).base == t.base;
  if (any) {
    scene_.beginBatch();
    for (const MeshJob::Task& t : job->tasks) {
      if (!t.result) continue;
      for (int r : t.rows) {
        if (r >= scene_.count() || scene_.at(r).base != t.base) continue;
        if (job->action == MeshAction::Hollow) scene_.setBase(r, t.result, t.resultSolid, job->hollowOptions.wall);
        else if (job->action == MeshAction::Wrap) scene_.setBase(r, t.result);  // no cavity any more
        else scene_.setBase(r, t.result, t.resultSolid, scene_.at(r).wall);
      }
    }
    scene_.endBatch();
  }

  QStringList lines;
  bool ok = true;
  if (job->action == MeshAction::Repair) {
    checks_.clear();
    crossings_.clear();
    rs::RepairReport sum;
    int bad = 0;
    for (const MeshJob::Task& t : job->tasks) {
      if (t.result) checks_[t.result.get()] = {t.result, t.repair.after};
      sum.holesFilled += t.repair.holesFilled;
      sum.facesFlipped += t.repair.facesFlipped;
      sum.shellsTurned += t.repair.shellsTurned;
      sum.duplicatesRemoved += t.repair.duplicatesRemoved;
      sum.shellsRemoved += t.repair.shellsRemoved;
      sum.verticesStitched += t.repair.verticesStitched;
      sum.partsRemoved += t.repair.partsRemoved;
      bad += t.repair.after.ok() ? 0 : 1;
    }
    QStringList done;
    if (sum.holesFilled) done << u8("repair.holesClosed").arg(sum.holesFilled);
    if (sum.facesFlipped + sum.shellsTurned) done << u8("repair.facesFlipped").arg(sum.facesFlipped + sum.shellsTurned);
    if (sum.duplicatesRemoved) done << u8("repair.duplicatesRemoved").arg(sum.duplicatesRemoved);
    if (sum.shellsRemoved) done << u8("repair.shellsRemoved").arg(sum.shellsRemoved);
    if (sum.verticesStitched) done << u8("repair.stitched").arg(sum.verticesStitched);
    if (sum.partsRemoved) done << u8("repair.partsRemoved").arg(sum.partsRemoved);
    lines << (done.isEmpty() ? u8("repair.nothing") : u8("repair.result") + done.join(", "));
    if (bad) {
      lines << u8("repair.errorsLeft").arg(bad);
      ok = false;
    }
    refreshRepairPanel();
  } else if (job->action == MeshAction::Wrap) {
    int made = 0, failed = 0, filled = 0, holes = 0;
    double cell = 0, gap = 0;
    for (const MeshJob::Task& t : job->tasks) {
      if (!t.result) {
        ++failed;
        continue;
      }
      ++made;
      filled += t.solid ? 1 : 0;
      holes += t.wrap.holesFilled;
      cell = std::max(cell, t.wrap.voxel);
      gap = std::max(gap, t.wrap.gap);
    }
    if (made) lines << u8("repair.wrap.done").arg(made).arg(cell, 0, 'f', 2);
    if (holes) lines << u8("repair.wrap.holes").arg(holes);
    if (gap > job->wrapOptions.gap + 1e-6) lines << u8("repair.wrap.gapWider").arg(gap, 0, 'f', 1);
    if (filled) lines << u8("repair.wrap.cavityFilled").arg(filled);
    if (failed) {
      lines << u8("repair.wrap.failed").arg(failed);
      ok = false;
    }
    checks_.clear();
    crossings_.clear();
    refreshRepairPanel();
  } else {
    int made = 0, failed = 0, repaired = 0, pockets = 0;
    double cavity = 0, thicker = 0;
    for (const MeshJob::Task& t : job->tasks) {
      made += t.result ? 1 : 0;
      failed += t.result ? 0 : 1;
      cavity += t.hollow.cavityVolume;
      repaired += t.repair.holesFilled + t.repair.facesFlipped + t.repair.shellsTurned > 0 ? 1 : 0;
      if (!t.result) continue;
      pockets += t.hollow.infillPockets;
      const rs::HollowOptions& asked = job->hollowOptions;
      if (t.hollow.infillThickness > asked.infillThickness + 1e-6) thicker = std::max(thicker, t.hollow.infillThickness);
      const double askedBrace = asked.infillBraceThickness > 0 ? asked.infillBraceThickness : asked.infillThickness;
      if (t.hollow.infillBraceThickness > askedBrace + 1e-6) thicker = std::max(thicker, t.hollow.infillBraceThickness);
    }
    if (made) lines << u8("hollow.done").arg(cavity / 1000.0, 0, 'f', 1);
    if (thicker > 0) lines << u8("hollow.infillThicker").arg(thicker, 0, 'f', 1);
    if (pockets) lines << u8("hollow.infillPockets").arg(pockets);
    if (repaired) lines << u8("hollow.repairedFirst").arg(repaired);
    if (failed) {
      lines << u8("hollow.wallTooThick").arg(failed);
      ok = false;
    }
    refreshToolPanels();
  }
  showToast(lines, ok);
  statusBar()->showMessage(lines.join(" · "), 8000);
  jobEnded(ok);
}

void MainWindow::removeHollow() {
  std::vector<int> rows;
  for (int i : supportTargets())
    if (scene_.at(i).solid) rows.push_back(i);
  if (rows.empty()) {
    statusBar()->showMessage(u8("hollow.none"), 4000);
    return;
  }
  scene_.beginBatch();
  for (int i : rows) scene_.setBase(i, scene_.at(i).solid);
  scene_.endBatch();
  statusBar()->showMessage(u8("hollow.removedFrom").arg(rows.size()), 4000);
}

void MainWindow::addHoleAt(int i, const QVector3D& point, const QVector3D& normal) {
  if (i < 0 || i >= scene_.count()) return;
  const ModelItem& m = scene_.at(i);
  // through the wall of a hollow model, whatever depth is set
  const double depth = m.solid ? std::max(holeDepth_->value(), m.wall + 1.0) : holeDepth_->value();
  scene_.addHole(i, {point.x(), point.y(), point.z()}, {-normal.x(), -normal.y(), -normal.z()}, holeDiameter_->value() / 2,
                 depth);
  statusBar()->showMessage(u8("hole.added"), 3000);
}

// --- project files

bool MainWindow::saveProject(bool askPath) {
  QString path = projectPath_;
  if (askPath || path.isEmpty()) {
    const QString name = projectName_.isEmpty() ? QStringLiteral("project") : projectName_;
    const QString lychee = u8("export.lycheeFilter");
    QString filter;
    path = QFileDialog::getSaveFileName(this, u8("project.save"), QDir(state_.lastDir).filePath(name + ".rsproj"),
                                        u8("project.filter") + ";;" + lychee, &filter);
    if (path.isEmpty()) return false;
    const QString asked = path;
    const bool lys = filter == lychee || path.endsWith(".lys", Qt::CaseInsensitive);
    if (lys && path.endsWith(".rsproj", Qt::CaseInsensitive)) path.chop(int(qstrlen(".rsproj")));
    const QString ext = lys ? ".lys" : ".rsproj";
    if (!path.endsWith(ext, Qt::CaseInsensitive)) path += ext;
    // the dialog asked about the name before the extension was put right
    if (path != asked && QFileInfo::exists(path) &&
        QMessageBox::question(this, u8("project.save"), u8("project.overwrite").arg(QDir::toNativeSeparators(path))) != QMessageBox::Yes)
      return false;
    if (lys) {  // a copy for Lychee, which does not hold everything: the project itself stays unsaved
      exportLychee(path);
      return false;
    }
  }
  return saveProjectTo(path);
}

bool MainWindow::saveProjectTo(const QString& path) {
  QJsonObject extra;
  extra["printer"] = QString::fromStdString(state_.printerId);
  if (state_.profileIndex >= 0 && state_.profileIndex < static_cast<int>(state_.profiles.size()))
    extra["profile"] = state_.profiles[static_cast<size_t>(state_.profileIndex)].name;
  QString err;
  bool ok = false;
  runBusy(u8("project.saving"), [&] { ok = scene_.saveProject(path, extra, &err); });
  if (!ok) {
    warn(u8("project.saveFailed"), err);
    return false;
  }
  projectPath_ = path;
  setProjectName(QFileInfo(path).completeBaseName());
  state_.lastDir = QFileInfo(path).absolutePath();
  dirty_ = false;
  statusBar()->showMessage(u8("project.saved").arg(QDir::toNativeSeparators(path)), 6000);
  return true;
}

bool MainWindow::openProject(const QString& path) {
  if (meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("common.waitOperation"), 4000);
    return false;
  }
  if (!skipClosePrompt_ && !confirmDiscard()) return false;
  QJsonObject extra;
  QString err;
  std::shared_ptr<Scene::ProjectData> project;
  runBusy(u8("project.opening"), [&] { project = Scene::readProject(path, &err); });
  const bool ok = project && scene_.applyProject(*project, &extra, &err);
  if (!ok) {
    warn(u8("project.openFailed"), err);
    return false;
  }
  checks_.clear();
  const std::string printer = extra["printer"].toString().toStdString();
  QString note;
  if (!printer.empty() && printer != state_.printerId) {
    if (state_.selectPrinter(printer)) state_.addToMyPrinters(printer);
    else note = u8("project.printerMissing");
  }
  const QString profile = extra["profile"].toString();
  for (int i = 0; i < static_cast<int>(state_.profiles.size()); ++i)
    if (state_.profiles[static_cast<size_t>(i)].name == profile && i != state_.profileIndex) state_.applyProfile(i);
  state_.lastDir = QFileInfo(path).absolutePath();
  state_.save();
  printerChanged();
  projectPath_ = path;
  setProjectName(QFileInfo(path).completeBaseName());
  if (modes_->currentIndex() != kModePrepare) modes_->setCurrentIndex(kModePrepare);
  view_->fitAll();
  dirty_ = false;
  statusBar()->showMessage(u8("project.opened").arg(QFileInfo(path).fileName()) + note, 6000);
  return true;
}

bool MainWindow::importProject(const QString& path) {
  if (meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("common.waitOperation"), 4000);
    return false;
  }
  QString err;
  std::shared_ptr<Scene::ProjectData> project;
  runBusy(u8("project.opening"), [&] { project = Scene::readProject(path, &err); });
  if (!project || !scene_.importProject(*project, state_.printer, gap_ ? gap_->value() : 5.0)) {
    warn(u8("project.openFailed"), err);
    return false;
  }
  state_.lastDir = QFileInfo(path).absolutePath();
  view_->fitAll();
  statusBar()->showMessage(u8("project.added").arg(QFileInfo(path).fileName()), 6000);
  return true;
}

bool MainWindow::hasModels() const {
  for (int p = 0; p < scene_.plateCount(); ++p)
    if (scene_.plateModelCount(p) > 0) return true;
  return false;
}

bool MainWindow::confirmDiscard() {
  if (!dirty_ || !hasModels()) return true;
  QMessageBox box(this);
  box.setWindowTitle(u8("project.unsaved"));
  box.setText(u8("project.saveAsk"));
  auto* save = box.addButton(u8("common.save"), QMessageBox::AcceptRole);
  auto* drop = box.addButton(u8("project.dontSave"), QMessageBox::DestructiveRole);
  box.addButton(u8("common.cancel"), QMessageBox::RejectRole);
  box.exec();
  if (box.clickedButton() == save) return saveProject(false);
  return box.clickedButton() == drop;
}

void MainWindow::closeEvent(QCloseEvent* e) {
  if (busy_ || (!skipClosePrompt_ && !confirmDiscard())) {  // busy: the work holds references into this window
    e->ignore();
    return;
  }
  // the jobs are waited for when the window goes, so stop them first
  if (boolJob_) boolJob_->cancel = true;
  cancelSupportJob();
  if (meshJob_) meshJob_->ctl.cancel = true;
  for (QWidget* t : QApplication::topLevelWidgets())  // the send windows have no owner to go with this one
    if (qobject_cast<ScaleXSendWindow*>(t)) t->close();
  QMainWindow::closeEvent(e);
}
