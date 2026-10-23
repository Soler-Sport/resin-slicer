#include "MainWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <future>
#include <memory>
#include <thread>

#include "PrinterDialog.h"
#include "ShortcutsDialog.h"
#include "rs/mesh_io.h"

namespace {

QDoubleSpinBox* dspin(double lo, double hi, double step, int dec = 2, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  return s;
}

QString dims(const rs::Box& b) {
  const rs::Vec3 s = b.size();
  return QString("%1 × %2 × %3 мм").arg(s.x, 0, 'f', 1).arg(s.y, 0, 'f', 1).arg(s.z, 0, 'f', 1);
}

QFrame* separator(bool vertical) {
  auto* f = new QFrame;
  f->setObjectName(vertical ? "vsep" : "hsep");
  f->setFrameShape(vertical ? QFrame::VLine : QFrame::HLine);
  return f;
}

QString u8(const char* s) { return QString::fromUtf8(s); }

struct Loaded {
  QString path;
  rs::Mesh mesh;
  std::string err;
  bool ok = false;
};

Loaded decodeModel(const QString& path) {
  Loaded l;
  l.path = path;
  l.ok = rs::loadMesh(path.toStdString(), l.mesh, l.err);
  return l;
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

MainWindow::MainWindow() {
  state_.load();
  QString quickError;
  quick_.load(&quickError);
  setWindowTitle("Resin Slicer");
  resize(1440, 900);
  setAcceptDrops(true);
  buildUi();
  view_->setPrinter(state_.printer);
  connect(&scene_, &Scene::changed, this, [this] {
    refreshList();
    refreshFields();
    refreshStatus();
  });
  connect(&scene_, &Scene::selectionChanged, this, [this] {
    updatingList_ = true;
    list_->blockSignals(true);
    syncListSelection(list_, scene_);
    list_->blockSignals(false);
    updatingList_ = false;
    refreshFields();
    refreshStatus();
    updateFloatPanel();
  });
  refreshStatus();
  if (!quickError.isEmpty()) statusBar()->showMessage(quickError + u8(" — использованы значения по умолчанию"), 10000);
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
  for (const char* t : {"Подготовка", "Опоры", "Починка", "Анализ", "Нарезка"}) modes_->addTab(u8(t));
  for (int i : {1, 2, 3}) {
    modes_->setTabEnabled(i, false);
    modes_->setTabToolTip(i, u8("В планах: следующие версии"));
  }
  h->addWidget(modes_);
  h->addStretch(1);
  projectLabel_ = new QLabel;
  projectLabel_->setObjectName("muted");
  h->addWidget(projectLabel_);
  setProjectName({});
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
  h->addWidget(toolbarButton(u8("Принтер"), Ico::Printer, "printer.settings"));
  vsep();
  h->addWidget(toolbarButton(u8("Открыть"), Ico::Open, "file.open"));
  h->addWidget(toolbarButton(u8("Папка"), Ico::Folder, "file.openFolder"));
  h->addWidget(toolbarButton(u8("Экспорт"), Ico::Export, "file.export"));
  vsep();
  h->addWidget(toolbarButton(u8("Копия"), Ico::Copy, "edit.duplicate"));
  auto* prim = toolbarButton(u8("Примитив"), Ico::Cube, {});
  prim->setToolTip(u8("Добавить примитив: параллелепипед, цилиндр, конус, пирамида, сфера, тор"));
  auto* pm = new QMenu(prim);
  pm->setObjectName("primitiveMenu");
  pm->setTitle(u8("Добавить примитив"));
  for (const PrimitiveInfo& p : kPrimitives)
    connect(pm->addAction(u8(p.name)), &QAction::triggered, this, [this, k = p.kind] { addPrimitive(k); });
  prim->setMenu(pm);
  prim->setPopupMode(QToolButton::InstantPopup);
  h->addWidget(prim);
  vsep();
  h->addWidget(toolbarButton(u8("Раскладка"), Ico::Layout, "tf.arrange"));
  h->addWidget(toolbarButton(u8("К платформе"), Ico::Drop, "tf.align"));
  h->addStretch(1);
  return tb;
}

QWidget* MainWindow::buildRightPanel() {
  auto* panel = new QWidget;
  panel->setObjectName("rightPanel");
  panel->setFixedWidth(250);
  auto* v = new QVBoxLayout(panel);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(0);

  auto header = [&](Ico ic, const QString& text, QLabel** titleOut) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(14, 12, 14, 6);
    h->setSpacing(8);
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

  // file list
  v->addWidget(header(Ico::List, u8("Список файлов (0)"), &fileTitle_));
  list_ = new QListWidget;
  list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list_->viewport()->installEventFilter(this);
  emptyHint_ = new QLabel(u8("Двойной щелчок — импорт модели\nили перетащите файлы и папки в окно"), list_->viewport());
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

  // configuration
  v->addWidget(header(Ico::Gear, u8("Конфигурация"), nullptr));
  cfgCard_ = new QLabel;
  cfgCard_->setWordWrap(true);
  cfgCard_->setContentsMargins(14, 0, 14, 0);
  v->addWidget(cfgCard_);
  auto* cfgBtn = new QPushButton(u8("Параметры печати…"));
  auto* cfgRow = new QHBoxLayout;
  cfgRow->setContentsMargins(12, 8, 12, 12);
  cfgRow->addWidget(cfgBtn);
  v->addLayout(cfgRow);
  connect(cfgBtn, &QPushButton::clicked, this, [this] { modes_->setCurrentIndex(4); });
  v->addStretch(1);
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
  connect(sliceBtn_, &QPushButton::clicked, this, [this] { modes_->setCurrentIndex(4); });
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
  h->addWidget(printers_, 1);
  auto* plus = new QToolButton;
  plus->setObjectName("iconBtn");
  plus->setIcon(makeIcon(Ico::Plus, 16));
  plus->setIconSize(QSize(16, 16));
  plus->setFixedSize(26, 26);
  plus->setToolTip(u8("Параметры принтеров и каталог"));
  h->addWidget(plus);
  connect(plus, &QToolButton::clicked, this, [this] {
    PrinterDialog dlg(state_, this);
    if (dlg.exec() == QDialog::Accepted) printerChanged();
  });
  rebuildPrinterTabs();
  connect(printers_, &QTabBar::currentChanged, this, [this](int i) {
    if (i < 0 || updatingList_) return;
    const std::string id = printers_->tabData(i).toString().toStdString();
    if (id != state_.printerId) selectPrinter(id);
  });
  return bar;
}

void MainWindow::rebuildPrinterTabs() {
  const QSignalBlocker block(printers_);
  const auto& entries = state_.catalog.entries();
  // Rebuild only when the catalog changed: this runs from the tab bar's own signal when a tab is clicked.
  bool same = printers_->count() == static_cast<int>(entries.size());
  for (int i = 0; same && i < printers_->count(); ++i)
    same = printers_->tabData(i).toString() == QString::fromStdString(entries[static_cast<size_t>(i)].printer.id) &&
           printers_->tabText(i) == QString::fromStdString(entries[static_cast<size_t>(i)].printer.name);
  if (!same) {
    while (printers_->count() > 0) printers_->removeTab(0);
    for (const rs::CatalogEntry& e : entries) {
      const int i = printers_->addTab(QString::fromStdString(e.printer.name));
      printers_->setTabData(i, QString::fromStdString(e.printer.id));
    }
  }
  for (int i = 0; i < printers_->count(); ++i)
    if (printers_->tabData(i).toString().toStdString() == state_.printerId) printers_->setCurrentIndex(i);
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
  connect(centerBtn, &QPushButton::clicked, this, [this] {
    const int i = scene_.selected();
    if (i < 0) return;
    scene_.pushUndo();
    scene_.at(i).pl.position.x = scene_.at(i).pl.position.y = 0;
    scene_.touch(i);
  });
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
  cube_->setCamera(view_->yawDeg(), view_->pitchDeg());

  viewTools_ = new QWidget(view_);
  auto* vt = new QHBoxLayout(viewTools_);
  vt->setContentsMargins(0, 0, 0, 0);
  vt->setSpacing(4);
  orthoBtn_ = viewButton(Ico::Ortho, u8("Перспектива / ортогональная проекция (Shift+P / Shift+O)"), true);
  xrayBtn_ = viewButton(Ico::Xray, u8("Рентген (Alt+Z)"), true);
  auto* home = viewButton(Ico::Home, u8("Вид по умолчанию (Shift+V)"));
  auto* fit = viewButton(Ico::Fit, u8("Показать все модели (Ctrl+Пробел)"));
  for (auto* b : {orthoBtn_, xrayBtn_, home, fit}) vt->addWidget(b);
  connect(orthoBtn_, &QToolButton::clicked, this, [this](bool on) { runCommand(on ? "view.ortho" : "view.persp"); });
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
                      {"Слоёв:", &ovLayers_},     {"Экспозиция:", &ovExposure_}, {"Время печати:", &ovTime_}};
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

  view_->installEventFilter(this);
  for (QWidget* w : {static_cast<QWidget*>(floatPanel_), static_cast<QWidget*>(cube_), viewTools_, infoPanel_,
                     static_cast<QWidget*>(hudBanner_)})
    w->raise();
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
  cv->addWidget(buildToolbar());
  view_ = new Viewport(&scene_);
  cv->addWidget(view_, 1);
  cv->addWidget(buildPrinterBar());
  ph->addWidget(center, 1);
  ph->addWidget(buildRightPanel());
  stack_->addWidget(prepare);

  slicePage_ = new SlicePage(&scene_, &state_);
  stack_->addWidget(slicePage_);

  buildOverlays();

  // status bar
  sbSel_ = new QLabel;
  sbFit_ = new QLabel;
  sbVerts_ = new QLabel;
  sbTris_ = new QLabel;
  sbVolume_ = new QLabel;
  statusBar()->addWidget(sbSel_);
  statusBar()->addWidget(sbFit_);
  for (auto* l : {sbVerts_, sbTris_, sbVolume_}) statusBar()->addPermanentWidget(l);
  statusBar()->setSizeGripEnabled(false);

  printerChanged();
  buildCommands();

  // wiring
  connect(modes_, &QTabBar::currentChanged, this, [this](int i) {
    if (i == 4) showSlicePage();
    else if (i == 0) stack_->setCurrentIndex(0);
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
  connect(slicePage_, &SlicePage::profileChanged, this, &MainWindow::refreshStatus);
  setTool(Viewport::Tool::None);
}

void MainWindow::setProjectName(const QString& name) {
  projectName_ = name;
  projectLabel_->setText(u8("Проект: ") + (name.isEmpty() ? u8("без названия") : name));
}

void MainWindow::setTool(Viewport::Tool t) {
  tool_ = t;
  view_->setTool(t);
  // the buttons form an exclusive group: checking one unchecks the others
  (t == Viewport::Tool::Move     ? moveBtn_
   : t == Viewport::Tool::Rotate ? rotBtn_
   : t == Viewport::Tool::Scale  ? sclBtn_
                                 : selectBtn_)
      ->setChecked(true);
  const int page = t == Viewport::Tool::Move ? 0 : t == Viewport::Tool::Rotate ? 1 : t == Viewport::Tool::Scale ? 2 : -1;
  if (page >= 0) {
    transformPages_->setCurrentIndex(page);
    // only the visible page sizes the floating window
    for (int i = 0; i < transformPages_->count(); ++i)
      transformPages_->widget(i)->setSizePolicy(i == page ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                                                i == page ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    floatTitle_->setText(page == 0 ? u8("Перемещение") : page == 1 ? u8("Поворот") : u8("Масштаб"));
  }
  updateFloatPanel();
}

void MainWindow::updateFloatPanel() {
  const bool show = tool_ != Viewport::Tool::None && scene_.selectedCount() > 0;
  floatPanel_->setVisible(show);
  if (show) floatPanel_->adjustSize();
  layoutOverlays();
}

void MainWindow::layoutOverlays() {
  if (!view_) return;
  const int W = view_->width(), H = view_->height();
  floatPanel_->move(12, 12);
  cube_->move(W - cube_->width() - 10, 10);
  viewTools_->adjustSize();
  viewTools_->move(cube_->x() - viewTools_->width() - 10, 14);
  infoPanel_->adjustSize();
  infoPanel_->move(14, H - infoPanel_->height() - 12);
  hudBanner_->adjustSize();
  hudBanner_->move((W - hudBanner_->width()) / 2, 12);
}

void MainWindow::layoutEmptyHint() {
  if (!emptyHint_) return;
  emptyHint_->setGeometry(8, 0, list_->viewport()->width() - 16, list_->viewport()->height());
  emptyHint_->setVisible(scene_.count() == 0);
}

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
  if (o == view_ && e->type() == QEvent::Resize) layoutOverlays();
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
  const QSettings s("ResinSlicer", "ResinSlicer");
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
                gQuick = u8("Быстрые действия"), gHelp = u8("Справка");
  QMenu* mFile = hamburger_->addMenu(gFile);
  QMenu* mEdit = hamburger_->addMenu(gEdit);
  QMenu* mModel = hamburger_->addMenu(gModel);
  QMenu* mView = hamburger_->addMenu(gView);
  QMenu* mQuick = hamburger_->addMenu(gQuick);
  QMenu* mHelp = hamburger_->addMenu(gHelp);

  auto need = [this] {
    if (scene_.selectedCount() > 0) return true;
    statusBar()->showMessage(u8("Выберите модель"), 4000);
    return false;
  };
  auto syncView = [this] {
    orthoBtn_->setChecked(view_->ortho());
    xrayBtn_->setChecked(view_->xray());
    for (const Cmd& c : cmds_)
      if (c.id == "view.xray") c.act->setChecked(view_->xray());
  };

  // File
  addCmd(mFile, gFile, "file.new", u8("Новый проект"), "Ctrl+N", [this] { newProject(); });
  addCmd(mFile, gFile, "file.open", u8("Открыть модели…"), "Ctrl+O", [this] { openFiles(); });
  addCmd(mFile, gFile, "file.openFolder", u8("Открыть папку с моделями…"), "Ctrl+Shift+O", [this] { openFolder(); });
  addCmd(mFile, gFile, "file.export", u8("Экспорт STL…"), "Ctrl+E", [this] { exportStl(); });
  mFile->addSeparator();
  addCmd(mFile, gFile, "printer.settings", u8("Принтеры и параметры…"), "", [this] {
    PrinterDialog dlg(state_, this);
    if (dlg.exec() == QDialog::Accepted) printerChanged();
  }, false);
  addCmd(mFile, gFile, "file.slice", u8("Нарезка (на странице нарезки — запуск и сохранение)"), "Ctrl+Shift+S",
         [this] {
           if (stack_->currentIndex() == 0) modes_->setCurrentIndex(4);
           else if (!slicePage_->running()) slicePage_->startSlice();
         },
         false);

  // Edit
  addCmd(mEdit, gEdit, "edit.undo", u8("Отменить"), "Ctrl+Z", [this] {
    if (!scene_.undo()) statusBar()->showMessage(u8("Нечего отменять"), 3000);
  });
  addCmd(mEdit, gEdit, "edit.redo", u8("Повторить"), "Ctrl+Y", [this] {
    if (!scene_.redo()) statusBar()->showMessage(u8("Нечего повторять"), 3000);
  });
  mEdit->addSeparator();
  addCmd(mEdit, gEdit, "edit.copy", u8("Копировать в буфер"), "Ctrl+C", [this, need] {
    if (!need()) return;
    scene_.copySelection();
    statusBar()->showMessage(u8("Скопировано моделей: %1").arg(scene_.selectedCount()), 3000);
  });
  addCmd(mEdit, gEdit, "edit.paste", u8("Вставить"), "Ctrl+V", [this] { pasteModels(); });
  addCmd(mEdit, gEdit, "edit.duplicate", u8("Дублировать выбранные"), "", [this, need] {
    if (need()) scene_.duplicateSelected();
  });
  addCmd(mEdit, gEdit, "edit.delete", u8("Удалить"), "Delete", [this, need] {
    if (need()) scene_.removeSelected();
  });
  addCmd(mEdit, gEdit, "edit.selectAll", u8("Выбрать всё"), "Ctrl+A", [this] { scene_.selectAll(); });

  // Model
  addCmd(mModel, gModel, "tool.select", u8("Выделение"), "", [this] { setTool(Viewport::Tool::None); });
  addCmd(mModel, gModel, "tf.move", u8("Перемещение"), "Ctrl+M", [this] { setTool(Viewport::Tool::Move); });
  addCmd(mModel, gModel, "tf.rotate", u8("Поворот"), "Ctrl+R", [this] { setTool(Viewport::Tool::Rotate); });
  addCmd(mModel, gModel, "tf.scale", u8("Масштаб"), "Ctrl+Alt+S", [this] { setTool(Viewport::Tool::Scale); });
  addCmd(mModel, gModel, "tf.mirror", u8("Зеркало (по X)"), "Ctrl+I", [this, need] {
    if (need()) scene_.mirrorSelected();
  });
  addCmd(mModel, gModel, "tf.align", u8("Положить на платформу"), "Ctrl+F", [this, need] {
    if (need()) scene_.dropSelectedToPlatform();
  });
  addCmd(mModel, gModel, "tf.center", u8("Поставить в центр платформы"), "", [this, need] {
    if (!need()) return;
    scene_.pushUndo();
    for (int i : scene_.selection()) {
      scene_.at(i).pl.position.x = scene_.at(i).pl.position.y = 0;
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

  // View
  addCmd(mView, gView, "view.default", u8("Вид по умолчанию (изометрия)"), "Shift+V", [this] { view_->setPreset(0); }, false);
  addCmd(mView, gView, "view.front", u8("Спереди"), "Shift+F", [this] { view_->setPreset(2); }, false);
  addCmd(mView, gView, "view.back", u8("Сзади"), "Shift+B", [this] { view_->setPreset(4); }, false);
  addCmd(mView, gView, "view.left", u8("Слева"), "Shift+L", [this] { view_->setPreset(3); }, false);
  addCmd(mView, gView, "view.right", u8("Справа"), "Shift+R", [this] { view_->setPreset(5); }, false);
  addCmd(mView, gView, "view.top", u8("Сверху"), "Shift+T", [this] { view_->setPreset(1); }, false);
  addCmd(mView, gView, "view.bottom", u8("Снизу"), "Shift+G", [this] { view_->setPreset(6); }, false);
  mView->addSeparator();
  addCmd(mView, gView, "view.persp", u8("Перспектива"), "Shift+P", [this, syncView] {
    view_->setOrtho(false);
    syncView();
  });
  addCmd(mView, gView, "view.ortho", u8("Ортогональная проекция"), "Shift+O", [this, syncView] {
    view_->setOrtho(true);
    syncView();
  });
  addCmd(mView, gView, "view.xray", u8("Рентген (прозрачные модели)"), "Alt+Z", [this, syncView] {
    view_->setXray(!view_->xray());
    syncView();
  }, true, true);
  addCmd(mView, gView, "view.fit", u8("Показать все модели"), "Ctrl+Space", [this] { view_->fitAll(); });

  // Help
  addCmd(mHelp, gHelp, "help.shortcuts", u8("Горячие клавиши…"), "F1", [this] { editShortcuts(); }, false);
  mHelp->addSeparator();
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
  QSettings s("ResinSlicer", "ResinSlicer");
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
         "<p>Слайсер для фотополимерных принтеров: STL, OBJ, 3MF, PLY → Goo v5.1 (Jupiter 2) и CTB v5 "
         "(Saturn 4 Ultra 12K и 16K).</p>"
         "<p>Qt %4 · формат вывода: %5<br>Каталог принтеров: %6</p>"
         "<p style='color:#8a8f98'>Код написан по функциональной спецификации и образцам файлов, без кода и "
         "ресурсов эталона.</p>")
          .arg(QString(RS_VERSION), QString(RS_GIT_REV), QString::fromLatin1(__DATE__), QString::fromLatin1(qVersion()),
               QString::fromLatin1(state_.printer.format == rs::FileFormat::Ctb5 ? "CTB v5" : "Goo v5.1"))
          .arg(u8("%1 принтеров").arg(state_.catalog.entries().size()));
  QMessageBox::about(this, u8("О программе"), text);
}

void MainWindow::newProject() {
  scene_.clear();
  setProjectName({});
  if (stack_->currentIndex() != 0) modes_->setCurrentIndex(0);
  statusBar()->showMessage(u8("Проект очищен. Ctrl+Z вернёт модели"), 5000);
}

void MainWindow::pasteModels() {
  if (!scene_.hasClipboard()) {
    statusBar()->showMessage(u8("Буфер пуст: сначала скопируйте модель (Ctrl+C)"), 4000);
    return;
  }
  scene_.paste();
}

// --------------------------------------------------------------------------- primitives

void MainWindow::addPrimitive(rs::PrimitiveKind kind) {
  const PrimitiveInfo* info = nullptr;
  for (const PrimitiveInfo& p : kPrimitives)
    if (p.kind == kind) info = &p;
  if (!info) return;
  const QString key = QString("primitive/%1/").arg(static_cast<int>(kind));
  QSettings s("ResinSlicer", "ResinSlicer");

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

void MainWindow::runQuickActions() {
  if (quickRunning_) return;
  std::vector<int> targets = scene_.selection();
  if (targets.empty())
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) targets.push_back(i);
  if (targets.empty()) {
    QMessageBox::information(this, u8("Быстрые действия"), u8("Нет моделей: сначала откройте или добавьте модель."));
    return;
  }
  if (slicePage_->running()) {
    statusBar()->showMessage(u8("Идёт нарезка: дождитесь окончания или прервите её"), 5000);
    return;
  }

  const QuickProfile p = quick_.active();
  quickRunning_ = true;
  auto journal = std::make_shared<QStringList>();
  const QString okMark = QString::fromUtf8("✔ "), skipMark = QString::fromUtf8("— "), badMark = QString::fromUtf8("✖ ");
  auto finish = [this, journal, title = u8("Быстрые действия: ") + p.name] {
    quickRunning_ = false;
    // RS_QUICK_LOG: write the journal to a file instead of a dialog (automated checks)
    const QString logPath = qEnvironmentVariable("RS_QUICK_LOG");
    if (!logPath.isEmpty()) {
      QFile f(logPath);
      if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(journal->join("\n").toUtf8());
      return;
    }
    QMessageBox::information(this, title, journal->join("\n"));
  };
  const QString base = projectName_.isEmpty() ? QString("model") : projectName_;

  // The steps that edit the scene form one undo step.
  scene_.beginBatch();
  if (p.scale) {
    int n = 0;
    for (int i : targets) {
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
    *journal << (n ? okMark + u8("Масштаб: моделей %1").arg(n) : skipMark + u8("Масштаб: нет подходящих моделей"));
  } else {
    *journal << skipMark + u8("Масштаб: выключен");
  }

  if (p.orient && (p.rotX != 0 || p.rotY != 0 || p.rotZ != 0)) {
    const rs::Mat3 r = rs::Mat3::rotationXYZ(p.rotX, p.rotY, p.rotZ);
    for (int i : targets) {
      scene_.setSelection({i});
      scene_.rotateSelected(r, scene_.at(i).box.center());
    }
    *journal << okMark + u8("Ориентация: углы %1°, %2°, %3°").arg(p.rotX).arg(p.rotY).arg(p.rotZ);
  } else {
    *journal << skipMark + u8("Ориентация: выключена");
  }

  if (p.layout) {
    autoArrange();
    *journal << okMark + u8("Авто-раскладка: выполнена");
  } else {
    *journal << skipMark + u8("Авто-раскладка: выключена");
  }
  scene_.setSelection(targets);
  scene_.endBatch();

  auto pickPath = [this, &base](bool ask, const QString& dir, const QString& ext, const QString& filter,
                                const QString& title) -> QString {
    const QString d = dir.isEmpty() ? (state_.lastDir.isEmpty() ? QDir::homePath() : state_.lastDir) : dir;
    const QString suggested = QDir(d).filePath(base + ext);
    if (ask || dir.isEmpty()) return QFileDialog::getSaveFileName(this, title, suggested, filter);
    QDir().mkpath(d);
    return suggested;
  };

  if (p.exportModel) {
    const QString path = pickPath(p.exportAsk, p.exportDir, ".stl", "STL (*.stl)", u8("Экспорт модели"));
    if (path.isEmpty()) {
      *journal << skipMark + u8("Экспорт модели: отменён, конвейер остановлен");
      finish();
      return;
    }
    const rs::Mesh mesh = scene_.combinedWorld();
    std::string err;
    if (mesh.empty()) *journal << skipMark + u8("Экспорт модели: нет данных");
    else if (rs::saveSTL(path.toStdString(), mesh, err)) *journal << okMark + u8("Экспорт модели: ") + path;
    else *journal << badMark + u8("Экспорт модели: ") + QString::fromStdString(err);
  } else {
    *journal << skipMark + u8("Экспорт модели: выключен");
  }

  if (!p.saveSlice) {
    *journal << skipMark + u8("Сохранение нарезки: выключено");
    finish();
    return;
  }
  slicePage_->refresh();
  const QString ext = QString::fromLatin1(state_.printer.fileExtension());
  const QString path = pickPath(p.saveAsk, p.saveDir, ext,
                                QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext), u8("Сохранить нарезку"));
  if (path.isEmpty()) {
    *journal << skipMark + u8("Сохранение нарезки: отменено");
    finish();
    return;
  }
  slicePage_->setOutputPath(path);
  showSlicePage();  // the progress of the slicing job is shown on that page
  const auto conn = connect(
      slicePage_, &SlicePage::finished, this,
      [this, journal, p, finish, path, okMark, skipMark, badMark](bool ok, const QString& msg) {
        *journal << (ok ? okMark : badMark) + u8("Нарезка: ") + msg + (ok ? " → " + path : QString());
        if (p.openManager) {
          if (ok) {
            slicePage_->sendNow();
            *journal << okMark + u8("Выбор принтеров (ScaleX): окно открыто");
          } else {
            *journal << skipMark + u8("Выбор принтеров: пропущен, нарезка не удалась");
          }
        }
        finish();
      },
      Qt::SingleShotConnection);
  slicePage_->startSlice();
  if (!slicePage_->running()) {  // refused to start (for example, nothing to slice)
    disconnect(conn);
    *journal << badMark + u8("Нарезка: не запущена");
    finish();
  }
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
    posX_->setValue(m.pl.position.x);
    posY_->setValue(m.pl.position.y);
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
  m.pl.position.x = posX_->value();
  m.pl.position.y = posY_->value();
  m.lift = lift_->value();
  m.pl.rotationDeg = {rotX_->value(), rotY_->value(), rotZ_->value()};
  auto sgn = [](double v) { return v < 0 ? -1.0 : 1.0; };
  m.pl.scale = {sgn(m.pl.scale.x) * scaleX_->value() / 100, sgn(m.pl.scale.y) * scaleY_->value() / 100,
                sgn(m.pl.scale.z) * scaleZ_->value() / 100};
  scene_.touch(i);
}

void MainWindow::refreshStatus() {
  const rs::PrintProfile& p = state_.print;
  const rs::Box b = scene_.combinedBox();
  int layers = 0;
  double secs = 0, volume = 0;
  size_t verts = 0, tris = 0;
  if (b.valid()) {
    layers = rs::MeshSlicer::layerCountFor(b.mx.z, p.layerHeight);
    secs = rs::estimateJobSeconds(p, state_.printer, layers);
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) {
        volume += std::fabs(scene_.at(i).world.volume());
        verts += scene_.at(i).world.v.size();
        tris += scene_.at(i).world.t.size();
      }
  }
  const int m = static_cast<int>(secs / 60.0 + 0.5);
  ovResin_->setText(QString::fromStdString(state_.resin.name));
  ovLayerH_->setText(u8("%1 мм").arg(p.layerHeight, 0, 'f', 2));
  ovLayers_->setText(QString::number(layers));
  ovExposure_->setText(u8("%1 с").arg(p.exposure, 0, 'f', 1));
  ovTime_->setText(layers ? u8("%1 ч %2 мин").arg(m / 60).arg(m % 60) : u8("0 ч 0 мин"));
  ovProject_->setText(projectName_.isEmpty() ? u8("без названия") : projectName_);
  layoutOverlays();

  sbSel_->setText(u8("Выбрано моделей: %1").arg(scene_.selectedCount()));
  sbVerts_->setText(u8("Вершин: %1").arg(verts));
  sbTris_->setText(u8("   Треугольников: %1").arg(tris));
  sbVolume_->setText(u8("   Объём: %1 мл · %2 г   ").arg(volume / 1000.0, 0, 'f', 2)
                         .arg(volume / 1000.0 * state_.resin.density, 0, 'f', 1));

  const rs::PrinterProfile& pr = state_.printer;
  bool outside = false;
  if (b.valid())
    outside = b.mn.x < -pr.sizeX / 2 || b.mx.x > pr.sizeX / 2 || b.mn.y < -pr.sizeY / 2 || b.mx.y > pr.sizeY / 2 ||
              b.mx.z > pr.sizeZ;
  sbFit_->setText(outside ? u8("   <span style='color:#e26a6a'>Модель выходит за пределы платформы</span>")
                          : u8("   Платформа %1 × %2 мм").arg(pr.sizeX, 0, 'f', 1).arg(pr.sizeY, 0, 'f', 2));
  cfgCard_->setText(u8("Принтер: %1\nСмола: %2\nСлой: %3 мм\nЭкспозиция: %4 с, низ %5 с\nСглаживание: %6")
                        .arg(QString::fromStdString(pr.name), QString::fromStdString(state_.resin.name))
                        .arg(p.layerHeight, 0, 'f', 3)
                        .arg(p.exposure, 0, 'f', 1)
                        .arg(p.bottomExposure, 0, 'f', 0)
                        .arg(p.antiAlias > 1 ? QString("%1x").arg(p.antiAlias) : u8("выкл")));
  sliceBtn_->setEnabled(scene_.count() > 0);
}

// --------------------------------------------------------------------------- loading

bool MainWindow::loadModel(const QString& path) { return loadModels({path}) == 1; }

int MainWindow::loadModels(const QStringList& paths) {
  const QStringList files = expandPaths(paths);
  if (files.isEmpty()) {
    statusBar()->showMessage(u8("Модели не найдены (STL, OBJ, 3MF, PLY)"), 5000);
    return 0;
  }
  QElapsedTimer timer;
  timer.start();
  const bool wasEmpty = scene_.count() == 0;
  const int n = static_cast<int>(files.size());

  QProgressDialog progress(u8("Загрузка моделей…"), u8("Отмена"), 0, n, this);
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(500);

  // Decode a few files at a time on worker threads; the scene itself is only touched from this thread.
  const int width = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 2u, 8u));
  QStringList errors;
  int added = 0;
  scene_.beginBatch();
  const int firstNew = scene_.count();
  for (int start = 0; start < n; start += width) {
    const int end = std::min(n, start + width);
    std::vector<std::future<Loaded>> jobs;
    for (int k = start; k < end; ++k) jobs.push_back(std::async(std::launch::async, decodeModel, files[k]));
    for (auto& job : jobs) {
      Loaded l = job.get();
      const QFileInfo fi(l.path);
      if (l.ok) {
        scene_.add(fi.completeBaseName(), std::move(l.mesh), fi.fileName());
        ++added;
      } else {
        errors << fi.fileName() + ": " + QString::fromStdString(l.err);
      }
    }
    progress.setValue(end);
    QCoreApplication::processEvents();
    if (progress.wasCanceled()) break;
  }
  if (added > 0) {
    if (scene_.count() > 1) autoArrange();
    std::vector<int> fresh;
    for (int i = firstNew; i < scene_.count(); ++i) fresh.push_back(i);
    scene_.setSelection(fresh);
  }
  scene_.endBatch();
  progress.reset();

  if (added > 0) {
    state_.lastDir = QFileInfo(files.first()).absolutePath();
    if (wasEmpty) {
      const QString name = added == 1 ? QFileInfo(files.first()).completeBaseName()
                           : (paths.size() == 1 && QFileInfo(paths.first()).isDir())
                               ? QFileInfo(paths.first()).fileName()
                               : u8("%1 моделей").arg(added);
      setProjectName(name);
    }
    statusBar()->showMessage(u8("Загружено моделей: %1 за %2 с").arg(added).arg(timer.elapsed() / 1000.0, 0, 'f', 1), 6000);
  }
  if (!errors.isEmpty()) {
    const int shown = std::min<int>(8, static_cast<int>(errors.size()));
    QString text = errors.mid(0, shown).join("\n");
    if (errors.size() > shown) text += u8("\n… и ещё %1").arg(errors.size() - shown);
    QMessageBox::warning(this, u8("Не удалось открыть часть моделей"), text);
  }
  return added;
}

void MainWindow::openFiles() {
  const QStringList files = QFileDialog::getOpenFileNames(
      this, u8("Открыть модели"), state_.lastDir, u8("Модели (*.stl *.obj *.3mf *.ply);;Все файлы (*)"));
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
  if (!rs::saveSTL(p.toStdString(), m, err)) QMessageBox::warning(this, "STL", QString::fromStdString(err));
}

void MainWindow::autoArrange() {
  std::vector<std::string> warnings;
  scene_.arrange(state_.printer, gap_ ? gap_->value() : 5.0, &warnings);
  if (!warnings.empty()) statusBar()->showMessage(u8("Модели не помещаются на платформе"), 5000);
}

void MainWindow::printerChanged() {
  view_->setPrinter(state_.printer);
  rebuildPrinterTabs();
  refreshStatus();
  slicePage_->refresh();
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
  if (modes_->currentIndex() != 4) modes_->setCurrentIndex(4);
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
