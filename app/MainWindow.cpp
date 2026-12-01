#include "MainWindow.h"
#include "Profile.h"

#include "SupportDiagram.h"
#include "Lang.h"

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
#include <QDesktopServices>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <cstring>
#include <memory>
#include <numeric>
#include <thread>

#include "PrinterDialog.h"
#include "SetupWizard.h"
#include "Settings.h"
#include "ShortcutsDialog.h"
#include "rs/calibration.h"
#include "rs/chitubox_project.h"
#include "rs/lychee_project.h"
#include "rs/mesh_io.h"

namespace {

// The tabs at the top.
constexpr int kModePrepare = 0, kModeSupports = 1, kModeRepair = 2, kModeSlice = 3;
// The pages of the floating tool window after the move, turn and scale ones.
constexpr int kPageHollow = 3, kPageHole = 4;

// The dimensions of a support size that can be edited: the key is the one of the catalog file and of the saved settings.
struct SizeField {
  const char* key;
  const char* label;
  double* value;
  double lo, hi, step;
  int decimals;
};
std::vector<SizeField> sizeFields(rs::SupportSize& z) {
  return {{"penetration", "Вдавливание в модель", &z.penetration, 0, 2, 0.01, 2},
          {"contactD", "Диаметр контакта", &z.contactD, 0.05, 5, 0.05, 2},
          {"tipLength", "Длина кончика", &z.tipLength, 0.3, 10, 0.1, 2},
          {"breakD", "Шарик слома", &z.breakD, 0, 3, 0.05, 2},
          {"columnD", "Диаметр колонны", &z.columnD, 0.2, 5, 0.1, 2},
          {"baseD", "Диаметр основания", &z.baseD, 1, 20, 0.1, 2},
          {"baseH", "Высота основания", &z.baseH, 0.05, 2, 0.025, 3},
          {"coneH", "Высота конуса", &z.coneH, 0.1, 10, 0.1, 2},
          {"coneStart", "Низ конуса (доля)", &z.coneStart, 0.05, 1, 0.05, 2},
          {"baseTipContactD", "Контакт", &z.baseTipContactD, 0.05, 5, 0.05, 2},
          {"baseTipLength", "Длина", &z.baseTipLength, 0.3, 10, 0.1, 2}};
}

// Keeps the fields of `now` that differ from the catalog's size; the ones that are the same again are forgotten.
void storeSizeOverrides(QSettings& st, const rs::SupportSize& now, const rs::SupportCatalog& defaults) {
  rs::SupportSize base = now;
  for (const rs::SupportSize& e : defaults.sizes)
    if (e.id == now.id) base = e;
  rs::SupportSize a = now, b = base;
  const std::vector<SizeField> fa = sizeFields(a), fb = sizeFields(b);
  for (size_t k = 0; k < fa.size(); ++k) {
    const QString key = QString("supports/size/%1/%2").arg(QString::fromStdString(now.id), fa[k].key);
    if (std::fabs(*fa[k].value - *fb[k].value) < 1e-9) st.remove(key);
    else st.setValue(key, *fa[k].value);
  }
}

// The numbers of an auto-support preset the supports page shows (the user's values: supports/preset/<id>/<key>).
struct PresetField {
  const char *key, *label;
  double& (*value)(rs::AutoSupportPreset&);
  double lo, hi, step;
  int decimals;
  const char* suffix;
};
const std::vector<PresetField>& presetFields() {
#define PF(m) [](rs::AutoSupportPreset& p) -> double& { return p.m; }
  static const std::vector<PresetField> f = {
      {"searchGround", "Длина наклона", PF(searchGround), 0, 100, 1, 1, " мм"},
      {"ignoreOverhangUnder", "Самонесущий угол", PF(ignoreOverhangUnder), 0, 89, 1, 0, "°"},
      {"overhangMinArea", "Мин. площадь", PF(overhangMinArea), 0, 50, 0.1, 1, " мм²"},
      {"stabilizationDensity", "Плотность", PF(stabilizationDensity), 0.5, 50, 0.1, 1, ""},
      {"stabilizationMinArea", "Мин. площадь", PF(stabilizationMinArea), 0, 50, 0.1, 1, " мм²"},
      {"stabilizationAngle", "Угол", PF(stabilizationAngle), 0, 89, 1, 0, "°"},
      // the size classes: the smallest starts at 0, the next ones from an island area / a supported volume
      {"island0Spacing", "Шаг: мелкие", PF(islandClasses[0].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"island1From", "Средние от", PF(islandClasses[1].from), 0, 10000, 0.1, 1, " мм²"},
      {"island1Spacing", "Шаг: средние", PF(islandClasses[1].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"island2From", "Крупные от", PF(islandClasses[2].from), 0, 10000, 0.1, 1, " мм²"},
      {"island2Spacing", "Шаг: крупные", PF(islandClasses[2].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang0Spacing", "Шаг: мелкие", PF(overhangClasses[0].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang1From", "Средние от", PF(overhangClasses[1].from), 0, 1e6, 100, 0, " мм³"},
      {"overhang1Spacing", "Шаг: средние", PF(overhangClasses[1].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang2From", "Крупные от", PF(overhangClasses[2].from), 0, 1e6, 100, 0, " мм³"},
      {"overhang2Spacing", "Шаг: крупные", PF(overhangClasses[2].spacing), 0.3, 30, 0.1, 2, " мм"}};
#undef PF
  return f;
}

QDoubleSpinBox* dspin(double lo, double hi, double step, int dec = 2, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  s->setMinimumWidth(64);  // narrower than its text would need: two of them must fit a row of the side panel
  return s;
}

QString dims(const rs::Box& b) {
  const rs::Vec3 s = b.size();
  return lang::tr("%1 × %2 × %3 мм").arg(s.x, 0, 'f', 1).arg(s.y, 0, 'f', 1).arg(s.z, 0, 'f', 1);
}

QFrame* separator(bool vertical) {
  auto* f = new QFrame;
  f->setObjectName(vertical ? "vsep" : "hsep");
  f->setFrameShape(vertical ? QFrame::VLine : QFrame::HLine);
  return f;
}

QString u8(const char* s) { return lang::tr(s); }

// Calls `f` when the mouse comes over a widget or it takes the focus (the support diagram follows the fields).
class HoverCall : public QObject {
 public:
  HoverCall(QObject* parent, std::function<void()> f) : QObject(parent), f_(std::move(f)) {}
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() == QEvent::Enter || e->type() == QEvent::FocusIn) f_();
    return false;
  }

 private:
  std::function<void()> f_;
};

// Tabs that wrap onto a second row in a narrow panel (a tab bar would scroll): `cols` per row, one checked.
QWidget* wrappingTabs(const QStringList& titles, const QStringList& tips, int cols, QWidget* owner,
                      const std::function<void(int)>& picked) {
  auto* w = new QWidget;
  auto* g = new QGridLayout(w);
  g->setContentsMargins(0, 0, 0, 0);
  g->setHorizontalSpacing(0);
  g->setVerticalSpacing(2);
  auto* group = new QButtonGroup(w);
  // the tabs of a shorter last row share its whole width: the grid has a column for every share a row can need
  int units = 1;
  for (int k = 2; k <= cols; ++k) units = std::lcm(units, k);
  for (int i = 0; i < titles.size(); ++i) {
    auto* b = new QToolButton;
    b->setObjectName("segtab");
    b->setText(titles[i]);
    if (i < tips.size() && !tips[i].isEmpty()) b->setToolTip(tips[i]);
    b->setCheckable(true);
    b->setChecked(i == 0);
    b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    group->addButton(b, i);
    const int row = i / cols, inRow = std::min<int>(cols, static_cast<int>(titles.size()) - row * cols), span = units / inRow;
    g->addWidget(b, row, (i % cols) * span, 1, span);
  }
  for (int c = 0; c < units; ++c) g->setColumnStretch(c, 1);
  QObject::connect(group, &QButtonGroup::idClicked, owner, picked);
  return w;
}

// The favourite entries of a list as buttons under it, and a star that adds the current one or takes it off.
// Kept in supports/favorites/<key> (ids); at first the first three entries.
QWidget* favoriteChips(QComboBox* combo, const QString& key, QToolButton*& star) {
  auto* chips = new QWidget;
  auto* g = new QGridLayout(chips);
  g->setContentsMargins(0, 0, 0, 0);
  g->setSpacing(3);
  for (int c = 0; c < 3; ++c) g->setColumnStretch(c, 1);
  star = new QToolButton;
  star->setObjectName("star");
  QToolButton* st = star;
  const QString settingsKey = "supports/favorites/" + key;
  auto ids = [combo, settingsKey] {
    QStringList first;
    for (int i = 0; i < std::min(3, combo->count()); ++i) first << combo->itemData(i).toString();
    return appSettings().value(settingsKey, first).toStringList();
  };
  auto sync = [combo, chips, st, ids] {  // which one is chosen, and the star of the current entry
    const QString cur = combo->currentData().toString();
    for (QToolButton* b : chips->findChildren<QToolButton*>()) b->setChecked(b->property("id").toString() == cur);
    const bool fav = ids().contains(cur);
    st->setText(fav ? QString::fromUtf8("★") : QString::fromUtf8("☆"));
    st->setToolTip(fav ? u8("Убрать из избранного") : u8("В избранное: кнопкой под списком"));
  };
  auto rebuild = [combo, chips, g, ids, sync] {
    for (QToolButton* b : chips->findChildren<QToolButton*>()) {
      b->hide();
      b->deleteLater();  // it may be the one whose click got us here
    }
    int n = 0;
    for (const QString& id : ids()) {
      const int i = combo->findData(id);
      if (i < 0) continue;
      auto* b = new QToolButton;
      b->setObjectName("chip");
      b->setText(combo->itemText(i));
      b->setToolTip(combo->itemText(i));
      b->setProperty("id", id);
      b->setCheckable(true);
      b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
      QObject::connect(b, &QToolButton::clicked, combo, [combo, id] {
        combo->setCurrentIndex(std::max(0, combo->findData(id)));
      });
      g->addWidget(b, n / 3, n % 3);
      ++n;
    }
    chips->setVisible(n > 0);
    sync();
  };
  QObject::connect(star, &QToolButton::clicked, combo, [combo, ids, settingsKey, rebuild] {
    QStringList l = ids();
    const QString cur = combo->currentData().toString();
    if (l.contains(cur)) l.removeAll(cur);
    else l << cur;
    appSettings().setValue(settingsKey, l);
    rebuild();
  });
  QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), chips, sync);
  QObject::connect(combo->model(), &QAbstractItemModel::dataChanged, chips, rebuild);  // a renamed entry
  rebuild();
  return chips;
}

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
      l.parts.push_back({lang::tr("%1 · поддержки CHITUBOX").arg(name), std::move(p.supports), true,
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

// Files stay as they are; a folder stands for every model file directly inside it.
QStringList expandPaths(const QStringList& in) {
  static const QStringList filters = {"*.stl", "*.obj", "*.3mf", "*.ply"};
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
    {rs::PrimitiveKind::Box, "Параллелепипед", "Ширина X, мм", "Глубина Y, мм", "Высота Z, мм"},
    {rs::PrimitiveKind::Cylinder, "Цилиндр", "Диаметр X, мм", "Диаметр Y, мм", "Высота, мм"},
    {rs::PrimitiveKind::Cone, "Конус", "Диаметр X, мм", "Диаметр Y, мм", "Высота, мм"},
    {rs::PrimitiveKind::Pyramid, "Пирамида", "Основание X, мм", "Основание Y, мм", "Высота, мм"},
    {rs::PrimitiveKind::Sphere, "Сфера", "Диаметр X, мм", "Диаметр Y, мм", "Диаметр Z, мм"},
    {rs::PrimitiveKind::Torus, "Тор", "Внешний диаметр, мм", "(равен X)", "Толщина кольца, мм"},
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
      statusBar()->showMessage(u8("Линейка: щёлкните по двум точкам модели или стола (Esc — отмена, Delete — убрать последнюю)"),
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
  if (!quickError.isEmpty()) statusBar()->showMessage(quickError + u8(" — использованы значения по умолчанию"), 10000);
  if (!state_.startupError.isEmpty()) {
    QStringList lines;
    for (const QString& l : state_.startupError.split('\n', Qt::SkipEmptyParts)) lines << u8("✖ ") + l;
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
  for (const char* t : {"Подготовка", "Поддержки", "Ремонт", "Нарезка"}) modes_->addTab(u8(t));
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
  auto* feedbackB = winBtn(Ico::Feedback, "Обратная связь", "winBtn");
  connect(feedbackB, &QToolButton::clicked, this, &MainWindow::sendFeedback);
  langBtn_ = winBtn(Ico::Language, "Язык / Language", "winBtn");
  langBtn_->setPopupMode(QToolButton::InstantPopup);
  langBtn_->setStyleSheet("QToolButton::menu-indicator { image: none; }");
  auto* minB = winBtn(Ico::Minimize, "Свернуть", "winBtn");
  maxBtn_ = winBtn(Ico::Maximize, "Развернуть", "winBtn");
  auto* closeB = winBtn(Ico::Close, "Закрыть", "winClose");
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
  menuBtn->setToolTip(u8("Меню"));
  menuBtn->setMenu(hamburger_);
  menuBtn->setPopupMode(QToolButton::InstantPopup);
  v->addWidget(menuBtn);

  auto* bolt = railButton(Ico::Bolt, "quick.run");
  bolt->setObjectName("railBolt");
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
  h->addWidget(toolbarButton(u8("Принтер"), Ico::Printer, "printer.add"));
  vsep();
  h->addWidget(toolbarButton(u8("Открыть"), Ico::Open, "file.open"));
  h->addWidget(toolbarButton(u8("Папка"), Ico::Folder, "file.openFolder"));
  h->addWidget(toolbarButton(u8("Экспорт"), Ico::Export, "file.export"));
  h->addWidget(toolbarButton(u8("Сохранить"), Ico::Save, "file.save"));
  vsep();
  h->addWidget(toolbarButton(u8("Копия"), Ico::Copy, "edit.copyDialog"));
  auto* prim = toolbarButton(u8("Примитив"), Ico::Cube, {});
  auto* pm = new QMenu(prim);
  pm->setObjectName("primitiveMenu");
  pm->setTitle(u8("Добавить примитив"));
  for (const PrimitiveInfo& p : kPrimitives)
    connect(pm->addAction(u8(p.name)), &QAction::triggered, this, [this, k = p.kind] { addPrimitive(k); });
  connect(pm->addAction(u8("Текст…")), &QAction::triggered, this, [this] { addTextPrimitive(); });
  prim->setMenu(pm);
  prim->setPopupMode(QToolButton::InstantPopup);
  h->addWidget(prim);
  vsep();
  {  // cutting and boolean operations: one button with a menu instead of items buried in the Model menu
    auto* ops = toolbarButton(u8("Операции"), Ico::Shells, {});
    auto* om = new QMenu(ops);
    const std::pair<const char*, QString> items[] = {{"model.cut", u8("Разрезать плоскостью…")},
                                                     {"model.split", u8("Разделить на части")},
                                                     {"model.replace", u8("Заменить модель, сохранив поддержки…")},
                                                     {nullptr, {}},
                                                     {"model.union", u8("Объединить выбранные")},
                                                     {"model.subtract", u8("Вычесть из главной остальные")},
                                                     {"model.intersect", u8("Оставить общую часть")}};
    for (const auto& [id, title] : items) {
      if (!id) {
        om->addSeparator();
        continue;
      }
      connect(om->addAction(title), &QAction::triggered, this, [this, cmd = QString::fromLatin1(id)] { runCommand(cmd); });
    }
    ops->setMenu(om);
    ops->setPopupMode(QToolButton::InstantPopup);
    ops->setToolTip(u8("Разрез, разделение и булевы операции над выбранными моделями"));
    h->addWidget(ops);
  }
  h->addWidget(toolbarButton(u8("Раскладка"), Ico::Layout, "tf.arrange"));
  h->addWidget(toolbarButton(u8("К платформе"), Ico::Drop, "tf.align"));
  vsep();
  h->addWidget(toolbarButton(u8("Полость"), Ico::Hollow, "hollow.panel"));
  h->addWidget(toolbarButton(u8("Отверстие"), Ico::Hole, "hole.panel"));
  vsep();
  h->addWidget(toolbarButton(u8("Стол"), Ico::Plate, "plate.add"));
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
  h->addWidget(toolbarButton(u8("Закрыть дыры"), Ico::CloseHoles, "repair.holes"));
  h->addWidget(toolbarButton(u8("Ориентация"), Ico::Orient, "repair.orient"));
  h->addWidget(toolbarButton(u8("Лишние оболочки"), Ico::Shells, "repair.shells"));
  h->addStretch(1);
  return tb;
}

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
    auto* icon = new QLabel;
    icon->setPixmap(makeIcon(ic, 16).pixmap(16, 16));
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
  v->addWidget(header(Ico::List, u8("Список файлов (0)"), &fileTitle_));
  list_ = new QListWidget;
  list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list_->viewport()->installEventFilter(this);
  emptyHint_ = new QLabel(u8("Перетащите модели сюда"), list_->viewport());
  emptyHint_->setObjectName("muted");
  emptyHint_->setAlignment(Qt::AlignCenter);
  emptyHint_->setWordWrap(true);
  emptyHint_->setAttribute(Qt::WA_TransparentForMouseEvents);
  v->addWidget(list_, 3);
  auto* lb = new QHBoxLayout;
  lb->setContentsMargins(12, 6, 12, 8);
  lb->setSpacing(6);
  auto* dup = new QPushButton(u8("Копировать"));
  auto* del = new QPushButton(u8("Удалить"));
  del->setObjectName("danger");
  tips_.push_back({dup, "edit.duplicate"});
  tips_.push_back({del, "edit.delete"});
  lb->addWidget(dup);
  lb->addWidget(del);
  v->addLayout(lb);
  v->addWidget(separator(false));

  // configuration: the print profiles of the current printer
  QWidget* cfgHead = header(Ico::Gear, u8("Конфигурация"), nullptr);
  auto* newB = smallButton(Ico::Plus, u8("Новый профиль печати (копия текущего)"));
  auto* impB = smallButton(Ico::Import, u8("Импорт профилей печати"));
  auto* expB = smallButton(Ico::Export, u8("Экспорт профилей печати"));
  auto* expMenu = new QMenu(expB);
  expMenu->addAction(u8("Текущий профиль…"), this, [this] { profileExport(false); });
  expMenu->addAction(u8("Все профили принтера…"), this, [this] { profileExport(true); });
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
  profileList_->setContextMenuPolicy(Qt::CustomContextMenu);
  cv->addWidget(profileList_, 1);
  rightStack_->addWidget(cfgPage);
  rightStack_->addWidget(buildSupportPage(header(Ico::Layers, u8("Поддержки"), nullptr)));
  rightStack_->addWidget(buildRepairPage(header(Ico::List, u8("Список ошибок"), nullptr)));
  v->addWidget(rightStack_, 2);
  connect(newB, &QToolButton::clicked, this, &MainWindow::profileNew);
  connect(impB, &QToolButton::clicked, this, &MainWindow::profileImport);
  connect(profileList_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (updatingList_ || row < 0 || row == state_.profileIndex) return;
    state_.applyProfile(row);
    // the list itself stays as it is (rebuilding it would drop the hovered row's buttons and a double click)
    refreshStatus();
    slicePage_->markStale();
    slicePage_->refresh();
  });
  connect(profileList_, &QListWidget::customContextMenuRequested, this, &MainWindow::profileMenu);
  connect(profileList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int row = profileList_->row(it);
    QTimer::singleShot(0, this, [this, row] { profileSettings(row); });
  });
  v->addWidget(separator(false));

  // slice
  v->addWidget(header(Ico::Layers, u8("Нарезка"), nullptr));
  sliceBtn_ = new QPushButton(u8("Нарезать"));
  sliceBtn_->setObjectName("primary");
  sliceBtn_->setMinimumHeight(40);
  auto* sr = new QHBoxLayout;
  sr->setContentsMargins(12, 4, 12, 14);
  sr->addWidget(sliceBtn_);
  v->addLayout(sr);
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
  plus->setToolTip(u8("Добавить принтер из каталога или создать свой"));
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
  shadingBtn_ = barButton(Ico::Shading, u8("Режим шейдера"));
  shadingBtn_->setPopupMode(QToolButton::InstantPopup);
  overlapBtn_ = barButton(Ico::Overlap, u8("Свободное наложение моделей: когда выключено, перетаскивание останавливается у других моделей"));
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
    menu.addAction(u8("Параметры принтера и печати…"), this, [this, id] {
      if (id != state_.printerId) selectPrinter(id);
      runCommand("printer.settings");
    });
    menu.addAction(u8("Убрать из списка"), this, [this, id] {
      if (!state_.removePrinter(id)) {
        statusBar()->showMessage(u8("В списке должен остаться хотя бы один принтер"), 5000);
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
    menu.addSection(u8("%1 · моделей: %2").arg(scene_.plateName(p)).arg(scene_.plateModelCount(p)));
    if (p != scene_.currentPlate()) {
      menu.addAction(u8("Сделать текущим"), this, [this, p] { if (!supportBusy()) scene_.setCurrentPlate(p); });
      QAction* move = menu.addAction(u8("Перенести сюда выбранные модели"), this, [this, p] { if (!supportBusy()) scene_.moveSelectedToPlate(p); });
      move->setEnabled(scene_.selectedCount() > 0);
    }
    menu.addAction(scene_.plateCount() > 1 ? u8("Удалить стол") : u8("Очистить стол"), this,
                   [this, p] { if (!supportBusy()) scene_.removePlate(p); });
    menu.addSeparator();
  }
  menu.addAction(makeIcon(Ico::Plate, 16), u8("Добавить стол"), this, [this] { scene_.addPlate(); });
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
  pf->addRow("X, " + u8("мм"), posX_);
  pf->addRow("Y, " + u8("мм"), posY_);
  pf->addRow(u8("Подъём, мм"), lift_);
  auto* centerBtn = new QPushButton(u8("По центру"));
  connect(centerBtn, &QPushButton::clicked, this, &MainWindow::centerSelection);
  pf->addRow(centerBtn);
  gap_ = dspin(0, 100, 1, 1);
  gap_->setValue(5);
  pf->addRow(u8("Зазор раскладки, мм"), gap_);
  auto* arrBtn = new QPushButton(u8("Разложить все"));
  connect(arrBtn, &QPushButton::clicked, this, &MainWindow::autoArrange);
  pf->addRow(arrBtn);
  transformPages_->addWidget(pos);

  rotX_ = dspin(-360, 360, 5, 1);
  rotY_ = dspin(-360, 360, 5, 1);
  rotZ_ = dspin(-360, 360, 5, 1);
  auto* rot = new QWidget;
  auto* rf = new QFormLayout(rot);
  rf->setContentsMargins(14, 6, 14, 8);
  rf->addRow(u8("Вокруг X, °"), rotX_);
  rf->addRow(u8("Вокруг Y, °"), rotY_);
  rf->addRow(u8("Вокруг Z, °"), rotZ_);
  auto* resetRot = new QPushButton(u8("Сбросить поворот"));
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
  auto* lock = new QCheckBox(u8("Сохранять пропорции"));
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
  layerPanel_->setFixedWidth(46);
  auto* lp = new QVBoxLayout(layerPanel_);
  lp->setContentsMargins(0, 0, 0, 0);
  lp->setSpacing(4);
  layerNum_ = new QSpinBox;
  layerNum_->setButtonSymbols(QAbstractSpinBox::NoButtons);
  layerNum_->setAlignment(Qt::AlignHCenter);
  layerNum_->setKeyboardTracking(false);  // go to the layer on Enter, not on every digit
  layerNum_->setToolTip(u8("Номер слоя: введите и нажмите Enter"));
  layerNum_->setStyleSheet("QSpinBox { background: transparent; border: none; color: #9aa0a8; font-size: 11px; padding: 0; }"
                           "QSpinBox:focus { background: #2c2c2c; color: #f3f5f8; border-radius: 3px; }");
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
    layerMm_->setText(u8("%1 мм").arg(v * h, 0, 'f', 2));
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
  shadowBtn_ = viewButton(Ico::ShadowView, u8("Вид со светотенью (Alt+L)"), true);
  detailBtn_ = viewButton(Ico::DetailView, u8("Детальный вид: видны грани модели"), true);
  connect(shadowBtn_, &QToolButton::clicked, this, [this] { runCommand("view.light.shadow"); });
  connect(detailBtn_, &QToolButton::clicked, this, [this] { runCommand("view.light.detail"); });
  vt->addWidget(shadowBtn_);
  vt->addWidget(detailBtn_);
  overhangBtn_ = viewButton(Ico::Overhang, u8("Нависания: клеткой — грани, которым нужны поддержки"), true);
  connect(overhangBtn_, &QToolButton::clicked, this,
          [this](bool on) { runCommand(on ? "view.shade.overhangs" : "view.shade.standard"); });
  vt->addWidget(overhangBtn_);
  layersBtn_ = viewButton(Ico::Layers, u8("Слои печати на модели: полоски и ступеньки"), true);
  connect(layersBtn_, &QToolButton::clicked, this, [this] { runCommand("view.layers"); });
  vt->addWidget(layersBtn_);
  auto* isoBtn = viewButton(Ico::Iso, u8("Изометрический вид (Shift+I)"));
  connect(isoBtn, &QToolButton::clicked, this, [this] { runCommand("view.iso"); });
  vt->addWidget(isoBtn);
  orthoBtn_ = viewButton(Ico::Persp, u8("Перспектива или ортогональная проекция (Shift+P)"));
  xrayBtn_ = viewButton(Ico::Xray, u8("Рентген (Alt+Z)"), true);
  auto* home = viewButton(Ico::Home, u8("Вид по умолчанию (Shift+V)"));
  auto* fit = viewButton(Ico::Fit, u8("Показать все модели (Ctrl+Пробел)"));
  for (auto* b : {orthoBtn_, xrayBtn_, home, fit}) vt->addWidget(b);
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
  const Row rows[] = {{"Проект:", &ovProject_},   {"Смола:", &ovResin_},        {"Толщина слоя:", &ovLayerH_},
                      {"Слоёв:", &ovLayers_},     {"Экспозиция:", &ovExposure_}, {"Время печати:", &ovTime_},
                      {"Нагрузка на плёнку:", &ovLoad_}};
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
    QString color = ok ? "#d0d3d8" : "#f0b4b4";
    if (l.startsWith(QString::fromUtf8("✔"))) color = "#4cc38a";
    else if (l.startsWith(QString::fromUtf8("✖"))) color = "#e26a6a";
    else if (l.startsWith(QString::fromUtf8("—"))) color = "#8a8f98";
    html << QString("<span style='color:%1'>%2</span>").arg(color, l.toHtmlEscaped());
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
  sbProgressText_->setText(text);
  sbProgress_->setRange(0, std::max(0, maximum));  // 0..0 is the busy indicator
  if (maximum > 0) sbProgress_->setValue(std::clamp(value, 0, maximum));
  cancelAction_ = std::move(cancel);
  sbProgressText_->show();
  sbProgress_->show();
  sbCancel_->setVisible(static_cast<bool>(cancelAction_));
}

void MainWindow::warn(const QString& title, const QString& text) {
  if (skipClosePrompt_) {  // scripted: a message box would wait for a click that nobody makes
    qWarning("%s: %s", qPrintable(title), qPrintable(text));
    return;
  }
  QMessageBox::warning(this, title, text);
}

void MainWindow::hideProgress() {
  sbProgressText_->hide();
  sbProgress_->hide();
  sbCancel_->hide();
  cancelAction_ = nullptr;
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
  sbProgressText_ = new QLabel;
  sbProgress_ = new QProgressBar;
  sbProgress_->setObjectName("statusProgress");
  sbProgress_->setTextVisible(true);
  sbCancel_ = new QToolButton;
  sbCancel_->setObjectName("iconBtn");
  sbCancel_->setText(u8("✕"));
  sbCancel_->setToolTip(u8("Прервать"));
  connect(sbCancel_, &QToolButton::clicked, this, [this] {
    if (cancelAction_) cancelAction_();
  });
  statusBar()->addWidget(sbSel_);
  statusBar()->addWidget(sbFit_);
  statusBar()->addPermanentWidget(sbProgressText_);
  statusBar()->addPermanentWidget(sbProgress_);
  statusBar()->addPermanentWidget(sbCancel_);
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
    prepareSupportTarget();
    if (i != kModePrepare && panel_ != ToolPanel::None) setPanel(ToolPanel::None);
    if (i == kModeSlice) {
      showSlicePage();
      if (!scripted_) slicePage_->sliceIfStale();  // opening the tab slices what changed, without saving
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
    const double left = done > 0 ? elapsed * (total - done) / done : 0.0;
    showProgress(u8("Нарезка: слой %1 из %2 · осталось ≈ %3 с").arg(done).arg(total).arg(left, 0, 'f', 0), done, total,
                 [this] { slicePage_->cancelRunning(); });
  });
  connect(slicePage_, &SlicePage::busyChanged, this, [this](bool busy) {
    if (!busy) hideProgress();
  });
  setTool(Viewport::Tool::None);
}

void MainWindow::setProjectName(const QString& name) {
  projectName_ = name;
  if (ovProject_) ovProject_->setText(shownProjectName());
}

QString MainWindow::shownProjectName() const {
  const QString n = projectName_.isEmpty() ? u8("без названия") : projectName_;
  return QFontMetrics(ovProject_->font()).elidedText(n, Qt::ElideMiddle, 190);
}

void MainWindow::setTool(Viewport::Tool t) {
  tool_ = t;
  panel_ = ToolPanel::None;
  view_->setHoleEdit(false);
  view_->setTool(t);
  // the buttons form an exclusive group: checking one unchecks the others
  (t == Viewport::Tool::Move     ? moveBtn_
   : t == Viewport::Tool::Rotate ? rotBtn_
   : t == Viewport::Tool::Scale  ? sclBtn_
                                 : selectBtn_)
      ->setChecked(true);
  const int page = t == Viewport::Tool::Move ? 0 : t == Viewport::Tool::Rotate ? 1 : t == Viewport::Tool::Scale ? 2 : -1;
  if (page >= 0) showToolPage(page, page == 0 ? u8("Перемещение") : page == 1 ? u8("Поворот") : u8("Масштаб"));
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
  if (p == ToolPanel::Hollow) showToolPage(kPageHollow, u8("Полость"));
  if (p == ToolPanel::Hole) showToolPage(kPageHole, u8("Отверстие"));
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
  maxBtn_->setToolTip(u8(filled_ ? "Восстановить" : "Развернуть"));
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
  if (!filled_) {
    const int b = 6;
    const bool l = p.x() < b, r = p.x() >= width() - b, t = p.y() < b, d = p.y() >= height() - b;
    const long hit = t && l ? HTTOPLEFT : t && r ? HTTOPRIGHT : d && l ? HTBOTTOMLEFT : d && r ? HTBOTTOMRIGHT
                     : l ? HTLEFT : r ? HTRIGHT : t ? HTTOP : d ? HTBOTTOM : 0;
    if (hit) {
      *result = hit;
      return true;
    }
  }
  if (topBar_ && !filled_) {
    const QPoint q = topBar_->mapFrom(this, p);
    if (topBar_->rect().contains(q)) {
      QWidget* w = topBar_->childAt(q);
      if (!w || qobject_cast<QLabel*>(w)) {  // empty parts of the bar and the title drag the window
        *result = HTCAPTION;
        return true;
      }
    }
  }
  return false;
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
  const QString gFile = u8("Файл"), gEdit = u8("Правка"), gModel = u8("Модель"), gView = u8("Вид"),
                gQuick = u8("Быстрые действия"), gHelp = u8("Справка"), gSupport = u8("Поддержки"),
                gSettings = u8("Настройки");
  QMenu* mFile = hamburger_->addMenu(gFile);
  QMenu* mEdit = hamburger_->addMenu(gEdit);
  QMenu* mModel = hamburger_->addMenu(gModel);
  QMenu* mView = hamburger_->addMenu(gView);
  QMenu* mQuick = hamburger_->addMenu(gQuick);
  QMenu* mSettings = hamburger_->addMenu(gSettings);
  QMenu* mHelp = hamburger_->addMenu(gHelp);

  auto need = [this] {
    if (scene_.selectedCount() > 0) return true;
    statusBar()->showMessage(u8("Выберите модель"), 4000);
    return false;
  };
  auto syncView = [this] {
    orthoBtn_->setIcon(makeIcon(view_->ortho() ? Ico::Ortho : Ico::Persp, 18));  // the icon says which projection is on
    xrayBtn_->setChecked(view_->xray());
    for (const Cmd& c : cmds_)
      if (c.id == "view.xray") c.act->setChecked(view_->xray());
  };

  // File
  addCmd(mFile, gFile, "file.new", u8("Новый проект"), "Ctrl+N", [this] { newProject(); });
  addCmd(mFile, gFile, "file.openProject", u8("Открыть проект…"), "", [this] {
    const QString p = QFileDialog::getOpenFileName(this, u8("Открыть проект"), state_.lastDir, u8("Проект (*.rsproj)"));
    if (!p.isEmpty()) openProject(p);
  }, false);
  addCmd(mFile, gFile, "file.save", u8("Сохранить проект"), "Ctrl+S", [this] { saveProject(false); }, false);
  addCmd(mFile, gFile, "file.saveAs", u8("Сохранить проект как…"), "", [this] { saveProject(true); }, false);
  mFile->addSeparator();
  addCmd(mFile, gFile, "file.open", u8("Открыть модели…"), "Ctrl+O", [this] { openFiles(); });
  addCmd(mFile, gFile, "file.openFolder", u8("Открыть папку с моделями…"), "Ctrl+Shift+O", [this] { openFolder(); });
  addCmd(mFile, gFile, "file.export", u8("Экспорт STL…"), "Ctrl+E", [this] { exportStl(); });
  addCmd(mFile, gFile, "support.importLychee", u8("Импорт профилей поддержек из Lychee…"), "",
         [this] { importLycheeSupports(); }, false);
  addCmd(mFile, gFile, "calib.matrix", u8("Калибровка: матрица экспозиций…"), "", [this] { calibrationDialog(); }, false);
  mFile->addSeparator();
  addCmd(mFile, gFile, "printer.add", u8("Добавить принтер…"), "", [this] { addPrinterToList(); }, false);
  addCmd(mFile, gFile, "printer.settings", u8("Параметры принтера и печати…"), "", [this] {
    PrinterDialog dlg(state_, this);
    if (dlg.exec() == QDialog::Accepted) printerChanged();
  }, false);
  addCmd(mFile, gFile, "file.slice", u8("Нарезка"), "Ctrl+Shift+S",
         [this] {
           if (stack_->currentWidget() != slicePage_) modes_->setCurrentIndex(kModeSlice);
           else if (!slicePage_->running()) slicePage_->startSlice();
         },
         false);

  // Edit
  addCmd(mEdit, gEdit, "edit.undo", u8("Отменить"), "Ctrl+Z", [this] {
    if (supportBusy()) return;
    toast_->hide();
    if (!scene_.undo()) statusBar()->showMessage(u8("Нечего отменять"), 3000);
  });
  addCmd(mEdit, gEdit, "edit.redo", u8("Повторить"), "Ctrl+Y", [this] {
    if (supportBusy()) return;
    toast_->hide();
    if (!scene_.redo()) statusBar()->showMessage(u8("Нечего повторять"), 3000);
  });
  mEdit->addSeparator();
  addCmd(mEdit, gEdit, "edit.copy", u8("Копировать в буфер"), "Ctrl+C", [this, need] {
    if (!need()) return;
    scene_.copySelection();
    statusBar()->showMessage(u8("Скопировано моделей: %1").arg(scene_.selectedCount()), 3000);
  });
  addCmd(mEdit, gEdit, "edit.paste", u8("Вставить"), "Ctrl+V", [this] { pasteModels(); });
  addCmd(mEdit, gEdit, "edit.copyDialog", u8("Копирование: массив или заполнение платы…"), "Ctrl+Shift+C",
         [this] { copyDialog(); });
  addCmd(mEdit, gEdit, "edit.duplicate", u8("Дублировать выбранные"), "", [this, need] {
    if (need()) scene_.duplicateSelected();
  });
  addCmd(mEdit, gEdit, "edit.delete", u8("Удалить"), "Delete", [this, need] {
    if (view_->supportEdit()) {  // placing supports: Delete is for the picked supports, never for the model
      deletePickedSupports();
      return;
    }
    if (need() && !supportBusy()) scene_.removeSelected();
  });
  addCmd(mEdit, gEdit, "edit.selectAll", u8("Выбрать всё"), "Ctrl+A", [this] {
    if (view_->supportEdit()) view_->selectAllSupports();  // editing supports: all of them
    else scene_.selectAll();
  });
  mEdit->addSeparator();
  addCmd(mEdit, gEdit, "plate.add", u8("Добавить стол"), "", [this] { scene_.addPlate(); });
  addCmd(mEdit, gEdit, "plate.next", u8("Следующий стол"), "Ctrl+PgDown",
         [this] {
           if (!supportBusy()) scene_.setCurrentPlate((scene_.currentPlate() + 1) % scene_.plateCount());
         });
  addCmd(mEdit, gEdit, "plate.prev", u8("Предыдущий стол"), "Ctrl+PgUp", [this] {
    if (!supportBusy()) scene_.setCurrentPlate((scene_.currentPlate() + scene_.plateCount() - 1) % scene_.plateCount());
  });
  addCmd(mEdit, gEdit, "plate.moveNext", u8("Перенести выбранные на следующий стол"), "", [this, need] {
    if (!need() || supportBusy()) return;
    if (scene_.plateCount() < 2) {  // the only plate: a second one is made for the models
      scene_.addPlate();
      scene_.setCurrentPlate(0);
    }
    scene_.moveSelectedToPlate((scene_.currentPlate() + 1) % scene_.plateCount());
  });
  addCmd(mEdit, gEdit, "plate.remove", u8("Удалить текущий стол"), "", [this] {
    if (!supportBusy()) scene_.removePlate(scene_.currentPlate());
  });

  // Model
  addCmd(mModel, gModel, "tool.select", u8("Выделение"), "", [this] { setTool(Viewport::Tool::None); });
  addCmd(mModel, gModel, "tf.move", u8("Перемещение"), "Ctrl+M", [this] { setTool(Viewport::Tool::Move); });
  addCmd(mModel, gModel, "tf.center", u8("Выбранные — в центр стола"), "", [this, need] {
    if (need()) centerSelection();
  });
  addCmd(mModel, gModel, "tf.rotate",u8("Поворот"), "Ctrl+R", [this] { setTool(Viewport::Tool::Rotate); });
  addCmd(mModel, gModel, "tf.scale", u8("Масштаб"), "Ctrl+Alt+S", [this] { setTool(Viewport::Tool::Scale); });
  addCmd(mModel, gModel, "tf.mirror", u8("Зеркало (по X)"), "Ctrl+I", [this, need] {
    if (need()) scene_.mirrorSelected();
  });
  addCmd(mModel, gModel, "model.cut", u8("Разрезать плоскостью…"), "Ctrl+Shift+X", [this, need] {
    if (need()) cutDialog();
  });
  for (const auto& [id, op, title] : {std::tuple<const char*, rs::BoolOp, QString>{"model.union", rs::BoolOp::Union, u8("Объединить выбранные")},
                                      {"model.subtract", rs::BoolOp::Difference, u8("Вычесть из главной остальные")},
                                      {"model.intersect", rs::BoolOp::Intersection, u8("Оставить общую часть")}})
    addCmd(mModel, gModel, id, title, "", [this, op = op] {
      runBooleanJob(op);
    });
  addCmd(mModel, gModel, "model.split", u8("Разделить на части"), "", [this, need] {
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
    const QString line = made ? u8("Разделено моделей: %1, частей: %2").arg(models).arg(made)
                              : u8("Модель цельная: делить нечего");
    showToast({line}, made > 0);
    statusBar()->showMessage(line, 5000);
  });
  addCmd(mModel, gModel, "model.replace", u8("Заменить модель, сохранив поддержки…"), "", [this, need] {
    if (!need()) return;
    const int i = scene_.selected();
    const QString path = QFileDialog::getOpenFileName(this, u8("Заменить модель"), state_.lastDir,
                                                      u8("Модели (*.stl *.obj *.3mf *.ply)"));
    if (path.isEmpty() || i < 0 || i >= scene_.count()) return;
    state_.lastDir = QFileInfo(path).absolutePath();
    rs::Mesh mesh;
    std::string err;
    bool ok = false;
    runBusy(u8("Загрузка модели…"), [&] { ok = rs::loadMesh(path.toStdString(), mesh, err); });
    if (!ok || mesh.empty()) {
      warn(u8("Не удалось открыть модель"), QString::fromStdString(err));
      return;
    }
    const bool had = scene_.at(i).supports != nullptr;
    const int gone = scene_.replaceMesh(i, std::move(mesh), QFileInfo(path).completeBaseName(), QFileInfo(path).fileName());
    QString line = u8("Модель заменена");
    if (had) line += gone ? u8(", поддержек без опоры на новой поверхности убрано: %1").arg(gone) : u8(", все поддержки на месте");
    showToast({line}, gone == 0);
    statusBar()->showMessage(line, 6000);
  });
  addCmd(mModel, gModel, "tf.align", u8("Положить на платформу"), "Ctrl+F", [this, need] {
    if (need()) scene_.dropSelectedToPlatform();
  });
  addCmd(mModel, gModel, "tf.centerPlatform", u8("Поставить в центр платформы"), "", [this, need] {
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
  addCmd(mModel, gModel, "tf.hide", u8("Скрыть выбранные"), "H", [this, need] {
    if (need()) scene_.setSelectedVisible(false);
  });
  addCmd(mModel, gModel, "tf.showAll", u8("Показать все"), "Alt+H", [this] { scene_.showAll(); });
  addCmd(mModel, gModel, "tf.arrange", u8("Авто-раскладка"), "Shift+A", [this] { autoArrange(); });
  if (auto* pm = findChild<QMenu*>("primitiveMenu")) {
    mModel->addSeparator();
    mModel->addMenu(pm);
  }

  // Quick actions
  addCmd(mQuick, gQuick, "quick.run", u8("Быстрые действия: запустить"), "Ctrl+D", [this] { runQuickActions(); });
  addCmd(mQuick, gQuick, "quick.settings", u8("Быстрые действия: настройки…"), "", [this] { editQuickActions(); });
  addCmd(mQuick, gQuick, "quick.next", u8("Быстрые действия: следующий профиль"), "Ctrl+Shift+D", [this] {
    quick_.current = (quick_.current + 1) % static_cast<int>(quick_.profiles.size());
    QString err;
    quick_.save(&err);
    statusBar()->showMessage(u8("Профиль быстрых действий: %1").arg(quick_.active().name), 5000);
  });
  addCmd(mQuick, gQuick, "quick.log", u8("Быстрые действия: журнал последнего запуска"), "", [this] {
    if (lastJournal_.isEmpty()) statusBar()->showMessage(u8("Быстрые действия ещё не запускались"), 4000);
    else showToast(lastJournal_);
  }, false);

  // Supports
  auto* mSupport = new QMenu(gSupport, hamburger_);
  hamburger_->insertMenu(mView->menuAction(), mSupport);
  addCmd(mSupport, gSupport, "support.mode", u8("Режим «Поддержки»"), "", [this] { modes_->setCurrentIndex(kModeSupports); });
  addCmd(mSupport, gSupport, "support.auto", u8("Авто-поддержки для выбранных (или всех) моделей"), "",
         [this] { runAutoSupports(); });
  // Олежка: the placement learned on our Lychee projects, points and sizes as people put them
  addCmd(mSupport, gSupport, "support.oleg", u8("Олежка: поддержки, как их ставят люди"), "", [this] {
    const int i = supPreset_->findData(QStringLiteral("oleg"));
    if (i < 0) {  // a supports file of the user's own without it
      statusBar()->showMessage(u8("В наборах автоподдержек нет «Олежки»"), 4000);
      return;
    }
    supPreset_->setCurrentIndex(i);
    runAutoSupports();
  });
  addCmd(mSupport, gSupport, "support.braces", u8("Поставить распорки между поддержками"), "Alt+B",
         [this] { bracesCommand(true); });
  addCmd(mSupport, gSupport, "support.merge", u8("Объединить выбранные поддержки на одно основание"), "Alt+N",
         [this] { mergePickedSupports(); });
  addCmd(mSupport, gSupport, "support.bracesOff", u8("Убрать распорки"), "", [this] { bracesCommand(false); });
  addCmd(mSupport, gSupport, "support.realign", u8("Поставить основания выбранных поддержек под кончики"), "Alt+V",
         [this] { realignPickedSupports(); });
  addCmd(mSupport, gSupport, "support.raft", u8("Сделать подложку под поддержками"), "", [this] { raftCommand(true); });
  addCmd(mSupport, gSupport, "support.raftOff", u8("Убрать подложку"), "", [this] { raftCommand(false); });
  addCmd(mSupport, gSupport, "support.clear", u8("Удалить поддержки выбранных (или всех) моделей"), "", [this] {
    const int n = scene_.clearSupports(supportTargets());
    statusBar()->showMessage(n ? u8("Поддержки удалены у моделей: %1").arg(n) : u8("Поддержек нет"), 4000);
  });

  // Repair, hollowing, drain holes
  const QString gTools = u8("Ремонт и полость");
  auto* mTools = new QMenu(gTools, hamburger_);
  hamburger_->insertMenu(mView->menuAction(), mTools);
  rs::RepairOptions holesOnly, orientOnly, shellsOnly;
  orientOnly.closeHoles = false;
  shellsOnly.orient = shellsOnly.closeHoles = false;
  shellsOnly.removeExcess = true;
  addCmd(mTools, gTools, "repair.mode", u8("Режим «Ремонт»"), "", [this] { modes_->setCurrentIndex(kModeRepair); });
  addCmd(mTools, gTools, "repair.detect", u8("Найти ошибки выбранных (или всех) моделей"), "",
         [this] { runMeshJob(MeshAction::Check); });
  addCmd(mTools, gTools, "repair.basic", u8("Базовый ремонт выбранных (или всех) моделей"), "",
         [this] { runMeshJob(MeshAction::Repair); });
  addCmd(mTools, gTools, "repair.holes", u8("Закрыть все дыры"), "", [this, holesOnly] { runMeshJob(MeshAction::Repair, holesOnly); });
  addCmd(mTools, gTools, "repair.orient", u8("Исправить ориентацию граней"), "",
         [this, orientOnly] { runMeshJob(MeshAction::Repair, orientOnly); });
  addCmd(mTools, gTools, "repair.shells", u8("Убрать лишние оболочки"), "",
         [this, shellsOnly] { runMeshJob(MeshAction::Repair, shellsOnly); });
  mTools->addSeparator();
  addCmd(mTools, gTools, "hollow.panel", u8("Полость…"), "", [this] { togglePanel(ToolPanel::Hollow); });
  addCmd(mTools, gTools, "hollow.run", u8("Сделать полость в выбранных (или всех) моделях"), "",
         [this] { runMeshJob(MeshAction::Hollow); });
  addCmd(mTools, gTools, "hollow.remove", u8("Убрать полость"), "", [this] { removeHollow(); });
  addCmd(mTools, gTools, "hole.panel", u8("Отверстие…"), "", [this] { togglePanel(ToolPanel::Hole); });
  addCmd(mTools, gTools, "hole.clear", u8("Убрать отверстия выбранных (или всех) моделей"), "", [this] {
    const int n = scene_.clearHoles(supportTargets());
    statusBar()->showMessage(n ? u8("Отверстия убраны у моделей: %1").arg(n) : u8("Отверстий нет"), 4000);
  });

  // View
  measureAct_ = addCmd(mView, gView, "measure.mode", u8("Линейка: измерить расстояние"), "M",
                       [this] { view_->setMeasure(measureAct_->isChecked()); }, false, true);
  addCmd(mView, gView, "measure.clear", u8("Убрать все измерения"), "", [this] { view_->clearMeasurements(); }, false);
  dimsAct_ = addCmd(mView, gView, "measure.dims", u8("Показывать размеры выбранных моделей"), "",
                    [this] {
                      view_->setShowDimensions(dimsAct_->isChecked());
                      appSettings().setValue("view/dimensions", dimsAct_->isChecked());
                    },
                    false, true);
  addCmd(mView, gView, "view.default", u8("Вид по умолчанию (изометрия)"), "Shift+V", [this] { view_->setPreset(0); }, false);
  addCmd(mView, gView, "view.front", u8("Спереди"), "Shift+F", [this] { view_->setPreset(2); }, false);
  addCmd(mView, gView, "view.back", u8("Сзади"), "Shift+B", [this] { view_->setPreset(4); }, false);
  addCmd(mView, gView, "view.left", u8("Слева"), "Shift+L", [this] { view_->setPreset(3); }, false);
  addCmd(mView, gView, "view.right", u8("Справа"), "Shift+R", [this] { view_->setPreset(5); }, false);
  addCmd(mView, gView, "view.top", u8("Сверху"), "Shift+T", [this] { view_->setPreset(1); }, false);
  addCmd(mView, gView, "view.bottom", u8("Снизу"), "Shift+G", [this] { view_->setPreset(6); }, false);
  mView->addSeparator();
  addCmd(mView, gView, "view.projection", u8("Перспектива или ортогональная проекция"), "Shift+P", [this, syncView] {
    view_->setOrtho(!view_->ortho());
    syncView();
  });
  addCmd(mView, gView, "view.iso", u8("Изометрия"), "Shift+I", [this, syncView] {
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
    addCmd(mView, gView, "view.light.shadow", u8("Вид со светотенью"), "Alt+L",
           [setLight] { setLight(Viewport::Light::Shadow); }, false, true);
    addCmd(mView, gView, "view.light.detail", u8("Детальный вид"), "",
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
    } modes[] = {{"view.shade.standard", "Шейдер: обычный", Viewport::Shading::Standard},
                 {"view.shade.edges", "Шейдер: с рёбрами", Viewport::Shading::Edges},
                 {"view.shade.wire", "Шейдер: каркас", Viewport::Shading::Wire},
                 {"view.shade.overhangs", "Шейдер: нависания", Viewport::Shading::Overhangs}};
    const int saved = appSettings().value("view/shading", 0).toInt();
    for (const auto& m : modes) {
      const auto mode = m.mode;
      QAction* a = addCmd(mView, gView, m.id, u8(m.title), "", [this, mode] {
        view_->setShading(mode);
        appSettings().setValue("view/shading", static_cast<int>(mode));
        overhangBtn_->setChecked(mode == Viewport::Shading::Overhangs);
        if (mode == Viewport::Shading::Overhangs)
          statusBar()->showMessage(u8("Нависания: оранжево-красная клетка положе 50° к горизонту, жёлто-оранжевая положе 80°"), 6000);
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
    QAction* layersAct = addCmd(mView, gView, "view.layers", u8("Показывать слои печати на модели"), "", [this] {
      const bool on = !appSettings().value("view/layers", true).toBool();
      view_->setShowLayers(on);
      layersBtn_->setChecked(on);
      for (const Cmd& c : cmds_)
        if (c.id == "view.layers") c.act->setChecked(on);
      appSettings().setValue("view/layers", on);
    }, false, true);
    layersAct->setChecked(layers);

    const bool free = appSettings().value("view/freeOverlap", true).toBool();
    view_->setFreeOverlap(free);
    overlapBtn_->setChecked(free);
    QAction* overlap = addCmd(mView, gView, "view.overlap", u8("Свободное наложение моделей"), "", [this] {
      const bool on = !view_->freeOverlap();
      view_->setFreeOverlap(on);
      overlapBtn_->setChecked(on);
      for (const Cmd& c : cmds_)
        if (c.id == "view.overlap") c.act->setChecked(on);
      appSettings().setValue("view/freeOverlap", on);
      showToast({on ? u8("Наложение моделей: свободное") : u8("Наложение моделей: перетаскивание останавливается у других моделей")});
    }, false, true);
    overlap->setChecked(free);
    connect(overlapBtn_, &QToolButton::clicked, this, [this] { runCommand("view.overlap"); });
    mView->addSeparator();
  }
  addCmd(mView, gView, "view.xray", u8("Рентген (прозрачные модели)"), "Alt+Z", [this, syncView] {
    view_->setXray(!view_->xray());
    syncView();
  }, true, true);
  addCmd(mView, gView, "view.fit", u8("Показать все модели"), "Ctrl+Space", [this] { view_->fitAll(); });

  // Help
  addCmd(mSettings, gSettings, "settings.general", u8("Общие настройки…"), "", [this] { GeneralSettingsDialog(state_, this).exec(); }, false);
  addCmd(mSettings, gSettings, "help.shortcuts", u8("Горячие клавиши…"), "F1", [this] { editShortcuts(); }, false);
  addCmd(mSettings, gSettings, "setup.wizard", u8("Мастер настройки…"), "", [this] { runSetupWizard(); }, false);
  // the language takes effect on the next start (every window builds its texts once); both names stay readable
  auto* mLang = new QMenu(this);  // opens from the globe button of the title bar
  langBtn_->setMenu(mLang);
  auto* langGroup = new QActionGroup(mLang);
  for (const auto& [code, name] : {std::pair{"ru", "Русский"}, std::pair{"en", "English"}}) {
    QAction* a = mLang->addAction(QString::fromUtf8(name));
    a->setCheckable(true);
    a->setChecked(lang::code() == code);
    langGroup->addAction(a);
    const QString c = QString::fromLatin1(code);
    connect(a, &QAction::triggered, this, [this, c] {
      if (c == lang::code()) return;
      appSettings().setValue("ui/language", c);
      const auto answer = QMessageBox::question(
          this, QString::fromUtf8("Язык / Language"),
          QString::fromUtf8("Язык сменится после перезапуска программы. Перезапустить сейчас? Модели на столе не "
                            "сохранятся.\n\nThe language changes after a restart. Restart now? The models on the "
                            "plate are not kept."));
      if (answer != QMessageBox::Yes) return;
      skipClosePrompt_ = true;
      QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
      close();
    });
  }
  // on the title bar now; the command stays for a shortcut
  addCmd(nullptr, gHelp, "help.feedback", u8("Обратная связь…"), "", [this] { sendFeedback(); }, false);
  addCmd(mHelp, gHelp, "help.about", u8("О программе…"), "", [this] { showAbout(); }, false);

  // Buttons run the command they are named after.
  for (const auto& [w, id] : tips_) {
    auto* b = qobject_cast<QAbstractButton*>(w);
    if (!b) continue;
    for (const Cmd& c : cmds_)
      if (c.id == id) connect(b, &QAbstractButton::clicked, c.act, [act = c.act] { act->trigger(); });
  }
  refreshTooltips();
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
      u8("<h3>Resin Slicer</h3>"
         "<p>Версия пакета: <b>%1</b> (сборка %2, %3)</p>"
         "<p>Qt %4 · формат вывода: %5<br>Принтеров в каталоге: %6</p>"
         "<p style='color:#8a8f98'>Иконки: Feather и Lucide (MIT / ISC)</p>")
          .arg(QString(RS_VERSION), QString(RS_GIT_REV), QString::fromLatin1(__DATE__), QString::fromLatin1(qVersion()),
               QString::fromLatin1(state_.printer.format == rs::FileFormat::Ctb5 ? "CTB v5" : "Goo v5.1"))
          .arg(state_.catalog.entries().size());
  QMessageBox::about(this, u8("О программе"), text);
}

static std::vector<std::pair<QString, QString>> sizeItems(const rs::SupportCatalog& cat);

// The sizes and auto-support presets of a Lychee settings backup into the catalog: those with an id we have replace
// it, the others are added.
static void mergeLycheeSupports(rs::SupportCatalog& cat, const rs::LycheeSupportSettings& l) {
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
  const QString path = QFileDialog::getOpenFileName(this, u8("Импорт профилей поддержек из Lychee"), start,
                                                    u8("Настройки Lychee (*.lyx)"));
  if (path.isEmpty()) return;
  rs::LycheeSupportSettings l;
  std::string err;
  if (!rs::loadLycheeSettings(path.toStdString(), l, err)) {
    QMessageBox::warning(this, u8("Импорт из Lychee"), u8("Файл не прочитан: %1").arg(QString::fromStdString(err)));
    return;
  }
  const QString dir = QDir(userDataDir()).filePath("supports"), kept = QDir(dir).filePath("lychee.lyx");
  QDir().mkpath(dir);
  if (QFileInfo(path).absoluteFilePath() != QFileInfo(kept).absoluteFilePath()) {
    QFile::remove(kept);
    if (!QFile::copy(path, kept))
      QMessageBox::warning(this, u8("Импорт из Lychee"), u8("Не удалось сохранить копию в %1: после перезапуска профилей не будет").arg(kept));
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
  QString line = u8("Из Lychee: размеров поддержек %1, пресетов автоподдержек %2").arg(l.sizes.size()).arg(l.presets.size());
  if (!l.notRound.empty()) {
    QStringList names;
    for (const std::string& n : l.notRound) names << QString::fromStdString(n);
    line += "\n" + u8("Не конус и не цилиндр в Lychee, у нас будут круглыми: %1").arg(names.join(", "));
  }
  QMessageBox::information(this, u8("Импорт из Lychee"), line);
}

// A letter to the author, written here and sent from the user's own mail program (nothing leaves without them
// pressing Send there). The address and the tag that starts its subject come from feedback/feedback.json.
void MainWindow::sendFeedback() {
  QFile f(QDir(QCoreApplication::applicationDirPath()).filePath("feedback/feedback.json"));
  const QJsonObject cfg = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
  const QString email = cfg["email"].toString().trimmed(), tag = cfg["subjectTag"].toString().trimmed();
  if (!email.contains('@')) {
    QMessageBox::warning(this, u8("Обратная связь"), u8("Адрес для отзывов не задан: %1").arg(f.fileName()));
    return;
  }
  QDialog d(this);
  d.setWindowTitle(u8("Обратная связь"));
  auto* v = new QVBoxLayout(&d);
  auto* subject = new QLineEdit(&d);
  subject->setPlaceholderText(u8("Тема"));
  auto* body = new QPlainTextEdit(&d);
  body->setPlaceholderText(u8("Что случилось, что хотелось бы видеть…"));
  auto* info = new QCheckBox(u8("Приложить версию программы и системы"), &d);
  info->setChecked(true);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &d);
  buttons->addButton(u8("Написать письмо"), QDialogButtonBox::AcceptRole);
  connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  v->addWidget(new QLabel(u8("Письмо откроется в вашей почтовой программе, отправите его вы сами."), &d));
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
    QMessageBox::information(this, u8("Обратная связь"), u8("Почтовая программа не открылась. Напишите на %1, тема начинается с %2").arg(email, tag));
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
  statusBar()->showMessage(u8("Проект очищен. Ctrl+Z вернёт модели"), 5000);
}

void MainWindow::pasteModels() {
  if (!scene_.hasClipboard()) {
    statusBar()->showMessage(u8("Буфер пуст: сначала скопируйте модель (Ctrl+C)"), 4000);
    return;
  }
  scene_.paste();
}

// --------------------------------------------------------------------------- copying

void MainWindow::copyDialog() {
  if (scene_.selectedCount() == 0) {
    statusBar()->showMessage(u8("Выберите модель"), 4000);
    return;
  }
  QSettings s = appSettings();
  QDialog dlg(this);
  dlg.setWindowTitle(u8("Копирование"));
  dlg.setMinimumWidth(420);
  auto* v = new QVBoxLayout(&dlg);

  auto* sum = new QSpinBox;
  sum->setRange(1, 100000);
  auto* mode = new QComboBox;
  mode->addItem(u8("Массив"));
  mode->addItem(u8("Заполнить плиту"));
  auto* top = new QFormLayout;
  top->addRow(u8("Копий"), sum);
  top->addRow(u8("Режим"), mode);
  v->addLayout(top);

  auto* stack = new QStackedWidget;
  auto* nx = new QSpinBox, *ny = new QSpinBox;
  for (auto* b : {nx, ny}) b->setRange(1, 5000);
  nx->setValue(s.value("copy/nx", 2).toInt());
  ny->setValue(s.value("copy/ny", 2).toInt());
  auto* dx = dspin(-5000, 5000, 0.1, 2, u8(" мм")), *dy = dspin(-5000, 5000, 0.1, 2, u8(" мм"));
  dx->setValue(s.value("copy/dx", 0.5).toDouble());
  dy->setValue(s.value("copy/dy", 0.5).toDouble());
  auto* arr = new QWidget;
  auto* ag = new QGridLayout(arr);
  ag->addWidget(new QLabel(u8("Количество")), 0, 1, Qt::AlignHCenter);
  ag->addWidget(new QLabel(u8("Интервал")), 0, 2, Qt::AlignHCenter);
  auto* xl = new QLabel("X"), *yl = new QLabel("Y");
  xl->setStyleSheet("color: #e26a6a; font-weight: 600;");
  yl->setStyleSheet("color: #4cc38a; font-weight: 600;");
  ag->addWidget(xl, 1, 0);
  ag->addWidget(nx, 1, 1);
  ag->addWidget(dx, 1, 2);
  ag->addWidget(yl, 2, 0);
  ag->addWidget(ny, 2, 1);
  ag->addWidget(dy, 2, 2);
  stack->addWidget(arr);

  auto* fgap = dspin(0, 500, 0.5, 2, u8(" мм")), *fmargin = dspin(0, 500, 0.5, 2, u8(" мм"));
  fgap->setValue(s.value("copy/fgap", 2.0).toDouble());
  fmargin->setValue(s.value("copy/fmargin", 5.0).toDouble());
  auto* fill = new QWidget;
  auto* ff = new QFormLayout(fill);
  ff->addRow(u8("Зазор между копиями"), fgap);
  ff->addRow(u8("Отступ от краёв платы"), fmargin);
  stack->addWidget(fill);
  v->addWidget(stack);

  double ax0, ay0, ax1, ay1;  // the usable part of the plate
  state_.printer.usableArea(ax0, ay0, ax1, ay1);
  const double platX = ax1 - ax0, platY = ay1 - ay0, platCx = (ax0 + ax1) / 2, platCy = (ay0 + ay1) / 2;
  // the film takes only so many: worked out once, when filling is first asked for (it slices the selection)
  int byLoad = -2;
  auto* loadNote = new QLabel;
  loadNote->setObjectName("muted");
  loadNote->setWordWrap(true);
  ff->addRow(loadNote);
  bool sumEdited = false;
  auto syncSum = [&] {
    if (mode->currentIndex() == 1) {
      if (byLoad == -2) byLoad = copiesWithinFilmLimit();
      const int room = scene_.fillCount(platX, platY, fgap->value(), fmargin->value());
      const bool limited = byLoad >= 0 && byLoad < room;
      // what filling makes: a whole rectangle of copies within what the film takes
      const int made = limited ? scene_.fillCount(platX, platY, fgap->value(), fmargin->value(), byLoad) : room;
      loadNote->setText(limited ? u8("Нагрузка на плёнку позволяет %1 из %2 копий (предел %3 кгс), прямоугольником: %4")
                                      .arg(byLoad).arg(room).arg(state_.printer.filmLimitKgf, 0, 'f', 1).arg(made)
                                : QString());
      loadNote->setVisible(limited);
      sum->setEnabled(false);
      sum->setValue(std::max(1, made));
    } else {
      sum->setEnabled(true);
      if (!sumEdited) sum->setValue(std::max(1, nx->value() * ny->value() - 1));
    }
  };
  syncSum();
  QObject::connect(sum, &QSpinBox::editingFinished, &dlg, [&] { sumEdited = true; });
  QObject::connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int i) {
    stack->setCurrentIndex(i);
    syncSum();
  });
  for (auto* b : {nx, ny}) QObject::connect(b, qOverload<int>(&QSpinBox::valueChanged), &dlg, [&](int) {
    sumEdited = false;
    syncSum();
  });
  for (auto* b : {fgap, fmargin}) QObject::connect(b, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, [&](double) { syncSum(); });

  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("Применить"));
  box->button(QDialogButtonBox::Ok)->setObjectName("primary");
  box->button(QDialogButtonBox::Cancel)->setText(u8("Отмена"));
  v->addWidget(box);
  QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  if (dlg.exec() != QDialog::Accepted) return;

  s.setValue("copy/nx", nx->value());
  s.setValue("copy/ny", ny->value());
  s.setValue("copy/dx", dx->value());
  s.setValue("copy/dy", dy->value());
  s.setValue("copy/fgap", fgap->value());
  s.setValue("copy/fmargin", fmargin->value());
  const int made = mode->currentIndex() == 1
                       ? scene_.fillPlatform(platX, platY, fgap->value(), fmargin->value(), platCx, platCy,
                                             byLoad >= 0 ? byLoad : std::numeric_limits<int>::max())
                       : scene_.copyArray(nx->value(), ny->value(), dx->value(), dy->value(), sum->value());
  statusBar()->showMessage(made > 0 ? u8("Создано копий: %1").arg(made) : u8("Копии не созданы: модель не помещается или сетка пуста"), 6000);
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
  box->button(QDialogButtonBox::Ok)->setText(u8("Добавить"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("Отмена"));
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
    statusBar()->showMessage(u8("В этом шрифте у текста нет букв, которые можно выдавить"), 6000);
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
  dlg.setWindowTitle(u8("Текст"));
  auto* form = new QFormLayout(&dlg);
  auto* text = new QLineEdit(s.value("text/text", "Text").toString());
  text->setMinimumWidth(260);
  auto* font = new QFontComboBox;
  font->setCurrentFont(QFont(s.value("text/family", QFont().family()).toString()));
  auto* size = dspin(1, 500, 1, 1);
  size->setValue(s.value("text/size", 10.0).toDouble());
  size->setToolTip(u8("Высота шрифта: заглавные буквы примерно на 0,7 от неё"));
  auto* thick = dspin(0.1, 200, 0.5, 2);
  thick->setValue(s.value("text/thickness", 2.0).toDouble());
  auto* bold = new QCheckBox(u8("Жирный"));
  bold->setChecked(s.value("text/bold", false).toBool());
  auto* italic = new QCheckBox(u8("Курсив"));
  italic->setChecked(s.value("text/italic", false).toBool());
  form->addRow(u8("Текст"), text);
  form->addRow(u8("Шрифт"), font);
  form->addRow(u8("Размер шрифта, мм"), size);
  form->addRow(u8("Высота букв над столом, мм"), thick);
  auto* style = new QHBoxLayout;
  style->addWidget(bold);
  style->addWidget(italic);
  style->addStretch(1);
  form->addRow(style);
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("Добавить"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("Отмена"));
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

void MainWindow::cutDialog() {
  const int row = scene_.selected();
  if (row < 0 || row >= scene_.count()) return;
  const rs::Box box = scene_.at(row).box;
  QDialog dlg(this);
  dlg.setWindowTitle(u8("Разрез плоскостью"));
  auto* form = new QFormLayout(&dlg);
  auto* note = new QLabel(u8("Модель режется плоскостью, обе части закрываются ровной крышкой. Поддержки и дренажные "
                             "отверстия модели снимаются: к новой форме они не подходят."));
  note->setWordWrap(true);
  note->setMinimumWidth(340);
  note->setObjectName("muted");
  form->addRow(note);
  auto* axis = new QComboBox;
  axis->addItem(u8("Горизонтальная (по высоте Z)"), 2);
  axis->addItem(u8("Вертикальная, поперёк X"), 0);
  axis->addItem(u8("Вертикальная, поперёк Y"), 1);
  form->addRow(u8("Плоскость"), axis);
  auto* pos = new QDoubleSpinBox;
  pos->setDecimals(2);
  pos->setSuffix(u8(" мм"));
  form->addRow(u8("Положение"), pos);
  auto* hint = new QLabel;
  hint->setObjectName("muted");
  form->addRow(hint);
  auto* keep = new QComboBox;
  keep->addItem(u8("Обе части"), static_cast<int>(Scene::CutKeep::Both));
  keep->addItem(u8("Только верхнюю (по направлению нормали)"), static_cast<int>(Scene::CutKeep::Above));
  keep->addItem(u8("Только нижнюю"), static_cast<int>(Scene::CutKeep::Below));
  form->addRow(u8("Оставить"), keep);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  buttons->button(QDialogButtonBox::Ok)->setText(u8("Разрезать"));
  buttons->button(QDialogButtonBox::Cancel)->setText(u8("Отмена"));
  form->addRow(buttons);

  auto lo = [&](int a) { return a == 0 ? box.mn.x : a == 1 ? box.mn.y : box.mn.z; };
  auto hi = [&](int a) { return a == 0 ? box.mx.x : a == 1 ? box.mx.y : box.mx.z; };
  auto refresh = [&] {
    const int a = axis->currentData().toInt();
    pos->setRange(lo(a), hi(a));
    pos->setValue((lo(a) + hi(a)) / 2);
    hint->setText(u8("Модель занимает от %1 до %2 мм по этой оси.").arg(lo(a), 0, 'f', 2).arg(hi(a), 0, 'f', 2));
  };
  connect(axis, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, refresh);
  refresh();
  connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  if (dlg.exec() != QDialog::Accepted) return;

  const int a = axis->currentData().toInt();
  const rs::Vec3 normal{a == 0 ? 1.0 : 0.0, a == 1 ? 1.0 : 0.0, a == 2 ? 1.0 : 0.0};
  const rs::Vec3 point = normal * pos->value();
  QString why;
  rs::CutResult cut;
  const rs::Mesh& world = scene_.at(row).world();
  runBusy(u8("Разрез…"), [&] { cut = rs::cutMesh(world, point, normal); });
  const int made = scene_.applyCut(row, std::move(cut), static_cast<Scene::CutKeep>(keep->currentData().toInt()), &why);
  const QString line = made ? u8("Разрез: моделей %1").arg(made) : why;
  showToast({line}, made > 0);
  statusBar()->showMessage(line, 5000);
}

// --------------------------------------------------------------------------- calibration

void MainWindow::calibrationDialog() {
  QSettings s = appSettings();
  rs::ExposureMatrixSpec def;
  QDialog dlg(this);
  dlg.setWindowTitle(u8("Матрица экспозиций"));
  auto* form = new QFormLayout(&dlg);
  auto* note = new QLabel(u8("Плита кирпичиков: каждому светит своё время, все печатаются за один раз. По кирпичикам видно, "
                             "когда света мало (мягкие, оплывают) и когда много (отверстия 0,4–1 мм заплывают)."));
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
  auto* first = dspin(0.1, 600, 0.1, 2, u8(" с"));
  first->setValue(s.value("calibration/first", state_.print.exposure * 0.6).toDouble());
  first->setToolTip(u8("Самое короткое время. По умолчанию — 0,6 от обычной экспозиции профиля."));
  auto* step = dspin(0, 60, 0.1, 2, u8(" с"));
  step->setValue(s.value("calibration/step", def.step).toDouble());
  step->setToolTip(u8("На сколько каждый следующий кирпичик светит дольше (по рядам, слева направо)"));
  auto* size = dspin(8, 100, 1, 1, u8(" мм"));
  size->setValue(s.value("calibration/size", def.brickSize).toDouble());
  auto* gap = dspin(0, 50, 1, 1, u8(" мм"));
  gap->setValue(s.value("calibration/gap", def.gap).toDouble());
  auto* height = dspin(0.5, 50, 0.5, 1, u8(" мм"));
  height->setValue(s.value("calibration/height", def.height).toDouble());
  height->setToolTip(u8("Высота кирпичиков над нижними слоями. Чем выше, тем дольше печать."));
  auto* summary = new QLabel;
  summary->setObjectName("muted");
  form->addRow(u8("Кирпичиков по X"), cols);
  form->addRow(u8("Рядов по Y"), rows);
  form->addRow(u8("Первое время"), first);
  form->addRow(u8("Шаг"), step);
  form->addRow(u8("Сторона кирпичика"), size);
  form->addRow(u8("Промежуток"), gap);
  form->addRow(u8("Высота"), height);
  form->addRow(summary);
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(u8("Нарезать и сохранить…"));
  box->button(QDialogButtonBox::Cancel)->setText(u8("Отмена"));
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
    summary->setText(u8("Кирпичиков: %1, времена %2 … %3 с · занимает %4 × %5 мм")
                         .arg(n)
                         .arg(QString::fromStdString(rs::exposureLabel(m.firstExposure)),
                              QString::fromStdString(rs::exposureLabel(rs::exposureMatrixTime(m, n - 1))))
                         .arg(w, 0, 'f', 0)
                         .arg(d, 0, 'f', 0));
    double ax0, ay0, ax1, ay1;
    state_.printer.usableArea(ax0, ay0, ax1, ay1);
    const bool fits = w <= ax1 - ax0 + 1e-6 && d <= ay1 - ay0 + 1e-6;
    if (!fits)
      summary->setText(summary->text() + u8(" · не помещается на стол %1 × %2 мм").arg(ax1 - ax0, 0, 'f', 0).arg(ay1 - ay0, 0, 'f', 0));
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
      this, u8("Сохранить калибровочную печать"),
      QDir(state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir).filePath("exposure-matrix" + ext),
      QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext));
  if (path.isEmpty()) return;
  std::string err;
  rs::SliceReport report;
  const std::string out = (path.endsWith(ext, Qt::CaseInsensitive) ? path : path + ext).toStdString();
  bool ok = false;
  runBusy(u8("Матрица экспозиций…"), [&] {
    ok = rs::sliceExposureMatrix(m, state_.printer, state_.print, state_.resin, out, &report, err);
  });
  if (!ok) {
    warn(u8("Не удалось сделать калибровочную печать"), QString::fromStdString(err));
    return;
  }
  const QString line = u8("Матрица экспозиций записана: %1 кирпичиков, слоёв %2, печать около %3 мин")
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
    showToast({u8("✖ Быстрые действия: нет моделей, сначала откройте или добавьте модель")}, false);
    return;
  }
  if (slicePage_->running()) {
    statusBar()->showMessage(u8("Идёт нарезка: дождитесь окончания или прервите её"), 5000);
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
    if (ctx->journal.isEmpty()) ctx->journal << u8("— Нет включённых шагов: включите их в настройках (шестерёнка слева)");
    lastJournal_ = ctx->journal;
    // RS_QUICK_LOG: also write the journal to a file (automated checks)
    const QString logPath = qEnvironmentVariable("RS_QUICK_LOG");
    if (!logPath.isEmpty()) {
      QFile f(logPath);
      if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(ctx->journal.join("\n").toUtf8());
    }
    showToast(ctx->journal, ctx->failed == 0);
    statusBar()->showMessage(u8("Быстрые действия «%1»: выполнено шагов %2%3")
                                 .arg(quick_.active().name)
                                 .arg(ctx->done)
                                 .arg(ctx->failed ? u8(", с ошибками: %1").arg(ctx->failed) : QString()),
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
  const QString okMark = u8("✔ "), badMark = u8("✖ ");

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
          const QString what = id == "supports" ? u8("поддержки у моделей: %1") : id == "hollow" ? u8("полость в моделях: %1")
                                                                                                  : u8("моделей: %1");
          if (ok && n > 0) {
            ctx->journal << okMark + title + ": " + what.arg(n);
            ++ctx->done;
          } else {
            ctx->journal << badMark + title + (ok ? u8(": ничего не изменилось") : u8(": не выполнено"));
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
          runMeshJob(id == "repair" ? MeshAction::Repair : MeshAction::Hollow, {}, id == "hollow" ? &h : nullptr);
        }
        if (id == "supports" ? !supportJob_ : !meshJob_) {  // refused: another operation is running
          jobDone_ = nullptr;
          resume();
          ctx->journal << badMark + title + u8(": не запущено, идёт другая операция");
          ++ctx->failed;
          continue;
        }
        return;
      } else if (id == "braces") {
        rs::BraceOptions o;
        o.stepZ = supBraceStep_->value();
        o.cross = supBraceCross_->isChecked();
        const int n = scene_.addBraces(ctx->targets, o);
        ctx->journal << (n ? okMark + title + u8(": распорок %1").arg(n)
                           : badMark + title + u8(": некуда поставить (нужны две колонны поддержек на столе рядом)"));
        n ? ++ctx->done : ++ctx->failed;
      } else if (id == "raft") {
        int made = 0;
        QString why;
        for (int i : ctx->targets) {
          QString one;
          if (scene_.setRaft(i, true, supRaftT_->value(), supRaftM_->value(), &one)) ++made;
          else if (why.isEmpty()) why = one;
        }
        ctx->journal << (made ? okMark + title + u8(": моделей %1").arg(made) : badMark + title + ": " + why);
        made ? ++ctx->done : ++ctx->failed;
      } else if (id == "project") {
        const QString path = pickPath(p.projectAsk, p.projectDir, ".rsproj", u8("Проект (*.rsproj)"), u8("Сохранить проект"));
        if (path.isEmpty()) {
          ctx->journal << u8("— ") + title + u8(": отменено, конвейер остановлен");
          finish();
          return;
        }
        if (saveProjectTo(path)) {
          ctx->journal << okMark + title + ": " + QDir::toNativeSeparators(path);
          ++ctx->done;
        } else {
          ctx->journal << badMark + title + u8(": не записан");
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
        ctx->journal << (n ? okMark + title + u8(": моделей %1").arg(n) : badMark + title + u8(": нет подходящих моделей"));
        n ? ++ctx->done : ++ctx->failed;
      } else if (id == "orient") {
        if (p.rotX == 0 && p.rotY == 0 && p.rotZ == 0) {
          ctx->journal << u8("— ") + title + u8(": углы нулевые");
          continue;
        }
        const rs::Mat3 r = rs::Mat3::rotationXYZ(p.rotX, p.rotY, p.rotZ);
        for (int i : ctx->targets) {
          scene_.setSelection({i});
          scene_.rotateSelected(r, scene_.at(i).box.center());
        }
        scene_.setSelection(ctx->targets);
        ctx->journal << okMark + title + u8(": %1°, %2°, %3°").arg(p.rotX).arg(p.rotY).arg(p.rotZ);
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
          ctx->journal << okMark + title + u8(": создано копий %1").arg(made);
          ++ctx->done;
        } else if (byLoad == 0) {
          ctx->journal << badMark + title + u8(": нагрузка на плёнку не позволяет ни одной копии");
          ++ctx->failed;
        } else {
          ctx->journal << badMark + title + u8(": модель не помещается на плиту дважды");
          ++ctx->failed;
        }
      } else if (id == "layout") {
        autoArrange();
        ctx->journal << okMark + title;
        ++ctx->done;
      } else if (id == "export") {
        const QString path = pickPath(p.exportAsk, p.exportDir, ".stl", "STL (*.stl)", u8("Экспорт модели"));
        if (path.isEmpty()) {
          ctx->journal << u8("— ") + title + u8(": отменён, конвейер остановлен");
          finish();
          return;
        }
        const rs::Mesh mesh = scene_.combinedWorld();
        std::string err;
        if (mesh.empty()) {
          ctx->journal << badMark + title + u8(": нет данных");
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
                                      u8("Сохранить нарезку"));
        if (path.isEmpty()) {
          ctx->journal << u8("— ") + title + u8(": отменено, конвейер остановлен");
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
              if (ok && ctx->p.openManager) {
                slicePage_->sendNow();
                ctx->journal << okMark + u8("Выбор принтеров (ScaleX): окно открыто");
                ++ctx->done;
              } else if (ctx->p.openManager) {
                ctx->journal << u8("— Выбор принтеров: пропущен, нарезка не удалась");
              }
              if (*next) (*next)();  // continue with the steps that follow the slice
              else finish();
            },
            Qt::SingleShotConnection);
        slicePage_->startSlice();
        if (!slicePage_->running()) {  // refused to start (for example, nothing to slice)
          disconnect(conn);
          ctx->journal << badMark + title + u8(": не запущена");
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

// Every row shows the profile name; with the cursor over it the operations appear: its settings, copy, rename,
// delete. The operations run on the next turn of the event loop because they rebuild this very list.
void MainWindow::refreshProfiles() {
  updatingList_ = true;
  const QSignalBlocker block(profileList_);
  profileList_->clear();
  for (int i = 0; i < static_cast<int>(state_.profiles.size()); ++i) {
    auto* item = new QListWidgetItem;
    item->setSizeHint(QSize(0, 34));
    profileList_->addItem(item);

    auto* row = new QWidget;
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(12, 0, 6, 0);
    h->setSpacing(2);
    auto* name = new QLabel(state_.profiles[static_cast<size_t>(i)].name);
    name->setAttribute(Qt::WA_TransparentForMouseEvents);  // clicks and double clicks reach the list
    h->addWidget(name, 1);

    auto* ops = new QWidget;
    auto* oh = new QHBoxLayout(ops);
    oh->setContentsMargins(0, 0, 0, 0);
    oh->setSpacing(1);
    auto op = [&](Ico ic, const QString& tip, void (MainWindow::*fn)(int)) {
      auto* b = new QToolButton;
      b->setObjectName("rowBtn");
      b->setIcon(makeIcon(ic, 16, QColor("#ffffff")));
      b->setIconSize(QSize(16, 16));
      b->setFixedSize(24, 24);
      b->setToolTip(tip);
      connect(b, &QToolButton::clicked, this, [this, i, fn] { QTimer::singleShot(0, this, [this, i, fn] { (this->*fn)(i); }); });
      oh->addWidget(b);
    };
    op(Ico::Gear, u8("Настройки профиля"), &MainWindow::profileSettings);
    op(Ico::Copy, u8("Копировать профиль"), &MainWindow::profileDuplicate);
    op(Ico::Edit, u8("Переименовать"), &MainWindow::profileRename);
    op(Ico::Trash, u8("Удалить"), &MainWindow::profileRemove);
    ops->hide();
    h->addWidget(ops);
    row->setProperty("ops", QVariant::fromValue(static_cast<QObject*>(ops)));
    row->installEventFilter(this);  // shows the operations while the cursor is over the row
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
  state_.addProfile(state_.profiles[static_cast<size_t>(i)].name + u8(" (копия)"));
  profilesChanged();
}

void MainWindow::profileRename(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  bool ok = false;
  const QString name = QInputDialog::getText(this, u8("Профиль печати"), u8("Название профиля"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(i)].name, &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  state_.renameProfile(i, name);
  refreshProfiles();
}

void MainWindow::profileRemove(int i) {
  if (i < 0 || i >= static_cast<int>(state_.profiles.size())) return;
  if (state_.profiles.size() < 2) {
    statusBar()->showMessage(u8("Должен остаться хотя бы один профиль"), 4000);
    return;
  }
  if (QMessageBox::question(this, u8("Профиль печати"), u8("Удалить профиль «%1»?").arg(state_.profiles[static_cast<size_t>(i)].name)) !=
      QMessageBox::Yes)
    return;
  state_.removeProfile(i);
  profilesChanged();
}

// The active print profile changed: everything that shows or uses its values follows.
void MainWindow::profilesChanged() {
  refreshStatus();
  slicePage_->markStale();
  slicePage_->refresh();
  refreshProfiles();
}

void MainWindow::profileNew() {
  bool ok = false;
  const QString name = QInputDialog::getText(this, u8("Новый профиль печати"), u8("Название профиля"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(state_.profileIndex)].name + u8(" (копия)"), &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  state_.addProfile(name);
  profilesChanged();
}

void MainWindow::profileImport() {
  const QString path = QFileDialog::getOpenFileName(this, u8("Импорт профилей печати"), state_.lastDir, "JSON (*.json)");
  if (path.isEmpty()) return;
  QString err;
  const int n = state_.importProfiles(path, &err);
  if (n < 0) {
    warn(u8("Импорт профилей"), err);
    return;
  }
  statusBar()->showMessage(u8("Добавлено профилей: %1").arg(n), 5000);
  refreshProfiles();
}

void MainWindow::profileExport(bool all) {
  const QString base = all ? QString("profiles") : state_.profiles[static_cast<size_t>(state_.profileIndex)].name;
  const QString path = QFileDialog::getSaveFileName(this, u8("Экспорт профилей печати"),
                                                    QDir(state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir).filePath(base + ".json"),
                                                    "JSON (*.json)");
  if (path.isEmpty()) return;
  QString err;
  if (!state_.exportProfiles(path, all ? -1 : state_.profileIndex, &err)) warn(u8("Экспорт профилей"), err);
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
  menu.addAction(u8("Переименовать…"), this, [this] {
    bool ok = false;
    const QString name = QInputDialog::getText(this, u8("Профиль печати"), u8("Название профиля"), QLineEdit::Normal,
                                               state_.profiles[static_cast<size_t>(state_.profileIndex)].name, &ok);
    if (ok && !name.trimmed().isEmpty()) {
      state_.renameProfile(state_.profileIndex, name);
      refreshProfiles();
    }
  });
  menu.addAction(u8("Дублировать"), this, [this] {
    state_.addProfile(state_.profiles[static_cast<size_t>(state_.profileIndex)].name + u8(" (копия)"));
    profilesChanged();
  });
  menu.addAction(u8("Сбросить к значениям принтера"), this, [this] {
    state_.resetProfile(state_.profileIndex);
    profilesChanged();
  });
  menu.addAction(u8("Экспорт…"), this, [this] { profileExport(false); });
  menu.addSeparator();
  QAction* del = menu.addAction(u8("Удалить"), this, [this] {
    if (!state_.removeProfile(state_.profileIndex)) statusBar()->showMessage(u8("Должен остаться хотя бы один профиль"), 4000);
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
  fileTitle_->setText(u8("Список файлов (%1)").arg(scene_.count()));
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

namespace {

// Models with the same layers: copies (the same mesh, turn, scale and height, the same supports) have them wherever
// they stand, so one of them is sliced and counted as many times.
struct LoadGroup {
  std::shared_ptr<const rs::Mesh> model;  // ModelItem::local of one of the copies
  double z = 0;                            // where it stands: local moved up by this
  std::shared_ptr<const rs::Mesh> supports;  // its supports (null: none); layer areas do not depend on XY
  int count = 0;
};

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

std::vector<LoadGroup> loadGroups(const Scene& scene, const std::function<bool(const ModelItem&)>& take) {
  std::vector<LoadGroup> groups;
  std::vector<const SupportSet*> sets;  // of each group; copies: the same mesh, height and supports (as sliceShapes)
  for (int i = 0; i < scene.count(); ++i) {
    const ModelItem& it = scene.at(i);
    if (!it.visible || !take(it) || !it.local) continue;
    size_t g = 0;
    while (g < groups.size() && !(groups[g].model == it.local && std::fabs(groups[g].z - it.pl.position.z) < 1e-9 &&
                                  sets[g] == it.supports.get()))
      ++g;
    if (g < groups.size()) {
      ++groups[g].count;
      continue;
    }
    sets.push_back(it.supports.get());
    groups.push_back({it.local, it.pl.position.z, it.supports ? it.supports->mesh : nullptr, 1});
  }
  return groups;
}

// The cured area of every layer of the groups together, mm²; nothing when cancelled.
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

}  // namespace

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
    const std::vector<float> areas = groupAreas(groups, h, cancel.get());
    if (areas.empty()) return;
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
  ovLayerH_->setText(u8("%1 мм").arg(p.layerHeight, 0, 'f', 2));
  ovLayers_->setText(QString::number(layers));
  ovExposure_->setText(u8("%1 с").arg(p.exposure, 0, 'f', 1));
  ovTime_->setText(layers ? u8("%1 ч %2 мин").arg(m / 60).arg(m % 60) : u8("0 ч 0 мин"));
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
  if (const rs::SliceReport* load = slicePage_ ? slicePage_->filmLoad() : nullptr) {
    shownKgf = load->peakKgf;
    ovLoad_->setText(u8("%1 кгс · слой %2").arg(load->peakKgf, 0, 'f', 1).arg(load->peakLayer + 1));
  } else if (liveKgf_ >= 0) {
    shownKgf = liveKgf_;
    ovLoad_->setText(u8("≈%1 кгс · слой %2").arg(liveKgf_, 0, 'f', 1).arg(liveLayer_ + 1));
  } else {
    ovLoad_->setText(b.valid() ? u8("считается…") : u8("—"));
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

  sbSel_->setText(u8("Выбрано моделей: %1").arg(scene_.selectedCount()));
  sbVerts_->setText(u8("Вершин: %1").arg(verts));
  sbTris_->setText(u8("   Треугольников: %1").arg(tris));
  sbVolume_->setText(u8("   Объём: %1 мл · %2 г   ").arg(volume / 1000.0, 0, 'f', 2)
                         .arg(volume / 1000.0 * state_.resin.density, 0, 'f', 1));

  const rs::PrinterProfile& pr = state_.printer;
  bool outside = false;
  if (b.valid())
    outside = !pr.fitsArea(b.mn.x, b.mn.y, b.mx.x, b.mx.y) || b.mx.z > pr.sizeZ;
  sbFit_->setText(outside ? u8("   <span style='color:#e26a6a'>Модель выходит за пределы платформы</span>")
                          : u8("   Платформа %1 × %2 мм").arg(pr.sizeX, 0, 'f', 1).arg(pr.sizeY, 0, 'f', 2));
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

int MainWindow::loadModels(const QStringList& given) {
  // a project among the files opens as a project
  QStringList paths;
  for (const QString& p : given) {
    if (p.endsWith(".rsproj", Qt::CaseInsensitive)) openProject(p);
    else paths << p;
  }
  if (paths.isEmpty()) return 0;
  const QStringList files = expandPaths(paths);
  if (files.isEmpty()) {
    statusBar()->showMessage(u8("Модели не найдены (STL, OBJ, 3MF, PLY, CHITUBOX, Lychee)"), 5000);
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
  showProgress(u8("Загрузка моделей…"), 0, files.size() > 1 ? static_cast<int>(files.size()) : 0,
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
    showProgress(u8("Загрузка: %1 из %2 · %3").arg(st.consumed + 1).arg(total).arg(name),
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
  if (st->added > 0) {
    if (scene_.count() > 1 && !st->keepLayout) autoArrange();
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
                               : u8("%1 моделей").arg(st->added);
      setProjectName(name);
    }
    QString msg = u8("Загружено моделей: %1 за %2 с").arg(st->added).arg(st->timer.elapsed() / 1000.0, 0, 'f', 1);
    if (st->lycheeBare)
      msg += u8(" · Lychee: модели в исходном виде; масштаб, поворот, место и поддержки из проекта не прочитаны") +
             (st->lycheeWhy.isEmpty() ? QString() : " (" + st->lycheeWhy + ")");
    else if (st->lychee)
      msg += u8(" · Lychee: место, масштаб и поворот из проекта, поддержек: %1").arg(st->lycheeSupports);
    if (st->lycheeRafts) msg += u8(", подложек: %1").arg(st->lycheeRafts);
    if (st->lycheeHoles) msg += u8(", отверстий: %1").arg(st->lycheeHoles);
    if (!st->hollow.empty()) msg += u8(", полость: %1").arg(st->hollow.size());
    statusBar()->showMessage(msg, st->lychee ? 15000 : 6000);
  } else if (st->cancelled) {
    statusBar()->showMessage(u8("Загрузка прервана"), 5000);
  }
  if (!st->hollow.empty()) QTimer::singleShot(0, this, [this, jobs = st->hollow] { runLycheeHollow(jobs); });
  if (!st->errors.isEmpty()) {
    const int shown = std::min<int>(8, static_cast<int>(st->errors.size()));
    QString text = st->errors.mid(0, shown).join("\n");
    if (st->errors.size() > shown) text += u8("\n… и ещё %1").arg(st->errors.size() - shown);
    warn(u8("Не удалось открыть часть моделей"), text);
  }
}

void MainWindow::openFiles() {
  const QStringList files = QFileDialog::getOpenFileNames(
      this, u8("Открыть модели"), state_.lastDir,
      u8("Модели и проекты (*.stl *.obj *.3mf *.ply *.rsproj *.chitubox *.lys);;Проект CHITUBOX (*.chitubox);;"
         "Проект Lychee (*.lys);;Все файлы (*)"));
  if (files.isEmpty()) return;
  loadModels(files);
  state_.save();
}

void MainWindow::openFolder() {
  const QString dir = QFileDialog::getExistingDirectory(this, u8("Папка с моделями"), state_.lastDir);
  if (dir.isEmpty()) return;
  loadModels({dir});
  state_.save();
}

void MainWindow::exportStl() {
  const rs::Mesh m = scene_.combinedWorld();
  if (m.empty()) {
    statusBar()->showMessage(u8("Нет моделей для экспорта"), 4000);
    return;
  }
  const QString p = QFileDialog::getSaveFileName(this, u8("Экспорт STL"), state_.lastDir + "/export.stl", "STL (*.stl)");
  if (p.isEmpty()) return;
  std::string err;
  bool ok = false;
  runBusy(u8("Экспорт STL…"), [&] { ok = rs::saveSTL(p.toStdString(), m, err); });
  if (!ok) warn("STL", QString::fromStdString(err));
  else if (!scene_.combinedCuts().empty())
    statusBar()->showMessage(u8("Отверстия вырезаются только при нарезке: в этом STL их нет"), 8000);
}

void MainWindow::autoArrange() {
  std::vector<std::string> warnings;
  scene_.arrange(state_.printer, gap_ ? gap_->value() : 5.0, &warnings);
  if (!warnings.empty()) statusBar()->showMessage(u8("Модели не помещаются на платформе"), 5000);
}

void MainWindow::printerChanged() {
  view_->setPrinter(state_.printer);
  rebuildPrinterTabs();
  refreshProfiles();
  refreshStatus();
  slicePage_->markStale();
  slicePage_->refresh();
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
    setupDim_->deleteLater();
  });
  layoutOverlays();
  setupDim_->show();
}

void MainWindow::selectPrinter(const std::string& id) {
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

// --- supports

struct MainWindow::SupportJob {
  struct Task {
    int row;
    std::shared_ptr<rs::Mesh> base;
    rs::Mesh world;
    std::shared_ptr<SupportSet> set;
  };
  std::vector<Task> tasks;
  rs::AutoSupportPreset preset;
  rs::SupportCatalog cat;
  double layerHeight = 0.05;
  rs::SupportControl ctl;
  std::atomic<int> model{0}, layer{0}, layers{0};
  std::future<void> fut;
  QTimer tick;
  QElapsedTimer timer;
  ~SupportJob() {
    ctl.cancel = true;
    if (fut.valid()) fut.wait();
  }
};

static void mergeLycheeSupports(rs::SupportCatalog& cat, const rs::LycheeSupportSettings& l);

// The support profiles as the list shows them (name, id): the user's own first, then the built-in ones.
static std::vector<std::pair<QString, QString>> sizeItems(const rs::SupportCatalog& cat) {
  std::vector<std::pair<QString, QString>> own, builtIn;
  for (const rs::SupportSize& z : cat.sizes)
    (z.id.rfind("lyx-", 0) == 0 ? own : builtIn).push_back({QString::fromStdString(z.name), QString::fromStdString(z.id)});
  own.insert(own.end(), builtIn.begin(), builtIn.end());
  return own;
}

QWidget* MainWindow::buildSupportPage(QWidget* header) {
  supportCat_ = rs::defaultSupportCatalog();
  const QString file = QDir(QCoreApplication::applicationDirPath()).filePath("supports/supports.json");
  if (QFileInfo::exists(file)) {
    std::string err;
    if (!rs::loadSupportCatalog(file.toStdString(), supportCat_, err))
      qWarning("supports file %s: %s", qPrintable(file), err.c_str());
  }

  {  // support profiles imported from Lychee
    rs::LycheeSupportSettings l;
    std::string err;
    const QString lyx = QDir(userDataDir()).filePath("supports/lychee.lyx");
    if (QFileInfo::exists(lyx)) {
      if (rs::loadLycheeSettings(lyx.toStdString(), l, err)) mergeLycheeSupports(supportCat_, l);
      else qWarning("%s: %s", qPrintable(lyx), err.c_str());
    }
  }
  supportCatDefault_ = supportCat_;
  {  // what the user changed in the sizes stays changed
    const QSettings st = appSettings();
    for (rs::AutoSupportPreset& p : supportCat_.presets)
      for (const PresetField& fld : presetFields()) {
        const QString key = QString("supports/preset/%1/%2").arg(QString::fromStdString(p.id), fld.key);
        const double x = st.value(key, fld.value(p)).toDouble();
        if (std::isfinite(x) && x >= fld.lo && x <= fld.hi) fld.value(p) = x;
      }
    for (rs::SupportSize& z : supportCat_.sizes) {
      const QString name = st.value(QString("supports/size/%1/name").arg(QString::fromStdString(z.id))).toString();
      if (!name.isEmpty()) z.name = name.toStdString();
    }
    for (rs::SupportSize& z : supportCat_.sizes)
      for (const SizeField& f : sizeFields(z)) {
        const QString key = QString("supports/size/%1/%2").arg(QString::fromStdString(z.id), f.key);
        if (!st.contains(key)) continue;
        const double x = st.value(key).toDouble();
        if (std::isfinite(x) && x >= f.lo && x <= f.hi) *f.value = x;
      }
  }

  auto* page = new QWidget;
  auto* v = new QVBoxLayout(page);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(0);
  v->addWidget(header);
  auto* body = new QWidget;
  auto* f = new QVBoxLayout(body);
  f->setContentsMargins(14, 2, 12, 8);
  f->setSpacing(6);

  // the settings of the automatic supports: a box of their own, folded, next to the button that runs them
  auto* autoBox = new QGroupBox(u8("Автоподдержки"));
  autoBox->setCheckable(true);
  autoBox->setChecked(appSettings().value("supports/autoOpen", false).toBool());
  auto* autoOuter = new QVBoxLayout(autoBox);
  autoOuter->setContentsMargins(4, 18, 4, 6);  // the title of the box stands in the top margin
  auto* autoBody = new QWidget;
  auto* av = new QVBoxLayout(autoBody);
  av->setContentsMargins(0, 0, 0, 0);
  av->setSpacing(4);
  autoOuter->addWidget(autoBody);
  autoBody->setVisible(autoBox->isChecked());
  connect(autoBox, &QGroupBox::toggled, autoBody, [autoBody](bool on) {
    autoBody->setVisible(on);
    appSettings().setValue("supports/autoOpen", on);
  });
  auto* pr = new QHBoxLayout;
  pr->addWidget(new QLabel(u8("Набор")));
  supPreset_ = new QComboBox;
  for (const rs::AutoSupportPreset& p : supportCat_.presets)
    supPreset_->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
  pr->addWidget(supPreset_, 1);
  QToolButton* presetStar = nullptr;
  QWidget* presetChips = favoriteChips(supPreset_, "preset", presetStar);
  pr->addWidget(presetStar);
  av->addLayout(pr);
  av->addWidget(presetChips);

  supIslands_ = new QCheckBox(u8("Острова"));
  supIslands_->setToolTip(u8("Участки слоя, под которыми ничего нет: они висят в воздухе"));
  supOverhangs_ = new QCheckBox(u8("Нависания"));
  supStab_ = new QCheckBox(u8("Стабилизация"));
  supStab_->setToolTip(u8("Редкие поддержки на крутых поверхностях, чтобы деталь не отрывалась"));
  supGround_ = new QCheckBox(u8("Только от платформы"));
  supGround_->setToolTip(u8("Не ставить поддержки на саму модель: точки, откуда до платформы не дойти, пропускаются"));
  auto* liftRow = new QWidget;
  auto* lr = new QHBoxLayout(liftRow);
  lr->setContentsMargins(0, 0, 0, 0);
  supLift_ = new QCheckBox(u8("Поднять на"));
  supLift_->setToolTip(u8("Поднять модель над платформой, чтобы под ней поместились поддержки"));
  supLiftH_ = dspin(0, 50, 0.5, 1, u8(" мм"));
  lr->addWidget(supLift_);
  lr->addWidget(supLiftH_, 1);
  {  // the automatic supports in tabs, as Lychee has them: what is supported, and the numbers of the preset
    QStringList autoTitles;
    auto* autoStack = new QStackedWidget;
    auto tab = [&](const char* title, const std::vector<QWidget*>& first, const std::vector<const char*>& keys) {
      autoTitles << u8(title);
      auto* w = new QWidget;
      auto* g = new QGridLayout(w);
      g->setContentsMargins(0, 2, 0, 0);
      g->setVerticalSpacing(2);
      g->setHorizontalSpacing(2);
      g->setColumnStretch(0, 1);
      int row = 0;
      for (QWidget* c : first) g->addWidget(c, row++, 0, 1, 2);
      for (const char* key : keys)
        for (const PresetField& fld : presetFields()) {
          if (std::string(fld.key) != key) continue;
          auto* b = dspin(fld.lo, fld.hi, fld.step, fld.decimals, u8(fld.suffix));
          b->setFixedWidth(80);
          g->addWidget(new QLabel(u8(fld.label)), row, 0);
          g->addWidget(b, row++, 1);
          presetBoxes_.push_back({key, b});
          connect(b, &QDoubleSpinBox::valueChanged, this, [this, &fld](double x) {  // the preset keeps it, here and next time
            const std::string id = supPreset_->currentData().toString().toStdString();
            for (rs::AutoSupportPreset& p : supportCat_.presets)
              if (p.id == id) fld.value(p) = x;
            appSettings().setValue(QString("supports/preset/%1/%2").arg(QString::fromStdString(id), fld.key), x);
          });
        }
      g->setRowStretch(row, 1);
      autoStack->addWidget(w);
    };
    tab("Авто", {supIslands_, supOverhangs_, supStab_, liftRow}, {});
    tab("Структура", {supGround_}, {"searchGround"});
    tab("Острова", {}, {"island0Spacing", "island1From", "island1Spacing", "island2From", "island2Spacing"});
    tab("Нависания", {}, {"ignoreOverhangUnder", "overhangMinArea", "overhang0Spacing", "overhang1From",
                          "overhang1Spacing", "overhang2From", "overhang2Spacing"});
    tab("Стабилизация", {}, {"stabilizationDensity", "stabilizationMinArea", "stabilizationAngle"});
    // the stack is as tall as the shown tab, not the tallest one: hidden tabs are left out of its size
    auto show = [autoStack](int idx) {
      for (int i = 0; i < autoStack->count(); ++i)
        autoStack->widget(i)->setSizePolicy(QSizePolicy::Preferred, i == idx ? QSizePolicy::Preferred : QSizePolicy::Ignored);
      autoStack->setCurrentIndex(idx);
      autoStack->adjustSize();
    };
    show(0);
    QWidget* autoTab = wrappingTabs(autoTitles, {}, 3, autoStack, show);
    auto* reset = new QToolButton;
    reset->setText(u8("↺"));
    reset->setToolTip(u8("Вернуть числа пресета как в каталоге"));
    connect(reset, &QToolButton::clicked, this, [this] {
      const std::string id = supPreset_->currentData().toString().toStdString();
      const rs::AutoSupportPreset* def = supportCatDefault_.preset(id);
      if (!def) return;
      for (rs::AutoSupportPreset& p : supportCat_.presets) {
        if (p.id != id) continue;
        rs::AutoSupportPreset d = *def;
        for (const PresetField& fld : presetFields()) fld.value(p) = fld.value(d);
      }
      QSettings st = appSettings();
      st.remove(QString("supports/preset/%1").arg(QString::fromStdString(id)));
      supportPresetChanged();
    });
    pr->addWidget(reset);  // next to the preset whose numbers it brings back: the tabs get the whole width
    av->addWidget(autoTab);
    av->addWidget(autoStack);
  }

  // supports by hand
  auto* manual = new QLabel(u8("Клик по модели ставит поддержку, клик по поддержке выделяет её"));
  manual->setToolTip(u8("Shift+клик добавляет поддержку к выделенным или снимает её. Перетаскивание выделенной "
                        "переносит точку касания по модели. Delete удаляет выделенные (с их распорками и слитыми с ними), "
                        "Ctrl+A выделяет все, Esc снимает выделение. Пробел включает продвинутое редактирование: у выбранной поддержки "
                        "появляются точки и гизмо, чтобы двигать их по осям. Alt+перетаскивание точки двигает её сразу, "
                        "без выделения. Рамка по пустому месту выбирает поддержки внутри неё (Shift добавляет). "
                        "Кнопки распорок действуют только на выбранные поддержки, если они выбраны. Ctrl делает "
                        "поддержку тонкой. Alt+клик ставит кончик на любую поверхность, второй Alt+клик — основание: по "
                        "столу — там, по поддержке — сливает с ней (с поддержки на поддержку — распорка); ПКМ, Esc или "
                        "отпущенный Alt отменяют. Alt+перетаскивание поддержки переносит её основание, распорки — её "
                        "конец по колонне. Alt+B ставит распорки, "
                        "Alt+V ставит основания выбранных ровно под кончики, Alt+N сводит выбранные на одно основание."));
  manual->setObjectName("muted");
  manual->setWordWrap(true);
  auto* sr = new QHBoxLayout;
  sr->addWidget(new QLabel(u8("Профиль")));
  supSize_ = new QComboBox;
  for (const auto& [name, id] : sizeItems(supportCat_)) supSize_->addItem(name, id);
  supSize_->setCurrentIndex(std::max(0, supSize_->findData(QString("spl1"))));
  for (QComboBox* c : {supPreset_, supSize_}) {  // a long name must not widen the panel
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    c->setMinimumContentsLength(6);
  }
  sr->addWidget(supSize_, 1);
  QToolButton* sizeStar = nullptr;
  QWidget* sizeChips = favoriteChips(supSize_, "size", sizeStar);
  sr->addWidget(sizeStar);
  auto* sizeImport = new QToolButton;
  sizeImport->setText(QStringLiteral("⤓"));
  sizeImport->setToolTip(u8("Импорт профилей поддержек из Lychee (.lyx)"));
  sr->addWidget(sizeImport);
  connect(sizeImport, &QToolButton::clicked, this, [this] { runCommand("support.importLychee"); });
  auto* sizeName = new QToolButton;
  sizeName->setText(QStringLiteral("✎"));
  sizeName->setToolTip(u8("Переименовать размер"));
  sr->addWidget(sizeName);
  connect(sizeName, &QToolButton::clicked, this, [this] {
    const QString id = supSize_->currentData().toString();
    bool ok = false;
    const QString name = QInputDialog::getText(this, u8("Переименовать размер"), u8("Название"), QLineEdit::Normal,
                                               supSize_->currentText(), &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    for (rs::SupportSize& z : supportCat_.sizes)
      if (z.id == id.toStdString()) z.name = name.toStdString();
    supSize_->setItemText(supSize_->currentIndex(), name);
    appSettings().setValue(QString("supports/size/%1/name").arg(id), name);
  });
  f->addWidget(manual);
  f->addLayout(sr);
  f->addWidget(sizeChips);
  supMini_ = new QCheckBox(u8("Мини-поддержка"));
  supMini_->setToolTip(u8("Новые поддержки самого тонкого размера (то же, что Ctrl+Alt)"));
  f->addWidget(supMini_);
  auto* rr = new QHBoxLayout;
  rr->addWidget(new QLabel(u8("Шаг ряда")));
  supRowStep_ = dspin(0.5, 50, 0.5, 1, u8(" мм"));
  supRowStep_->setToolTip(u8("Alt и два клика по модели: между ними встанет ряд поддержек с этим шагом"));
  supRowStep_->setValue(appSettings().value("supports/rowStep", 3.0).toDouble());
  connect(supRowStep_, &QDoubleSpinBox::valueChanged, this, [](double v) { appSettings().setValue("supports/rowStep", v); });
  rr->addWidget(supRowStep_, 1);
  f->addLayout(rr);

  // the dimensions of the support, as Lychee has them: tabs for its parts, of the picked supports or of the chosen size
  sizeApply_ = new QTimer(this);
  sizeApply_->setSingleShot(true);
  sizeApply_->setInterval(350);
  connect(sizeApply_, &QTimer::timeout, this, &MainWindow::sizeEdited);
  supParams_ = new QGroupBox(u8("Параметры профиля"));
  supParams_->setCheckable(true);
  supParams_->setChecked(appSettings().value("supports/paramsOpen", true).toBool());
  auto* pv = new QVBoxLayout(supParams_);
  pv->setContentsMargins(4, 18, 4, 6);  // the title of the box stands in the top margin
  auto* pbody = new QWidget;
  auto* pbl = new QVBoxLayout(pbody);
  pbl->setContentsMargins(0, 0, 0, 0);
  pbl->setSpacing(4);
  pv->addWidget(pbody);
  {
    rs::SupportSize tmp;
    const std::vector<SizeField> all = sizeFields(tmp);
    struct Tab {
      const char* title;
      std::vector<const char*> keys;
    };
    // a field may stand on two tabs (as in Lychee): both show the same value
    const std::vector<Tab> tabs = {{"Общее", {"contactD", "tipLength", "columnD"}},
                                   {"Кончик", {"penetration", "contactD", "tipLength", "breakD"}},
                                   {"Колонна", {"columnD"}},
                                   {"Основание", {"baseD", "baseH", "coneH", "coneStart"}},
                                   {"Низ", {"baseTipContactD", "baseTipLength"}}};
    // the support drawn with these numbers: what the field under the cursor changes is lit up and measured
    auto* diagram = new SupportDiagram;
    auto* stack = new QStackedWidget;
    QStringList titles;
    int index = 0;
    for (const Tab& tab : tabs) {
      titles << u8(tab.title);
      auto* pageW = new QWidget;
      auto* pg = new QGridLayout(pageW);
      pg->setContentsMargins(0, 2, 0, 0);
      pg->setVerticalSpacing(2);
      pg->setHorizontalSpacing(2);
      pg->setColumnStretch(0, 1);
      int row = 0;
      for (const char* key : tab.keys)
        for (const SizeField& fld : all) {
          if (std::string(fld.key) != key) continue;
          auto* b = dspin(fld.lo, fld.hi, fld.step, fld.decimals, std::string(key) == "coneStart" ? QString() : u8(" мм"));
          b->setButtonSymbols(QAbstractSpinBox::PlusMinus);
          auto* lab = new QLabel(u8(fld.label));
          b->setFixedWidth(80);  // with the longest label it is as wide as the panel lets it be
          pg->addWidget(lab, row, 0);
          pg->addWidget(b, row++, 1);
          sizeBoxes_.push_back({key, b});
          connect(b, &QDoubleSpinBox::valueChanged, this, [this, k = std::string(key)](double v) {
            if (sizeBusy_) return;
            sizePending_.push_back({k, v});
            sizeApply_->start();
          });
          connect(b, &QDoubleSpinBox::valueChanged, diagram, [diagram, k = std::string(key)](double v) { diagram->setValue(k, v); });
          auto* hover = new HoverCall(b, [diagram, k = std::string(key)] { diagram->setFocusKey(k); });
          b->installEventFilter(hover);
          lab->installEventFilter(hover);
          if (QWidget* edit = b->findChild<QLineEdit*>()) edit->installEventFilter(hover);  // it takes the focus, not the box
        }
      pg->setRowStretch(row, 1);
      stack->addWidget(pageW);
      ++index;
    }
    auto pickPart = [stack, diagram, tabs](int i) {  // a part chosen: its first number is shown at once
      stack->setCurrentIndex(i);
      if (i >= 0 && i < static_cast<int>(tabs.size()) && !tabs[static_cast<size_t>(i)].keys.empty())
        diagram->setFocusKey(tabs[static_cast<size_t>(i)].keys.front());
    };
    pbl->addWidget(wrappingTabs(titles, {{}, {}, {}, {}, u8("Нижний кончик: у поддержки, что стоит на модели")}, 3, stack, pickPart));
    pbl->addWidget(diagram);
    pbl->addWidget(stack);
    pickPart(0);
    auto* sizeReset = new QPushButton(u8("Как в каталоге"));
    sizeReset->setToolTip(u8("Вернуть размеру значения из файла каталога (выбранным поддержкам: перестроить с ними)"));
    pbl->addWidget(sizeReset);
    connect(sizeReset, &QPushButton::clicked, this, [this] {
      const std::string id = supSize_->currentData().toString().toStdString();
      for (const rs::SupportSize& e : supportCatDefault_.sizes) {
        if (e.id != id) continue;
        for (rs::SupportSize& z : supportCat_.sizes)
          if (z.id == id) z = e;
        QSettings st = appSettings();
        storeSizeOverrides(st, e, supportCatDefault_);
        st.remove(QString("supports/size/%1/name").arg(QString::fromStdString(id)));
        supSize_->setItemText(supSize_->currentIndex(), QString::fromStdString(e.name));
        if (!view_->selectedSupports().empty()) applySizeToPicked(e);
      }
      refreshSizeEditor();
    });
  }
  pbody->setVisible(supParams_->isChecked());
  connect(supParams_, &QGroupBox::toggled, pbody, [pbody](bool on) {
    pbody->setVisible(on);
    appSettings().setValue("supports/paramsOpen", on);
  });
  f->addWidget(supParams_);
  auto* pickRow = new QHBoxLayout;
  supResize_ = new QPushButton(u8("Сменить размер"));
  supResize_->setToolTip(u8("Перестроить выделенные поддержки с размером из списка выше"));
  supDelete_ = new QPushButton(u8("Удалить"));
  supDelete_->setToolTip(u8("Удалить выделенные поддержки (Delete)"));
  pickRow->addWidget(supResize_, 1);
  pickRow->addWidget(supDelete_, 1);
  f->addLayout(pickRow);
  supPicked_ = new QLabel;
  supPicked_->setObjectName("muted");
  f->addWidget(supPicked_);

  // braces between the columns, a raft under them
  f->addSpacing(2);
  {
    const QSettings st = appSettings();
    auto* br = new QHBoxLayout;
    br->addWidget(new QLabel(u8("Шаг распорок")));
    supBraceStep_ = dspin(2, 30, 1, 1, u8(" мм"));
    supBraceStep_->setValue(st.value("supports/braceStep", 6.0).toDouble());
    supBraceStep_->setToolTip(u8("Расстояние по высоте между уровнями распорок"));
    supBraceCross_ = new QCheckBox(u8("Крест"));
    supBraceCross_->setChecked(st.value("supports/braceCross", true).toBool());
    supBraceCross_->setToolTip(u8("Диагонали между уровнями вместо перекладины на каждом"));
    br->addWidget(supBraceStep_, 1);
    f->addLayout(br);
    f->addWidget(supBraceCross_);  // on its own line: next to the field it would be wider than the panel
    auto* br2 = new QHBoxLayout;
    auto* braceOn = new QPushButton(u8("Поставить распорки"));
    auto* braceOff = new QPushButton(u8("Убрать"));
    tips_.push_back({braceOn, "support.braces"});
    tips_.push_back({braceOff, "support.bracesOff"});
    br2->addWidget(braceOn, 2);
    br2->addWidget(braceOff, 1);
    f->addLayout(br2);
    connect(braceOn, &QPushButton::clicked, this, [this] { bracesCommand(true); });
    connect(braceOff, &QPushButton::clicked, this, [this] { bracesCommand(false); });
    auto* rf = new QHBoxLayout;
    rf->addWidget(new QLabel(u8("Подложка")));
    supRaftT_ = dspin(0.3, 5, 0.1, 1, u8(" мм"));
    supRaftT_->setValue(st.value("supports/raftThickness", 1.0).toDouble());
    supRaftT_->setToolTip(u8("Толщина подложки. Модель должна стоять выше неё (пункт «Поднять на»)"));
    supRaftM_ = dspin(0, 20, 0.5, 1, u8(" мм"));
    supRaftM_->setValue(st.value("supports/raftMargin", 3.0).toDouble());
    supRaftM_->setToolTip(u8("Сколько подложка выступает за основания поддержек и за контур модели"));
    rf->addWidget(supRaftT_, 1);
    rf->addWidget(supRaftM_, 1);
    f->addLayout(rf);
    auto* rf2 = new QHBoxLayout;
    auto* raftOn = new QPushButton(u8("Сделать подложку"));
    auto* raftOff = new QPushButton(u8("Убрать"));
    tips_.push_back({raftOn, "support.raft"});
    tips_.push_back({raftOff, "support.raftOff"});
    rf2->addWidget(raftOn, 2);
    rf2->addWidget(raftOff, 1);
    f->addLayout(rf2);
    connect(raftOn, &QPushButton::clicked, this, [this] { raftCommand(true); });
    connect(raftOff, &QPushButton::clicked, this, [this] { raftCommand(false); });
  }

  supRun_ = new QPushButton(u8("Авто-поддержки"));
  supRun_->setObjectName("primary");
  supRun_->setMinimumHeight(34);
  auto* clear = new QPushButton(u8("Удалить поддержки"));
  clear->setObjectName("danger");
  tips_.push_back({supRun_, "support.auto"});
  tips_.push_back({clear, "support.clear"});
  f->addSpacing(4);
  f->addWidget(autoBox);
  auto* oleg = new QPushButton(u8("Олежка"));
  oleg->setMinimumHeight(34);
  auto* runRow = new QHBoxLayout;
  runRow->addWidget(supRun_, 1);
  runRow->addWidget(oleg);
  f->addLayout(runRow);
  f->addWidget(clear);
  tips_.push_back({oleg, "support.oleg"});
  connect(oleg, &QPushButton::clicked, this, [this] { runCommand("support.oleg"); });
  supInfo_ = new QLabel;
  supInfo_->setObjectName("muted");
  supInfo_->setWordWrap(true);
  supInfo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  f->addSpacing(4);
  f->addWidget(supInfo_);
  f->addStretch(1);
  auto* scroll = new QScrollArea;  // the page is taller than a small window: it scrolls instead of stretching the window
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // the body is always as wide as the panel shows, whatever its texts would like (another language, a larger
  // font): its rows give way instead of going out of sight on the right
  f->setSizeConstraint(QLayout::SetNoConstraint);
  body->setMinimumWidth(1);
  scroll->setWidget(body);
  v->addWidget(scroll, 1);

  connect(supPreset_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
    appSettings().setValue("supports/preset", supPreset_->currentData());
    supportPresetChanged();
  });
  connect(supRun_, &QPushButton::clicked, this, [this] { runCommand("support.auto"); });
  connect(clear, &QPushButton::clicked, this, [this] { runCommand("support.clear"); });
  connect(&scene_, &Scene::changed, this, &MainWindow::refreshSupportInfo);
  connect(&scene_, &Scene::selectionChanged, this, &MainWindow::refreshSupportInfo);
  connect(view_, &Viewport::supportAddRequested, this, &MainWindow::addManualSupport);
  connect(view_, &Viewport::supportFootRequested, this, &MainWindow::placeFoot);
  connect(view_, &Viewport::supportFootGhostRequested, this, &MainWindow::footGhost);
  connect(view_, &Viewport::supportPendingCancelled, this, &MainWindow::cancelRow);
  connect(view_, &Viewport::supportBaseRequested, this, &MainWindow::moveSupportBase);
  connect(view_, &Viewport::supportAltClicked, this, &MainWindow::altOnSupport);
  connect(view_, &Viewport::supportGhostRequested, this, &MainWindow::ghostSupport);
  connect(view_, &Viewport::supportMoveRequested, this, &MainWindow::moveSupport);
  connect(view_, &Viewport::supportPreviewRequested, this, &MainWindow::previewSupport);
  connect(view_, &Viewport::supportTipRequested, this, &MainWindow::moveSupportTip);
  connect(view_, &Viewport::supportDeleteRequested, this, &MainWindow::deletePickedSupports);
  connect(supResize_, &QPushButton::clicked, this, &MainWindow::resizePickedSupports);
  connect(supDelete_, &QPushButton::clicked, this, &MainWindow::deletePickedSupports);
  auto pickedChanged = [this] {
    const int n = static_cast<int>(view_->selectedSupports().size());
    supResize_->setEnabled(n > 0);
    supDelete_->setEnabled(n > 0);
    supPicked_->setText(n > 0 ? u8("Выделено поддержек: %1").arg(n) : QString());
    supPicked_->setVisible(n > 0);  // no empty line while nothing is picked
  };
  connect(view_, &Viewport::supportSelectionChanged, this, pickedChanged);
  pickedChanged();
  // another size chosen while supports are picked: they take it at once, no button needed
  connect(supSize_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::resizePickedSupports);
  connect(supSize_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::refreshSizeEditor);
  connect(view_, &Viewport::supportSelectionChanged, this, &MainWindow::refreshSizeEditor);
  refreshSizeEditor();
  const int saved = supPreset_->findData(appSettings().value("supports/preset").toString());
  {
    const QSignalBlocker block(supPreset_);
    supPreset_->setCurrentIndex(std::max(0, saved));
  }
  supportPresetChanged();
  return page;
}

void MainWindow::supportPresetChanged() {
  const rs::AutoSupportPreset* p = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!p) return;
  supIslands_->setChecked(p->islands);
  supOverhangs_->setChecked(p->overhangs);
  supStab_->setChecked(p->stabilization);
  supGround_->setChecked(p->onlyOnGround);
  supLift_->setChecked(p->autolift);
  supLiftH_->setValue(p->liftHeight);
  rs::AutoSupportPreset q = *p;
  for (const PresetField& fld : presetFields())
    for (const auto& [key, box] : presetBoxes_)
      if (key == fld.key) {
        const QSignalBlocker block(box);
        box->setValue(fld.value(q));
      }
  refreshSupportInfo();
}

std::vector<int> MainWindow::supportTargets() const {
  std::vector<int> rows;
  for (int i = 0; i < scene_.count(); ++i)
    if (scene_.at(i).visible && scene_.at(i).selected) rows.push_back(i);
  if (rows.empty())
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) rows.push_back(i);
  return rows;
}

void MainWindow::refreshSupportInfo() {
  if (!supInfo_) return;
  rs::SupportReport sum;
  int models = 0;
  const std::vector<int> rows = supportTargets();
  for (int i : rows)
    if (const SupportSet* s = scene_.at(i).supports.get()) {
      ++models;
      for (size_t k = 0; k < rs::kSupportKinds; ++k) {
        sum.made[k] += s->report.made[k];
        sum.cancelled[k] += s->report.cancelled[k];
      }
      sum.pillars += s->report.pillars;
      sum.tilted += s->report.tilted;
      sum.onModel += s->report.onModel;
    }
  // a label that wraps lines reports too small a height to the layout, which then squeezes it: say how high it is
  auto fit = [this] { supInfo_->setMinimumHeight(supInfo_->heightForWidth(222)); };
  if (models == 0) {
    supInfo_->setText(rows.empty() ? u8("Нет моделей")
                                   : u8("У моделей нет поддержек. «Авто-поддержки» ставит их на выбранные модели, "
                                        "а если ничего не выбрано, то на все."));
    fit();
    return;
  }
  int cancelled = 0;
  for (int c : sum.cancelled) cancelled += c;
  auto made = [&](rs::SupportKind k) { return sum.made[static_cast<size_t>(k)]; };
  QString t = u8("Поддержек: %1 (моделей: %2)\nострова %3 · нависания %4 · стабилизация %5 · ручные %6\n"
                 "столбы %7 · с наклоном %8 · на модели %9")
                  .arg(sum.total())
                  .arg(models)
                  .arg(made(rs::SupportKind::Island))
                  .arg(made(rs::SupportKind::Overhang))
                  .arg(made(rs::SupportKind::Stabilization))
                  .arg(made(rs::SupportKind::Manual))
                  .arg(sum.pillars)
                  .arg(sum.tilted)
                  .arg(sum.onModel);
  if (cancelled) t += u8("\nне поставлено (некуда опереть): %1").arg(cancelled);
  supInfo_->setText(t);
  fit();
}

// The auto-support job applies its results by row: what renumbers the rows waits for it.
bool MainWindow::supportBusy() {
  if (!supportJob_) return false;
  statusBar()->showMessage(u8("Дождитесь окончания текущей операции"), 4000);
  return true;
}

void MainWindow::runAutoSupports() {
  if (supportJob_) {
    statusBar()->showMessage(u8("Поддержки уже считаются"), 3000);
    return;
  }
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    statusBar()->showMessage(u8("Нет моделей"), 4000);
    return;
  }
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!base) return;
  auto job = std::make_shared<SupportJob>();
  job->preset = *base;
  job->preset.islands = supIslands_->isChecked();
  job->preset.overhangs = supOverhangs_->isChecked();
  job->preset.stabilization = supStab_->isChecked();
  job->preset.onlyOnGround = supGround_->isChecked();
  job->preset.autolift = supLift_->isChecked();
  job->preset.liftHeight = supLiftH_->value();
  job->cat = supportCat_;
  job->layerHeight = std::max(0.02, state_.print.layerHeight);

  // one undo step takes back the lift and the supports
  scene_.pushUndo();
  for (int i : rows) {
    ModelItem& m = scene_.at(i);
    if (job->preset.autolift && std::fabs(m.lift - job->preset.liftHeight) > 1e-9) {
      m.lift = job->preset.liftHeight;
      scene_.touch(i);
    }
    auto set = std::make_shared<SupportSet>();
    set->rotationDeg = m.pl.rotationDeg;
    set->scale = m.pl.scale;
    set->lift = m.lift;
    set->x = m.pl.position.x;
    set->y = m.pl.position.y;
    job->tasks.push_back({i, m.base, placedCopy(m), set});
  }
  SupportJob* j = job.get();
  job->ctl.progress = [j](int done, int total) {
    j->layer = done;
    j->layers = total;
  };
  job->timer.start();
  job->fut = std::async(std::launch::async, [j] {
    for (size_t k = 0; k < j->tasks.size() && !j->ctl.cancel; ++k) {
      j->model = static_cast<int>(k);
      j->layer = 0;
      j->layers = 0;
      SupportJob::Task& t = j->tasks[k];
      t.set->supports = rs::autoSupport(t.world, j->preset, j->cat, j->layerHeight, &t.set->report, &j->ctl);
      t.set->mesh = std::make_shared<rs::Mesh>(rs::supportMesh(t.set->supports));
    }
  });
  supportJob_ = job;
  supRun_->setEnabled(false);
  connect(&job->tick, &QTimer::timeout, this, &MainWindow::supportTick);
  job->tick.start(100);
  supportTick();
}

void MainWindow::supportTick() {
  const std::shared_ptr<SupportJob> job = supportJob_;
  if (!job) return;
  if (job->fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    const int n = static_cast<int>(job->tasks.size()), k = job->model + 1, layers = job->layers;
    QString text = u8("Поддержки: модель %1 из %2").arg(k).arg(n);
    if (layers > 0) text += u8(" · слой %1 из %2").arg(job->layer.load()).arg(layers);
    showProgress(text, (k - 1) * 100 + (layers > 0 ? job->layer * 100 / layers : 0), n * 100,
                 [job] { job->ctl.cancel = true; });
    return;
  }
  job->tick.stop();
  job->fut.get();
  supportJob_.reset();
  hideProgress();
  supRun_->setEnabled(true);
  if (job->ctl.cancel) {
    statusBar()->showMessage(u8("Поддержки: отменено"), 4000);
    jobEnded(false);
    return;
  }
  int total = 0, cancelled = 0, models = 0;
  for (SupportJob::Task& t : job->tasks) {
    // the model may have been removed, turned or rescaled meanwhile: then its supports are dropped (rows do not shift:
    // see supportBusy)
    if (t.row >= scene_.count()) continue;
    const ModelItem& m = scene_.at(t.row);
    const SupportSet& s = *t.set;
    if (m.base != t.base || m.pl.rotationDeg.x != s.rotationDeg.x || m.pl.rotationDeg.y != s.rotationDeg.y ||
        m.pl.rotationDeg.z != s.rotationDeg.z || m.pl.scale.x != s.scale.x || m.pl.scale.y != s.scale.y ||
        m.pl.scale.z != s.scale.z || m.lift != s.lift)
      continue;
    total += s.report.total();
    for (int c : s.report.cancelled) cancelled += c;
    ++models;
    scene_.setSupports(t.row, t.set);
  }
  QString line = u8("Поддержки: %1 на моделях: %2").arg(total).arg(models);
  if (cancelled) line += u8(", не поставлено %1").arg(cancelled);
  line += u8(" · %1 с").arg(job->timer.elapsed() / 1000.0, 0, 'f', 1);
  showToast({line}, total > 0);
  statusBar()->showMessage(line, 6000);
  jobEnded(total > 0);
}

bool MainWindow::makeSupport(int i, const rs::Vec3& point, const rs::Vec3& normal, const rs::SupportSize& size,
                             rs::SupportKind kind, rs::Support& out, bool quiet, std::vector<size_t> leaveOut) {
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!base) return false;
  rs::AutoSupportPreset preset = *base;
  preset.onlyOnGround = supGround_->isChecked();
  rs::SupportPoint pt;
  pt.p = point;
  pt.n = normal;
  pt.kind = kind;
  pt.size = size;
  // the other supports of the model are in the way like the model itself: a new column goes round them, and its tip
  // may rest on one of them
  if (supportTarget(i, true, std::move(leaveOut), true)->build(pt, preset, out)) return true;
  if (!quiet) statusBar()->showMessage(u8("Сюда поддержку не поставить: до платформы не дойти, а опереть на модель нельзя"), 5000);
  return false;
}

const rs::SupportBuilder* MainWindow::supportTarget(int i, bool withSupports, std::vector<size_t> leaveOut, bool wait) {
  const ModelItem& it = scene_.at(i);
  std::sort(leaveOut.begin(), leaveOut.end());
  const SupportTarget& k = supTarget_;
  if (!k.builder.valid() || k.model != i || k.base != it.base || std::memcmp(&k.pl, &it.pl, sizeof(rs::Placement)) != 0 ||
      k.set != it.supports || k.withSupports != withSupports || k.leaveOut != leaveOut) {
    std::vector<rs::Support> list;  // the supports in the way; their mesh is made in the background below
    if (withSupports) {
      const std::vector<rs::Support> all = scene_.supportsWorld(i);
      for (size_t s = 0; s < all.size(); ++s)
        if (!std::binary_search(leaveOut.begin(), leaveOut.end(), s)) list.push_back(all[s]);
    }
    // a builder still being made is kept until it is done: letting it go would wait for it here
    if (k.builder.valid() && k.builder.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      supTargetsLeft_.push_back(k.builder);
    supTargetsLeft_.erase(std::remove_if(supTargetsLeft_.begin(), supTargetsLeft_.end(),
                                         [](const auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }),
                          supTargetsLeft_.end());
    // the model placed as Scene::recompute places it (the same numbers as its `world`), with the other supports
    // the model's own builder (its big lookup grid) is made only when the model or its placement changed; the supports
    // in the way get a small grid of their own on top of it, which is all a new support asks for
    const SupportTarget& m = supModel_;
    if (!m.builder.valid() || m.model != i || m.base != it.base || std::memcmp(&m.pl, &it.pl, sizeof(rs::Placement)) != 0) {
      if (m.builder.valid() && m.builder.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        supTargetsLeft_.push_back(m.builder);  // dropping it unfinished would wait for it here
      auto model = [base = it.base, pl = it.pl] {  // placed as Scene::recompute places it (the numbers of its world)
        return std::make_shared<const rs::SupportBuilder>(base->placed(pl));
      };
      supModel_ = {i, it.base, it.pl, nullptr, false, {}, std::async(std::launch::async, std::move(model)).share()};
    }
    auto make = [model = supModel_.builder, list = std::move(list)] {
      const std::shared_ptr<const rs::SupportBuilder> b = model.get();
      return list.empty() ? b : std::make_shared<const rs::SupportBuilder>(b->withObstacles(rs::supportMesh(list)));
    };
    supTarget_ = {i, it.base, it.pl, it.supports, withSupports, std::move(leaveOut),
                  std::async(std::launch::async, std::move(make)).share()};
  }
  return wait ? supTarget_.builder.get().get() : nullptr;
}

void MainWindow::prepareSupportTarget() {
  if (!modes_ || modes_->currentIndex() != kModeSupports) return;
  const int i = scene_.selected() >= 0 ? scene_.selected() : (scene_.count() > 0 ? 0 : -1);
  if (i < 0 || !scene_.at(i).visible) return;
  supportTarget(i, true, {}, false);
}

// The direction a support's tip comes from: from the contact point towards its joint (outwards from the model).
static rs::Vec3 tipNormal(const rs::Support& s) {
  const rs::Vec3 d = s.tipJoin - s.tip;
  const double l = rs::length(d);
  return l > 1e-9 ? d * (1.0 / l) : rs::Vec3{0, 0, -1};
}

void MainWindow::moveSupport(int i, int k, const QVector3D& point, const QVector3D& normal) {
  if (i < 0 || i >= scene_.count()) return;
  std::vector<rs::Support> list = scene_.supportsWorld(i);
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  if (normal.z() > 0.2f) {
    statusBar()->showMessage(u8("Поддержку ставят на поверхность, обращённую вниз или вбок"), 4000);
    return;
  }
  // only the tip goes: the foot stays where it stands (Alt+V puts it under the tip again, round the model)
  list[static_cast<size_t>(k)] = rs::moveSupportTip(list[static_cast<size_t>(k)], {point.x(), point.y(), point.z()},
                                                    {normal.x(), normal.y(), normal.z()});
  scene_.setSupportList(i, list);  // the same place in the list: the support stays picked
  statusBar()->showMessage(u8("Кончик перенесён, основание на месте (Alt+V — поставить основание под кончик)"), 4000);
}

// A brace has no tie to its columns, only its two ends: a brace with an end that sat on the column of a support that
// moved (`moved`: its place in `list` and how it was) and is not on that column now would hang in the air. Such braces
// go from `list`; how many.
static int dropLooseBraces(std::vector<rs::Support>& list, const std::vector<std::pair<size_t, rs::Support>>& moved) {
  using rs::onColumn;
  std::vector<char> loose(list.size(), 0);
  for (const auto& [k, before] : moved)
    for (size_t b = 0; b < list.size(); ++b)
      if (list[b].brace)
        for (const rs::Vec3& end : {list[b].tip, list[b].base})
          if (onColumn(end, before) && !onColumn(end, list[k])) loose[b] = 1;
  int dropped = 0;
  for (size_t k = list.size(); k-- > 0;)
    if (loose[k]) {
      list.erase(list.begin() + static_cast<std::ptrdiff_t>(k));
      ++dropped;
    }
  return dropped;
}

// The picked supports of each model, as places in its list: (model, places), in the order of the models.
static std::vector<std::pair<int, std::vector<size_t>>> pickedByModel(const std::vector<std::pair<int, int>>& picked) {
  std::vector<std::pair<int, std::vector<size_t>>> out;
  for (const auto& [m, k] : picked) {
    if (out.empty() || out.back().first != m) out.push_back({m, {}});
    out.back().second.push_back(static_cast<size_t>(k));
  }
  return out;
}

// Alt+click on the plate right after an Alt+click on the model: the support that click put stands there. Its tip
// stays; the column rises from the new foot and turns to the tip at a knee above it.
// The support of the first Alt click with the second click at `at`: its foot there on the plate, or (`onSupport`)
// a slanted part from the end of its tip into the column of the support clicked, with no foot of its own.
// The point on the axis of a column (of any support but `skip`) nearest to `p`, no further out than its radius plus
// `slack`, and in `dir` the way that column runs up there, `fillet` long or as far as it goes down (past the end of a
// leaning part a fillet along it would stick out). False when none is that near.
bool MainWindow::columnAxis(const rs::Vec3& p, double slack, std::pair<int, int> skip, double fillet, rs::Vec3& at,
                            rs::Vec3* dir) const {
  double best = 1e300;
  for (int mi = 0; mi < scene_.count(); ++mi) {
    const std::vector<rs::Support> list = scene_.supportsWorld(mi);
    for (size_t k = 0; k < list.size(); ++k) {
      const rs::Support& o = list[k];
      if (o.brace || std::make_pair(mi, static_cast<int>(k)) == skip) continue;
      for (const auto& [a, b] : {std::make_pair(o.tipJoin, o.knee), std::make_pair(o.knee, o.base)}) {
        const rs::Vec3 ab = b - a, q = rs::nearestOnSegment(p, a, b);
        const double l2 = rs::dot(ab, ab), d = rs::length(p - q);
        if (d < best && d < o.size.columnD / 2 + slack) {
          best = d;
          at = q;
          if (dir && l2 > 0) {
            const rs::Vec3 up = ab.z >= 0 ? ab * (1.0 / std::sqrt(l2)) : ab * (-1.0 / std::sqrt(l2));
            const rs::Vec3 lower = a.z <= b.z ? a : b;
            *dir = up * std::min(fillet, rs::length(q - lower));
          }
        }
      }
    }
  }
  return best < 1e300;
}

bool MainWindow::footed(const QVector3D& at, bool onSupport, rs::Support& out) const {
  if (rowModel_ < 0 || rowModel_ >= scene_.count()) return false;
  const bool thin = QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier;  // as held now
  out = rowPending_[thin];
  out.onModel = false;
  out.footDir = {0, 0, 1};
  // a click is on the surface of a column: the point on its axis
  auto axis = [&](const QVector3D& c, rs::Vec3* dir) {
    rs::Vec3 got{c.x(), c.y(), c.z()};
    columnAxis(got, 0.5, {-1, -1}, 2.5 * out.size.columnD / 2, got, dir);
    return got;
  };
  if (onSupport && rowOnSupport_) {  // from a support to a support: a brace between their axes, as Alt+B makes
    out = {};
    out.kind = rs::SupportKind::Reinforcement;
    out.size = rowPending_[thin].size;
    // thin (Ctrl): as thick as the column of a mini support
    out.size.columnD = thin ? rowPending_[1].size.columnD : rs::BraceOptions{}.diameter;
    out.brace = out.onModel = true;
    out.tip = out.tipJoin = out.knee = axis(rowFrom_, nullptr);
    out.base = axis(at, nullptr);
    return rs::length(out.base - out.tip) > out.size.columnD;
  }
  if (onSupport) {
    out.joined = true;
    out.knee = out.tipJoin;
    out.base = axis(at, &out.footDir);
    return true;
  }
  out.joined = false;
  out.base = {at.x(), at.y(), 0};
  out = rs::moveSupportTip(out, out.tip, tipNormal(out));  // the tip as it was, the knee over the new foot
  return true;
}

void MainWindow::endRow() {
  rowModel_ = -1;
  view_->setSupportPending(false);
}

// Right click, Esc or Alt let go between the two clicks: the support waiting is not put.
void MainWindow::cancelRow() {
  if (rowModel_ < 0) return;
  endRow();
  view_->setSupportPreview({});
  statusBar()->showMessage(u8("Установка поддержки отменена"), 3000);
}

void MainWindow::footGhost(const QVector3D& at, bool onSupport) {
  rs::Support s;
  if (!footed(at, onSupport, s)) {
    view_->setSupportPreview({});
    return;
  }
  view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments), true);
}

void MainWindow::placeFoot(const QVector3D& at, bool onSupport) {
  rs::Support s;
  if (!footed(at, onSupport, s)) {
    endRow();
    statusBar()->showMessage(u8("Alt+клик по модели ставит кончик, второй Alt+клик — основание на столе или слияние с поддержкой"), 5000);
    return;
  }
  scene_.addSupport(rowModel_, s);
  endRow();  // the pair of clicks is used up
  view_->setSupportPreview({});
  statusBar()->showMessage(s.brace ? u8("Распорка поставлена") : onSupport ? u8("Поддержка слита с другой")
                                                                      : u8("Поддержка поставлена с основанием в точке клика"),
                           3000);
}

// Alt+V: the picked supports made straight, the column straight down under the tip (on the model, if it is there).
void MainWindow::realignPickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (picked.empty()) {
    statusBar()->showMessage(u8("Выберите поддержки: Alt+V ставит их основания ровно под кончики"), 4000);
    return;
  }
  int done = 0, bracesDropped = 0;
  scene_.beginBatch();  // one undo step for all of them
  for (const auto& [model, places] : pickedByModel(picked)) {
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<char> moving(list.size(), 0);
    for (size_t k : places)
      if (k < list.size()) moving[k] = 1;
    // what is in the way: the model and the supports that stay (one lookup grid for all of them)
    const rs::SupportBuilder* target = supportTarget(model, true, std::vector<size_t>(places.begin(), places.end()), true);
    std::vector<std::pair<size_t, rs::Support>> moved;
    for (size_t k = 0; k < list.size(); ++k) {
      if (!moving[k] || list[k].brace) continue;
      moved.push_back({k, list[k]});
      list[k] = target->straighten(list[k]);
      ++done;
    }
    bracesDropped += dropLooseBraces(list, moved);
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  if (bracesDropped > 0) view_->clearSupportSelection();  // the places in the lists moved up: the picks would be others
  QString msg = u8("Основания под кончиками: поддержек %1").arg(done);
  if (bracesDropped > 0) msg += u8(", убрано повисших распорок %1").arg(bracesDropped);
  statusBar()->showMessage(msg, 5000);
}

// Alt+N: the picked supports of a model joined into one: their slanted parts meet above the middle of them and one
// trunk goes down from there to one foot.
void MainWindow::mergePickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  int merged = 0, bracesDropped = 0;
  QString refused;
  scene_.beginBatch();  // one undo step for all of them
  for (const auto& [model, places] : pickedByModel(picked)) {
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<rs::Support> group;
    std::vector<size_t> where;
    for (size_t k : places)
      if (k < list.size() && !list[k].brace) {
        group.push_back(list[k]);
        where.push_back(k);
      }
    if (group.size() < 2) continue;
    // only the model is in the way (the supports joined are what is built)
    std::string why;
    if (!supportTarget(model, false, {}, true)->merge(group, why)) {
      // the reasons of the core, in the words of the program
      refused = why.find("too far") != std::string::npos ? u8("поддержки слишком далеко друг от друга или слишком низко")
                : why.find("under the place") != std::string::npos ? u8("под местом схода модель")
                : why.find("slanted") != std::string::npos ? u8("наклонная часть прошла бы сквозь модель")
                                                           : QString::fromStdString(why);
      continue;
    }
    std::vector<std::pair<size_t, rs::Support>> moved;
    for (size_t g = 0; g < where.size(); ++g) {
      moved.push_back({where[g], list[where[g]]});
      list[where[g]] = group[g];
    }
    bracesDropped += dropLooseBraces(list, moved);
    merged += static_cast<int>(group.size());
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  if (bracesDropped > 0) view_->clearSupportSelection();  // the places in the lists moved up: the picks would be others
  if (merged == 0) {
    statusBar()->showMessage(refused.isEmpty() ? u8("Выберите две поддержки или больше на одной модели: Alt+N сводит их на одно основание")
                                               : u8("Не объединено: ") + refused,
                             6000);
    return;
  }
  QString msg = u8("Объединено поддержек: %1").arg(merged);
  if (bracesDropped > 0) msg += u8(", убрано повисших распорок %1").arg(bracesDropped);
  if (!refused.isEmpty()) msg += u8(" · не все: ") + refused;
  statusBar()->showMessage(msg, 6000);
}

// While a picked support is dragged: the support that would stand at the cursor, or nothing where it cannot.
void MainWindow::previewSupport(int i, int k, const QVector3D& point, const QVector3D& normal) {
  const std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size()) || normal.z() > 0.2f) {
    view_->setSupportPreview({});
    return;
  }
  const rs::Support s = rs::moveSupportTip(list[static_cast<size_t>(k)], {point.x(), point.y(), point.z()},
                                           {normal.x(), normal.y(), normal.z()});
  view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
}

// A point of a support dragged by its gizmo to `pos` (world). The tip (0) lands on the nearest surface a support may
// touch, and the support is built again for it; the other points (the end of the tip cone, the knee, the foot on the
// model) move freely and the support follows them.
void MainWindow::moveSupportTip(int i, int k, int point, const QVector3D& pos, int handle, bool commit) {
  (void)handle;
  std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  if (point != 0) {
    rs::Support s = list[static_cast<size_t>(k)];
    rs::Vec3 p{pos.x(), pos.y(), pos.z()};
    if (!s.onModel && point != 3) p.z = std::max(p.z, s.size.baseH + 0.3);  // not into the plate
    if (s.joined) {  // one slanted part from the end of the tip into another column: the joint slides along columns
      if (point == 1) s.tipJoin = s.knee = p;
      else if (!columnAxis(p, 1e9, {i, k}, 2.5 * s.size.columnD / 2, s.base, &s.footDir)) return;
    } else {
      if (point == 1) s.tipJoin = p;
      else if (point == 2) s.knee = p;
      else if (s.onModel) s.base = p;
      else s.knee = {p.x, p.y, s.knee.z};  // the foot of a column on the plate is under the knee: they go together
      if (!s.onModel) s.base = {s.knee.x, s.knee.y, 0};  // the foot of a column on the plate is under the knee
    }
    if (rs::length(s.tipJoin - s.tip) < 0.3) {
      view_->setSupportPreview({});
      return;
    }
    if (!commit) {
      view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
      return;
    }
    list[static_cast<size_t>(k)] = s;
    scene_.setSupportList(i, list);
    statusBar()->showMessage(u8("Точка опоры перенесена"), 3000);
    return;
  }
  rs::Vec3 hit, n;
  if (!rs::nearestSurface(scene_.at(i).world(), {pos.x(), pos.y(), pos.z()}, 8.0, 0.2, hit, n)) {
    view_->setSupportPreview({});
    if (commit) statusBar()->showMessage(u8("Здесь нет поверхности, на которую можно опереть поддержку"), 4000);
    return;
  }
  const QVector3D h(static_cast<float>(hit.x), static_cast<float>(hit.y), static_cast<float>(hit.z));
  const QVector3D nn(static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z));
  if (commit) moveSupport(i, k, h, nn);
  else previewSupport(i, k, h, nn);
}

// Alt+drag of a support: the tip stays, the foot goes to the plate at `at` (the knee over it), or the support joins
// the one under the cursor. Braces left without their column go.
void MainWindow::moveSupportBase(int i, int k, const QVector3D& from, const QVector3D& at, bool onSupport, bool commit) {
  std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  const rs::Support old = list[static_cast<size_t>(k)];
  rs::Support s = old;
  if (s.brace) {  // the end grabbed slides along a column (its own or another), the other one stays
    rs::Vec3 p;
    if (!onSupport || !columnAxis({at.x(), at.y(), at.z()}, 0.5, {i, k}, 0, p, nullptr)) {
      view_->setSupportPreview({});
      return;
    }
    p.z = std::max(p.z, s.size.baseH + s.size.coneH);  // not into the base cone
    const rs::Vec3 f{from.x(), from.y(), from.z()};
    if (rs::length(f - s.tip) <= rs::length(f - s.base)) s.tip = s.tipJoin = s.knee = p;
    else s.base = p;
    if (rs::length(s.base - s.tip) < s.size.columnD) {
      view_->setSupportPreview({});
      return;
    }
    view_->setSupportPreview(commit ? rs::Mesh() : rs::supportMesh({s}, rs::kSupportViewSegments));
    if (!commit) return;
    list[static_cast<size_t>(k)] = s;
    scene_.setSupportList(i, list);
    statusBar()->showMessage(u8("Распорка перенесена"), 3000);
    return;
  }
  s.onModel = false;
  s.footDir = {0, 0, 1};
  if (onSupport) {
    s.joined = true;
    s.knee = s.tipJoin;
    if (!columnAxis({at.x(), at.y(), at.z()}, 0.5, {i, k}, 2.5 * s.size.columnD / 2, s.base, &s.footDir)) {
      view_->setSupportPreview({});
      return;
    }
  } else {
    s.joined = false;
    s.base = {at.x(), at.y(), 0};
    s = rs::moveSupportTip(s, s.tip, tipNormal(s));  // the tip as it was, the knee over the new foot
  }
  if (!commit) {
    view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
    return;
  }
  view_->setSupportPreview({});
  list[static_cast<size_t>(k)] = s;
  const int dropped = dropLooseBraces(list, {{static_cast<size_t>(k), old}});
  scene_.setSupportList(i, list);
  QString line = onSupport ? u8("Поддержка слита с другой") : u8("Основание перенесено, кончик на месте");
  if (dropped) line += u8(", убрано повисших распорок %1").arg(dropped);
  statusBar()->showMessage(line, 4000);
}

void MainWindow::resizePickedSupports() {
  if (const rs::SupportSize* size = supportCat_.size(supSize_->currentData().toString().toStdString()))
    applySizeToPicked(*size);
}

void MainWindow::applySizeToPicked(const rs::SupportSize& size) {
  applySizeEdit([&](rs::SupportSize& z) { z = size; });
}

void MainWindow::applySizeEdit(const std::function<void(rs::SupportSize&)>& edit, std::vector<std::pair<int, int>> which) {
  std::vector<std::pair<int, int>> picked = which.empty() ? view_->selectedSupports() : std::move(which);
  if (picked.empty()) return;
  std::sort(picked.begin(), picked.end());  // picked with Shift may come in any order: one pass per model
  int done = 0, failed = 0;
  scene_.beginBatch();  // one undo step for all of them
  for (size_t a = 0; a < picked.size();) {
    const int model = picked[a].first;
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    // all the picked of this model are left out of the obstacles: one builder for them (not one each), and they do
    // not stand in each other's way with their old size
    std::vector<size_t> leaveOut;
    for (size_t b = a; b < picked.size() && picked[b].first == model; ++b) leaveOut.push_back(static_cast<size_t>(picked[b].second));
    for (; a < picked.size() && picked[a].first == model; ++a) {
      const int k = picked[a].second;
      if (k >= static_cast<int>(list.size())) continue;
      const rs::Support old = list[static_cast<size_t>(k)];
      rs::SupportSize size = old.size;
      edit(size);
      rs::Support s;
      if (makeSupport(model, old.tip, tipNormal(old), size, old.kind, s, false, leaveOut)) {
        list[static_cast<size_t>(k)] = s;
        ++done;
      } else {
        ++failed;
      }
    }
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  QString msg = u8("Параметры применены: поддержек %1").arg(done);
  if (failed) msg += u8(", не перестроено %1 (остались прежними)").arg(failed);
  statusBar()->showMessage(msg, 5000);
}

void MainWindow::bracesCommand(bool on) {
  // with supports picked the bars are for them alone: the buttons work on the picked ones, if there are any
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  std::vector<int> rows;
  for (const auto& [m, k] : picked)
    if (rows.empty() || rows.back() != m) rows.push_back(m);
  if (rows.empty()) rows = supportTargets();
  if (!on) {
    const int n = scene_.removeBraces(rows, picked);
    statusBar()->showMessage(n ? u8("Распорок убрано: %1").arg(n) : u8("Распорок нет"), 4000);
    return;
  }
  rs::BraceOptions o;
  o.stepZ = supBraceStep_->value();
  o.cross = supBraceCross_->isChecked();
  QSettings s = appSettings();
  s.setValue("supports/braceStep", o.stepZ);
  s.setValue("supports/braceCross", o.cross);
  const int n = scene_.addBraces(rows, o, picked);
  const QString line = n ? u8("Распорок: %1").arg(n)
                   : !picked.empty() ? u8("Между выбранными поддержками распорки не поставить: нужны две колонны на столе рядом, но не вплотную, и не за моделью")
                         : u8("Распорки некуда поставить: нужны две колонны на столе рядом, но не вплотную, и не за моделью");
  showToast({line}, n > 0);
  statusBar()->showMessage(line, 5000);
}

// Alt+click on a support: the second click of a pair, the support waiting stands on this one; else the first, a tip
// on it (braces: Alt+B).
void MainWindow::altOnSupport(int m, int, const QVector3D& at, const QVector3D& normal) {
  if (rowModel_ >= 0) {
    placeFoot(at, true);
  } else {
    addManualSupport(m, at, normal, QGuiApplication::keyboardModifiers() & Qt::ControlModifier, true);
    rowOnSupport_ = rowModel_ >= 0;  // the second click on a support then makes a brace
  }
}

void MainWindow::raftCommand(bool on) {
  const std::vector<int> rows = supportTargets();
  const double t = supRaftT_->value(), margin = supRaftM_->value();
  if (on) {
    QSettings s = appSettings();
    s.setValue("supports/raftThickness", t);
    s.setValue("supports/raftMargin", margin);
  }
  int done = 0;
  QString why;
  for (int i : rows) {
    QString one;
    if (scene_.setRaft(i, on, t, margin, &one)) ++done;
    else if (why.isEmpty()) why = one;
  }
  QString line = on ? u8("Подложка: моделей %1").arg(done) : u8("Подложка убрана: моделей %1").arg(done);
  if (!why.isEmpty()) line += " · " + why;
  showToast({line}, done > 0);
  statusBar()->showMessage(line, 7000);
}

void MainWindow::deletePickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (picked.empty()) return;
  view_->clearSupportSelection();
  scene_.beginBatch();
  int supports = 0, braces = 0;
  for (size_t a = 0; a < picked.size();) {
    const int model = picked[a].first;
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<char> drop(list.size(), 0);
    for (; a < picked.size() && picked[a].first == model; ++a)
      if (picked[a].second < static_cast<int>(list.size())) drop[static_cast<size_t>(picked[a].second)] = 1;
    rs::dropDependents(list, drop);  // with them: their braces and the supports joined into them
    std::vector<rs::Support> kept;
    for (size_t k = 0; k < list.size(); ++k) {
      if (!drop[k]) kept.push_back(list[k]);
      else ++(list[k].brace ? braces : supports);
    }
    scene_.setSupportList(model, kept);
  }
  scene_.endBatch();
  QString line = u8("Удалено поддержек: %1").arg(supports);
  if (braces > 0) line += u8(", убрано повисших распорок %1").arg(braces);
  statusBar()->showMessage(line, 3000);
}

// The size the fields show: that of the first picked support (true), or the chosen one of the catalog.
bool MainWindow::sizeSource(rs::SupportSize& out) const {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (!picked.empty() && picked[0].first < scene_.count()) {
    const std::vector<rs::Support> list = scene_.supportsWorld(picked[0].first);
    if (picked[0].second < static_cast<int>(list.size())) {
      out = list[static_cast<size_t>(picked[0].second)].size;
      return true;
    }
  }
  if (const rs::SupportSize* z = supportCat_.size(supSize_->currentData().toString().toStdString())) out = *z;
  return false;
}

void MainWindow::refreshSizeEditor() {
  if (sizeBoxes_.empty()) return;
  rs::SupportSize z;
  const bool picked = sizeSource(z);
  supParams_->setTitle(picked ? u8("Параметры выбранных поддержек") : u8("Параметры профиля"));
  sizeBusy_ = true;
  for (const SizeField& f : sizeFields(z))
    for (const auto& [key, box] : sizeBoxes_)
      if (key == f.key) box->setValue(*f.value);
  sizeBusy_ = false;
}

void MainWindow::sizeEdited() {
  if (sizePending_.empty()) return;
  const std::vector<std::pair<std::string, double>> pending = std::move(sizePending_);
  sizePending_.clear();
  auto edit = [&](rs::SupportSize& z) {  // only what was edited
    for (const SizeField& f : sizeFields(z))
      for (const auto& [key, value] : pending)
        if (key == f.key) *f.value = value;
  };
  if (!view_->selectedSupports().empty()) {  // the picked supports are built again; the catalog stays as it is
    applySizeEdit(edit);
    return;
  }
  const std::string id = supSize_->currentData().toString().toStdString();
  for (rs::SupportSize& z : supportCat_.sizes) {
    if (z.id != id) continue;
    edit(z);
    QSettings st = appSettings();
    storeSizeOverrides(st, z, supportCatDefault_);
  }
  // the supports of this size that already stand follow at once, nothing has to be picked
  std::vector<std::pair<int, int>> same;
  for (int m = 0; m < scene_.count(); ++m) {
    const std::vector<rs::Support> list = scene_.supportsWorld(m);
    for (size_t k = 0; k < list.size(); ++k)
      if (!list[k].brace && list[k].size.id == id) same.push_back({m, static_cast<int>(k)});
  }
  if (!same.empty()) {
    applySizeEdit(edit, same);
    return;
  }
  statusBar()->showMessage(u8("Параметры размера сохранены: новые поддержки строятся с ними"), 4000);
}

bool MainWindow::buildManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface,
                                    rs::Support& out, bool quiet) {
  if (i < 0 || i >= scene_.count()) return false;
  QVector3D n = normal;
  if (n.z() > 0.2f) {
    if (!anySurface) {
      if (!quiet) statusBar()->showMessage(u8("Поддержку ставят на поверхность, обращённую вниз или вбок (Alt — на любую)"), 4000);
      return false;
    }
    n = QVector3D(n.x(), n.y(), -0.1f).normalized();  // a surface that looks up: the tip touches it from the side
  }
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  const rs::SupportSize* size = supportCat_.size(supSize_->currentData().toString().toStdString());
  rs::SupportSize copy;
  const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
  if (anySurface && (mods & Qt::ShiftModifier) && sizeSource(copy)) {  // Alt+Shift: a copy of the picked support
    size = &copy;
  } else if (thin || supMini_->isChecked()) {  // Ctrl: the thinnest of the sizes
    size = nullptr;
    for (const rs::SupportSize& z : supportCat_.sizes)
      if (!size || z.columnD < size->columnD || (z.columnD == size->columnD && z.contactD < size->contactD)) size = &z;
  }
  if (!base || !size) return false;
  const rs::Vec3 p{point.x(), point.y(), point.z()}, pn{n.x(), n.y(), n.z()};
  if (makeSupport(i, p, pn, *size, rs::SupportKind::Manual, out, quiet || anySurface)) return true;
  if (!anySurface) return false;
  // Alt: any point takes a support. Where no column finds its way round the model, it goes straight down under
  // the tip and stands on whatever is there (the model, another support or the plate).
  rs::Support s;
  s.kind = rs::SupportKind::Manual;
  s.size = *size;
  s.base = p;
  out = supportTarget(i, true, {}, true)->straighten(rs::moveSupportTip(s, p, pn));
  return true;
}

// The grey ghost of the support under the cursor. Made on every move: Qt merges the moves that come while one is
// worked out, so a slow model only makes it come less often, and it always ends where the cursor stopped.
void MainWindow::ghostSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface) {
  const profile::Scope ghostNote("ghost");
  rs::Support s;
  if (!buildManualSupport(i, point, normal, thin, anySurface, s, true)) {
    view_->setSupportPreview({});
    return;
  }
  view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments), true);
}

void MainWindow::addManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface) {
  // Alt (Ctrl+Alt: a thin one): two clicks, the tip and then where it stands
  const bool pair = anySurface && !(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
  if (pair && rowModel_ != i) {  // the first one: the tip, the support waits for the second click
    rs::Support s;
    if (!buildManualSupport(i, point, normal, thin, true, s, false)) return;
    rowModel_ = i;
    view_->setSupportPending(true);
    rowOnSupport_ = false;
    rowFrom_ = point;
    rowPending_[thin] = s;
    if (!buildManualSupport(i, point, normal, !thin, true, rowPending_[!thin], true)) rowPending_[!thin] = s;
    rowThin_ = thin;
    view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments), true);
    statusBar()->showMessage(u8("Alt: второй клик по столу ставит основание, по поддержке сливает с ней, по модели "
                                "ставит ряд (в ту же точку — одну поддержку)"),
                             8000);
    return;
  }
  if (pair) {  // the second one on the same model: a row from the first to here (the same point: that one support)
    const QVector3D d = point - rowFrom_;
    rowThin_ = thin;  // Ctrl as held at the second click
    scene_.beginBatch();
    scene_.addSupport(i, rowPending_[thin]);
    int put = 1;
    if (d.length() >= 0.5f) {
      const int n = std::max(1, static_cast<int>(std::lround(d.length() / supRowStep_->value())));
      for (int k = 1; k < n; ++k) {
        const QVector3D p = rowFrom_ + d * (static_cast<float>(k) / n);
        rs::Vec3 hit, hn;
        rs::Support r;
        if (!rs::nearestSurface(scene_.at(i).world(), {p.x(), p.y(), p.z()}, 8.0, 1.0, hit, hn)) continue;
        if (!buildManualSupport(i, QVector3D(hit.x, hit.y, hit.z), QVector3D(hn.x, hn.y, hn.z), rowThin_, true, r, true)) continue;
        scene_.addSupport(i, r);
        ++put;
      }
      rs::Support last;
      if (buildManualSupport(i, point, normal, rowThin_, true, last, true)) {
        scene_.addSupport(i, last);
        ++put;
      }
    }
    scene_.endBatch();
    endRow();
    view_->setSupportPreview({});
    statusBar()->showMessage(put > 1 ? u8("Ряд: поставлено поддержек %1").arg(put) : u8("Поддержка поставлена"), 4000);
    return;
  }
  rs::Support s;
  if (!buildManualSupport(i, point, normal, thin, anySurface, s, false)) return;
  scene_.addSupport(i, s);
  endRow();
  statusBar()->showMessage(s.onModel ? u8("Поддержка поставлена на модель")
                                     : thin ? u8("Тонкая поддержка поставлена (%1 мм)").arg(s.tip.z, 0, 'f', 1)
                                            : u8("Поддержка поставлена (%1 мм)").arg(s.tip.z, 0, 'f', 1),
                           3000);
}

bool MainWindow::waitForSupports(int timeoutMs) {
  QElapsedTimer t;
  t.start();
  // a quick action pipeline hands over from one job to the next on the event loop: it is waited for as a whole
  while ((supportJob_ || meshJob_ || boolJob_ || quickRunning_) && t.elapsed() < timeoutMs) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    QThread::msleep(5);
  }
  return !supportJob_ && !meshJob_ && !boolJob_ && !quickRunning_;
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
    rs::RepairReport repair;
    rs::HollowReport hollow;
  };
  MeshAction action = MeshAction::Check;
  std::vector<Task> tasks;
  rs::RepairOptions repairOptions;
  rs::HollowOptions hollowOptions;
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
  auto* detect = new QPushButton(u8("Найти"));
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
  auto* basic = new QPushButton(u8("Базовый ремонт"));
  basic->setObjectName("primary");
  basic->setMinimumHeight(34);
  basic->setToolTip(u8("Закрывает дыры, разворачивает грани наружу и убирает повторяющиеся треугольники"));
  tips_.push_back({basic, "repair.basic"});
  f->addWidget(basic);
  f->addStretch(1);
  v->addWidget(body, 1);
  return page;
}

QWidget* MainWindow::buildHollowPage() {
  auto* page = new QWidget;
  auto* f = new QVBoxLayout(page);
  f->setContentsMargins(14, 6, 14, 8);
  f->setSpacing(6);
  auto* wr = new QHBoxLayout;
  wr->addWidget(new QLabel(u8("Стенка")));
  hollowWall_ = dspin(0.5, 20, 0.5, 1, u8(" мм"));
  hollowWall_->setValue(appSettings().value("hollow/wall", 2.0).toDouble());
  wr->addWidget(hollowWall_, 1);
  f->addLayout(wr);
  auto* dr = new QHBoxLayout;
  dr->addWidget(new QLabel(u8("Точность")));
  hollowDetail_ = new QComboBox;
  hollowDetail_->addItem(u8("Черновая"), 2.0);
  hollowDetail_->addItem(u8("Обычная"), 3.0);
  hollowDetail_->addItem(u8("Высокая"), 5.0);
  hollowDetail_->setCurrentIndex(1);
  hollowDetail_->setToolTip(u8("Чем выше, тем точнее внутренняя поверхность и тем дольше расчёт"));
  dr->addWidget(hollowDetail_, 1);
  f->addLayout(dr);
  auto* run = new QPushButton(u8("Сделать полость"));
  run->setObjectName("primary");
  run->setMinimumHeight(30);
  auto* remove = new QPushButton(u8("Убрать полость"));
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
  auto* hint = new QLabel(u8("Щелчок по модели ставит отверстие, Ctrl+щелчок по отверстию убирает его"));
  hint->setObjectName("muted");
  hint->setWordWrap(true);
  f->addWidget(hint);
  auto* dr = new QHBoxLayout;
  dr->addWidget(new QLabel(u8("Диаметр")));
  holeDiameter_ = dspin(0.5, 30, 0.5, 1, u8(" мм"));
  holeDiameter_->setValue(appSettings().value("hole/diameter", 3.0).toDouble());
  dr->addWidget(holeDiameter_, 1);
  f->addLayout(dr);
  auto* lr = new QHBoxLayout;
  lr->addWidget(new QLabel(u8("Глубина")));
  holeDepth_ = dspin(0.5, 100, 0.5, 1, u8(" мм"));
  holeDepth_->setValue(appSettings().value("hole/depth", 5.0).toDouble());
  holeDepth_->setToolTip(u8("В полой модели отверстие всегда проходит стенку насквозь"));
  lr->addWidget(holeDepth_, 1);
  f->addLayout(lr);
  auto* clear = new QPushButton(u8("Убрать отверстия"));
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
    statusBar()->showMessage(u8("Отверстие убрано"), 3000);
  });
  return page;
}

void MainWindow::refreshToolPanels() {
  if (panel_ == ToolPanel::None) return;
  const std::vector<int> rows = supportTargets();
  if (panel_ == ToolPanel::Hollow && hollowInfo_) {
    if (rows.empty()) {
      hollowInfo_->setText(u8("Нет моделей"));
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
      hollowInfo_->setText(hollow ? u8("Смолы: %1 мл вместо %2 мл (полых моделей: %3 из %4)")
                                        .arg(now / 1000.0, 0, 'f', 1)
                                        .arg(solid / 1000.0, 0, 'f', 1)
                                        .arg(hollow)
                                        .arg(rows.size())
                                  : u8("Модели сплошные: %1 мл смолы. Полости нужно отверстие для слива.")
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
    QString t = u8("Отверстий: %1. Они вырезаются при нарезке.").arg(holes);
    if (hollowWithout) t += u8("\nВ полой модели без отверстия останется жидкая смола.");
    holeInfo_->setText(t);
  }
  if (floatPanel_->isVisible()) floatPanel_->adjustSize();
}

void MainWindow::refreshRepairPanel() {
  if (!repairInfo_ || !modes_ || modes_->currentIndex() != kModeRepair) return;
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    repairInfo_->setText(u8("Нет моделей"));
    return;
  }
  QString html;
  std::map<const rs::Mesh*, bool> shown;
  int listed = 0, hidden = 0;
  for (int i : rows) {
    const ModelItem& m = scene_.at(i);
    if (shown[m.base.get()]) continue;  // copies have the same errors
    shown[m.base.get()] = true;
    if (listed == 6) {
      ++hidden;
      continue;
    }
    ++listed;
    html += "<p style='margin:8px 0 2px 0; color:#d8dade'>" + m.name.toHtmlEscaped() + "</p>";
    const auto found = checks_.find(m.base.get());
    if (found == checks_.end()) {
      html += "<p style='margin:0'>" + u8("Не проверена: нажмите «Найти»") + "</p>";
      continue;
    }
    const rs::MeshCheck& c = found->second.second;
    html += "<table width='100%' cellspacing='0' cellpadding='1'>";
    auto row = [&html](const QString& name, int n) {
      html += QString("<tr><td>%1</td><td align='right' style='color:%2'>%3</td></tr>")
                  .arg(name, n ? QStringLiteral("#e26a6a") : QStringLiteral("#d8dade"))
                  .arg(n);
    };
    row(u8("Лишние оболочки"), c.excessShells);
    row(u8("Дыры"), c.holes);
    row(u8("Плохие рёбра"), c.badEdges);
    row(u8("Перевёрнутые рёбра"), c.flippedEdges);
    row(u8("Повторы треугольников"), c.duplicates);
    html += "</table>";
  }
  if (hidden) html += "<p>" + u8("… и ещё %1").arg(hidden) + "</p>";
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
    statusBar()->showMessage(u8("Дождитесь окончания текущей операции"), 4000);
    return;
  }
  if (scene_.selectedCount() < 2) {
    showToast({u8("Нужно выделить не меньше двух моделей: главная — последняя выбранная")}, false);
    return;
  }
  size_t triangles = 0;
  for (int r : scene_.selection()) {
    const rs::MeshCheck c = rs::checkMesh(scene_.at(r).world());
    if (c.openEdges > 0 || c.flippedEdges > 0) {  // the result of a boolean on such a model is garbage
      showToast({u8("«%1»: модель не замкнута или с вывернутыми гранями. Сначала «Ремонт»").arg(scene_.at(r).name)}, false);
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
    showProgress(job->big ? u8("Булева операция… на больших моделях это может занять минуты") : u8("Булева операция…"), 0, 0,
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
  if (job->failed) line = u8("Не хватило памяти для булевой операции");
  else if (job->report.cancelled) line = u8("Отменено");
  else if (job->report.tooBig) line = u8("Модели слишком большие для булевой операции");
  else if (job->result.empty()) line = u8("Ничего не осталось");
  else if (!same) line = u8("Модели изменились за время расчёта: результат не применён");
  else ok = scene_.replaceByBoolean(job->rows, job->primary, job->op, std::move(job->result));
  if (ok) line = u8("Булева операция выполнена");
  showToast({line}, ok);
  statusBar()->showMessage(line, 5000);
}

void MainWindow::runMeshJob(MeshAction action, const rs::RepairOptions& options, const rs::HollowOptions* hollow) {
  if (boolJob_ || meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("Дождитесь окончания текущей операции"), 4000);
    return;
  }
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    statusBar()->showMessage(u8("Нет моделей"), 4000);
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
    }
  }
  for (int i : rows) {
    const ModelItem& m = scene_.at(i);
    const rs::Vec3 size{std::fabs(m.pl.scale.x), std::fabs(m.pl.scale.y), std::fabs(m.pl.scale.z)};
    auto same = std::find_if(job->tasks.begin(), job->tasks.end(), [&](const MeshJob::Task& t) {
      return t.base == m.base && (action != MeshAction::Hollow || rs::length(t.scale - size) < 1e-9);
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
      } else if (j->action == MeshAction::Repair) {
        t.result = std::make_shared<rs::Mesh>(rs::repairMesh(*t.base, &t.repair, j->repairOptions));
        if (t.solid) t.resultSolid = std::make_shared<rs::Mesh>(rs::repairMesh(*t.solid, nullptr, j->repairOptions));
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
    const QString what = job->action == MeshAction::Check    ? u8("Проверка")
                         : job->action == MeshAction::Repair ? u8("Ремонт")
                                                             : u8("Полость");
    if (job->action == MeshAction::Hollow)
      showProgress(u8("%1: модель %2 из %3").arg(what).arg(k).arg(n), (k - 1) * 100 + job->ctl.percent, n * 100,
                   [job] { job->ctl.cancel = true; });
    else
      showProgress(u8("%1: модель %2 из %3").arg(what).arg(k).arg(n), 0, 0, {});
    return;
  }
  job->tick.stop();
  job->fut.get();
  meshJob_.reset();
  hideProgress();
  if (job->ctl.cancel) {
    statusBar()->showMessage(u8("Отменено"), 4000);
    jobEnded(false);
    return;
  }

  if (job->action == MeshAction::Check) {
    checks_.clear();
    int problems = 0;
    for (const MeshJob::Task& t : job->tasks) {
      checks_[t.base.get()] = {t.base, t.check};
      problems += t.check.ok() && t.check.excessShells == 0 ? 0 : 1;
    }
    refreshRepairPanel();
    const QString line = problems ? u8("Модели с ошибками: %1 из %2").arg(problems).arg(job->tasks.size())
                                  : u8("Ошибок нет: моделей проверено %1").arg(job->tasks.size());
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
        else scene_.setBase(r, t.result, t.resultSolid, scene_.at(r).wall);
      }
    }
    scene_.endBatch();
  }

  QStringList lines;
  bool ok = true;
  if (job->action == MeshAction::Repair) {
    checks_.clear();
    rs::RepairReport sum;
    int bad = 0;
    for (const MeshJob::Task& t : job->tasks) {
      if (t.result) checks_[t.result.get()] = {t.result, t.repair.after};
      sum.holesFilled += t.repair.holesFilled;
      sum.facesFlipped += t.repair.facesFlipped;
      sum.shellsTurned += t.repair.shellsTurned;
      sum.duplicatesRemoved += t.repair.duplicatesRemoved;
      sum.shellsRemoved += t.repair.shellsRemoved;
      bad += t.repair.after.ok() ? 0 : 1;
    }
    QStringList done;
    if (sum.holesFilled) done << u8("дыр закрыто: %1").arg(sum.holesFilled);
    if (sum.facesFlipped + sum.shellsTurned) done << u8("граней развёрнуто: %1").arg(sum.facesFlipped + sum.shellsTurned);
    if (sum.duplicatesRemoved) done << u8("повторов убрано: %1").arg(sum.duplicatesRemoved);
    if (sum.shellsRemoved) done << u8("оболочек убрано: %1").arg(sum.shellsRemoved);
    lines << (done.isEmpty() ? u8("Ремонт: исправлять нечего") : u8("Ремонт: ") + done.join(", "));
    if (bad) {
      lines << u8("Ошибки остались у моделей: %1").arg(bad);
      ok = false;
    }
    refreshRepairPanel();
  } else {
    int made = 0, failed = 0, repaired = 0;
    double cavity = 0;
    for (const MeshJob::Task& t : job->tasks) {
      made += t.result ? 1 : 0;
      failed += t.result ? 0 : 1;
      cavity += t.hollow.cavityVolume;
      repaired += t.repair.holesFilled + t.repair.facesFlipped + t.repair.shellsTurned > 0 ? 1 : 0;
    }
    if (made) lines << u8("Полость готова: смолы меньше на %1 мл").arg(cavity / 1000.0, 0, 'f', 1);
    if (repaired) lines << u8("Перед этим починены модели: %1").arg(repaired);
    if (failed) {
      lines << u8("Стенка заняла бы всю модель, полости нет: %1").arg(failed);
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
    statusBar()->showMessage(u8("Полых моделей нет"), 4000);
    return;
  }
  scene_.beginBatch();
  for (int i : rows) scene_.setBase(i, scene_.at(i).solid);
  scene_.endBatch();
  statusBar()->showMessage(u8("Полость убрана у моделей: %1").arg(rows.size()), 4000);
}

void MainWindow::addHoleAt(int i, const QVector3D& point, const QVector3D& normal) {
  if (i < 0 || i >= scene_.count()) return;
  const ModelItem& m = scene_.at(i);
  // through the wall of a hollow model, whatever depth is set
  const double depth = m.solid ? std::max(holeDepth_->value(), m.wall + 1.0) : holeDepth_->value();
  scene_.addHole(i, {point.x(), point.y(), point.z()}, {-normal.x(), -normal.y(), -normal.z()}, holeDiameter_->value() / 2,
                 depth);
  statusBar()->showMessage(u8("Отверстие поставлено"), 3000);
}

// --- project files

bool MainWindow::saveProject(bool askPath) {
  QString path = projectPath_;
  if (askPath || path.isEmpty()) {
    const QString name = projectName_.isEmpty() ? QStringLiteral("project") : projectName_;
    path = QFileDialog::getSaveFileName(this, u8("Сохранить проект"), QDir(state_.lastDir).filePath(name + ".rsproj"),
                                        u8("Проект (*.rsproj)"));
    if (path.isEmpty()) return false;
    if (!path.endsWith(".rsproj", Qt::CaseInsensitive)) path += ".rsproj";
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
  runBusy(u8("Сохранение проекта…"), [&] { ok = scene_.saveProject(path, extra, &err); });
  if (!ok) {
    warn(u8("Не удалось сохранить проект"), err);
    return false;
  }
  projectPath_ = path;
  setProjectName(QFileInfo(path).completeBaseName());
  state_.lastDir = QFileInfo(path).absolutePath();
  dirty_ = false;
  statusBar()->showMessage(u8("Проект сохранён: %1").arg(QDir::toNativeSeparators(path)), 6000);
  return true;
}

bool MainWindow::openProject(const QString& path) {
  if (meshJob_ || supportJob_ || load_) {
    statusBar()->showMessage(u8("Дождитесь окончания текущей операции"), 4000);
    return false;
  }
  if (!skipClosePrompt_ && !confirmDiscard()) return false;
  QJsonObject extra;
  QString err;
  std::shared_ptr<Scene::ProjectData> project;
  runBusy(u8("Открытие проекта…"), [&] { project = Scene::readProject(path, &err); });
  const bool ok = project && scene_.applyProject(*project, &extra, &err);
  if (!ok) {
    warn(u8("Не удалось открыть проект"), err);
    return false;
  }
  checks_.clear();
  const std::string printer = extra["printer"].toString().toStdString();
  QString note;
  if (!printer.empty() && printer != state_.printerId) {
    if (state_.selectPrinter(printer)) state_.addToMyPrinters(printer);
    else note = u8(" · принтера проекта нет в списке, оставлен текущий");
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
  statusBar()->showMessage(u8("Проект открыт: %1").arg(QFileInfo(path).fileName()) + note, 6000);
  return true;
}

bool MainWindow::confirmDiscard() {
  int models = 0;
  for (int p = 0; p < scene_.plateCount(); ++p) models += scene_.plateModelCount(p);
  if (!dirty_ || models == 0) return true;
  QMessageBox box(this);
  box.setWindowTitle(u8("Несохранённые изменения"));
  box.setText(u8("Сохранить проект перед тем, как продолжить?"));
  auto* save = box.addButton(u8("Сохранить"), QMessageBox::AcceptRole);
  auto* drop = box.addButton(u8("Не сохранять"), QMessageBox::DestructiveRole);
  box.addButton(u8("Отмена"), QMessageBox::RejectRole);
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
  if (supportJob_) supportJob_->ctl.cancel = true;
  if (meshJob_) meshJob_->ctl.cancel = true;
  QMainWindow::closeEvent(e);
}
