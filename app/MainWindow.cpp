#include "MainWindow.h"

#include <QCheckBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QVBoxLayout>
#include <cmath>

#include "PrinterDialog.h"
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

}  // namespace

MainWindow::MainWindow() {
  state_.load();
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
    if (list_->currentRow() != scene_.selected()) {
      list_->blockSignals(true);
      list_->setCurrentRow(scene_.selected());
      list_->blockSignals(false);
    }
    refreshFields();
  });
  refreshStatus();
}

QToolButton* MainWindow::toolButton(const QString& text, const QString& tip) {
  auto* b = new QToolButton;
  b->setText(text);
  b->setToolTip(tip);
  b->setMinimumHeight(34);
  b->setToolButtonStyle(Qt::ToolButtonTextOnly);
  return b;
}

void MainWindow::buildUi() {
  auto* root = new QWidget;
  root->setObjectName("root");
  setCentralWidget(root);
  auto* col = new QVBoxLayout(root);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // title strip
  auto* strip = new QWidget;
  strip->setObjectName("bar");
  strip->setFixedHeight(40);
  auto* sh = new QHBoxLayout(strip);
  sh->setContentsMargins(16, 0, 16, 0);
  auto* appName = new QLabel("<b>Resin Slicer</b>");
  projectLabel_ = new QLabel(QString::fromUtf8("Проект: <span style='color:#d6dbe3'>без названия</span>"));
  projectLabel_->setObjectName("muted");
  printerChip_ = new QLabel;
  sh->addWidget(appName);
  sh->addSpacing(16);
  sh->addWidget(projectLabel_);
  sh->addStretch();
  auto* printerBtn = new QPushButton;
  printerBtn->setMinimumHeight(28);
  sh->addWidget(printerBtn);
  col->addWidget(strip);

  // mode tabs
  modes_ = new QTabBar;
  modes_->setObjectName("modes");
  modes_->setDrawBase(false);
  for (const char* t : {"Подготовка", "Починка", "Опоры", "Анализ", "Нарезка"}) modes_->addTab(QString::fromUtf8(t));
  for (int i : {1, 2, 3}) {
    modes_->setTabEnabled(i, false);
    modes_->setTabToolTip(i, QString::fromUtf8("В планах: следующие версии"));
  }
  auto* modeRow = new QWidget;
  modeRow->setObjectName("panel");
  auto* mh = new QHBoxLayout(modeRow);
  mh->setContentsMargins(16, 0, 16, 0);
  mh->addWidget(modes_);
  mh->addStretch();
  col->addWidget(modeRow);

  // toolbar
  auto* tb = new QWidget;
  tb->setObjectName("panel");
  tb->setFixedHeight(52);
  auto* th = new QHBoxLayout(tb);
  th->setContentsMargins(16, 0, 16, 0);
  th->setSpacing(6);
  auto* open = toolButton(QString::fromUtf8("Открыть"), "Ctrl+O");
  open->setShortcut(QKeySequence::Open);
  auto* exp = toolButton(QString::fromUtf8("Экспорт STL"), QString::fromUtf8("Все видимые модели в один STL"));
  auto* move = toolButton(QString::fromUtf8("Переместить"), {});
  auto* rot = toolButton(QString::fromUtf8("Повернуть"), {});
  auto* scl = toolButton(QString::fromUtf8("Масштаб"), {});
  auto* mir = toolButton(QString::fromUtf8("Зеркало"), QString::fromUtf8("Отразить выбранную модель по X"));
  auto* arr = toolButton(QString::fromUtf8("Авто-раскладка"), {});
  auto* drop = toolButton(QString::fromUtf8("На платформу"), {});
  auto* go = new QPushButton(QString::fromUtf8("Нарезать →"));
  go->setObjectName("primary");
  go->setMinimumHeight(34);
  for (auto* b : {open, exp}) th->addWidget(b);
  th->addSpacing(10);
  for (auto* b : {move, rot, scl, mir}) th->addWidget(b);
  th->addSpacing(10);
  for (auto* b : {arr, drop}) th->addWidget(b);
  th->addStretch();
  th->addWidget(go);
  col->addWidget(tb);

  // pages
  stack_ = new QStackedWidget;
  col->addWidget(stack_, 1);

  auto* split = new QSplitter;
  split->setHandleWidth(1);
  // object list
  auto* leftPanel = new QWidget;
  leftPanel->setObjectName("panel");
  leftPanel->setMinimumWidth(240);
  leftPanel->setMaximumWidth(300);
  auto* lv = new QVBoxLayout(leftPanel);
  lv->setContentsMargins(0, 8, 0, 8);
  auto* modelsCap = new QLabel(QString::fromUtf8("  МОДЕЛИ"));
  modelsCap->setObjectName("caption");
  lv->addWidget(modelsCap);
  list_ = new QListWidget;
  lv->addWidget(list_, 1);
  auto* lb = new QHBoxLayout;
  lb->setContentsMargins(12, 0, 12, 0);
  auto* dup = new QPushButton(QString::fromUtf8("Копировать"));
  auto* del = new QPushButton(QString::fromUtf8("Удалить"));
  del->setObjectName("danger");
  lb->addWidget(dup);
  lb->addWidget(del);
  lv->addLayout(lb);
  split->addWidget(leftPanel);

  // viewport with view presets
  auto* center = new QWidget;
  auto* cv = new QVBoxLayout(center);
  cv->setContentsMargins(0, 0, 0, 0);
  cv->setSpacing(0);
  view_ = new Viewport(&scene_);
  cv->addWidget(view_, 1);
  auto* views = new QWidget;
  views->setObjectName("bar");
  auto* vh = new QHBoxLayout(views);
  vh->setContentsMargins(12, 4, 12, 4);
  sbFit_ = new QLabel;
  vh->addWidget(sbFit_);
  vh->addStretch();
  const char* names[] = {"Изометрия", "Сверху", "Спереди", "Слева"};
  for (int i = 0; i < 4; ++i) {
    auto* b = new QPushButton(QString::fromUtf8(names[i]));
    b->setFlat(true);
    connect(b, &QPushButton::clicked, this, [this, i] { view_->setPreset(i); });
    vh->addWidget(b);
  }
  cv->addWidget(views);
  split->addWidget(center);
  split->addWidget(buildTransformPanel());
  split->setStretchFactor(1, 1);
  split->setSizes({264, 860, 316});
  stack_->addWidget(split);

  slicePage_ = new SlicePage(&scene_, &state_);
  stack_->addWidget(slicePage_);

  // status bar
  sbResin_ = new QLabel;
  sbLayers_ = new QLabel;
  sbVolume_ = new QLabel;
  sbMass_ = new QLabel;
  sbTime_ = new QLabel;
  for (auto* l : {sbResin_, sbLayers_, sbVolume_, sbMass_}) statusBar()->addWidget(l);
  statusBar()->addPermanentWidget(sbTime_);
  statusBar()->setSizeGripEnabled(false);

  auto updatePrinterBtn = [this, printerBtn] {
    printerBtn->setText(QString::fromStdString(state_.printer.name) + "  ▾");
    view_->setPrinter(state_.printer);
    refreshStatus();
  };
  updatePrinterBtn();

  // wiring
  connect(modes_, &QTabBar::currentChanged, this, [this](int i) {
    if (i == 4) showSlicePage();
    else if (i == 0) stack_->setCurrentIndex(0);
  });
  connect(go, &QPushButton::clicked, this, [this] { modes_->setCurrentIndex(4); });
  connect(open, &QToolButton::clicked, this, &MainWindow::openFiles);
  connect(exp, &QToolButton::clicked, this, &MainWindow::exportStl);
  connect(move, &QToolButton::clicked, this, [this] { transformTabs_->setCurrentIndex(0); });
  connect(rot, &QToolButton::clicked, this, [this] { transformTabs_->setCurrentIndex(1); });
  connect(scl, &QToolButton::clicked, this, [this] { transformTabs_->setCurrentIndex(2); });
  connect(mir, &QToolButton::clicked, this, [this] {
    const int i = scene_.selected();
    if (i < 0) return;
    scene_.at(i).pl.scale.x = -scene_.at(i).pl.scale.x;
    scene_.touch(i);
  });
  connect(arr, &QToolButton::clicked, this, &MainWindow::autoArrange);
  connect(drop, &QToolButton::clicked, this, [this] { scene_.dropSelectedToPlatform(); });
  connect(printerBtn, &QPushButton::clicked, this, [this, updatePrinterBtn] {
    PrinterDialog dlg(state_, this);
    if (dlg.exec() == QDialog::Accepted) updatePrinterBtn();
  });
  connect(dup, &QPushButton::clicked, this, [this] { scene_.duplicate(scene_.selected()); });
  connect(del, &QPushButton::clicked, this, [this] { scene_.remove(scene_.selected()); });
  connect(list_, &QListWidget::currentRowChanged, this, [this](int r) { scene_.select(r); });
  connect(list_, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
    const int i = list_->row(it);
    if (i < 0 || i >= scene_.count()) return;
    scene_.at(i).visible = it->checkState() == Qt::Checked;
    scene_.touch(i);
  });
  connect(slicePage_, &SlicePage::profileChanged, this, &MainWindow::refreshStatus);
}

QWidget* MainWindow::buildTransformPanel() {
  auto* panel = new QWidget;
  panel->setObjectName("panel");
  panel->setMinimumWidth(300);
  panel->setMaximumWidth(340);
  auto* v = new QVBoxLayout(panel);
  v->setContentsMargins(0, 0, 0, 0);
  transformTabs_ = new QTabWidget;
  transformTabs_->setDocumentMode(true);

  posX_ = dspin(-5000, 5000, 1);
  posY_ = dspin(-5000, 5000, 1);
  lift_ = dspin(0, 500, 0.5);
  auto* pos = new QWidget;
  auto* pf = new QFormLayout(pos);
  pf->setContentsMargins(16, 16, 16, 16);
  pf->addRow("X, " + QString::fromUtf8("мм"), posX_);
  pf->addRow("Y, " + QString::fromUtf8("мм"), posY_);
  pf->addRow(QString::fromUtf8("Над платформой, мм"), lift_);
  auto* centerBtn = new QPushButton(QString::fromUtf8("По центру"));
  connect(centerBtn, &QPushButton::clicked, this, [this] {
    const int i = scene_.selected();
    if (i < 0) return;
    scene_.at(i).pl.position.x = scene_.at(i).pl.position.y = 0;
    scene_.touch(i);
  });
  pf->addRow(centerBtn);
  auto* sep = new QLabel(QString::fromUtf8("АВТО-РАСКЛАДКА"));
  sep->setObjectName("caption");
  pf->addRow(sep);
  gap_ = dspin(0, 100, 1, 1);
  gap_->setValue(5);
  pf->addRow(QString::fromUtf8("Зазор, мм"), gap_);
  auto* arrBtn = new QPushButton(QString::fromUtf8("Разложить все"));
  connect(arrBtn, &QPushButton::clicked, this, &MainWindow::autoArrange);
  pf->addRow(arrBtn);
  transformTabs_->addTab(pos, QString::fromUtf8("Позиция"));

  rotX_ = dspin(-360, 360, 5, 1);
  rotY_ = dspin(-360, 360, 5, 1);
  rotZ_ = dspin(-360, 360, 5, 1);
  auto* rot = new QWidget;
  auto* rf = new QFormLayout(rot);
  rf->setContentsMargins(16, 16, 16, 16);
  rf->addRow(QString::fromUtf8("Вокруг X, °"), rotX_);
  rf->addRow(QString::fromUtf8("Вокруг Y, °"), rotY_);
  rf->addRow(QString::fromUtf8("Вокруг Z, °"), rotZ_);
  auto* resetRot = new QPushButton(QString::fromUtf8("Сбросить поворот"));
  connect(resetRot, &QPushButton::clicked, this, [this] {
    const int i = scene_.selected();
    if (i < 0) return;
    scene_.at(i).pl.rotationDeg = {0, 0, 0};
    scene_.touch(i);
  });
  rf->addRow(resetRot);
  transformTabs_->addTab(rot, QString::fromUtf8("Поворот"));

  scaleX_ = dspin(1, 5000, 5, 1, " %");
  scaleY_ = dspin(1, 5000, 5, 1, " %");
  scaleZ_ = dspin(1, 5000, 5, 1, " %");
  auto* scl = new QWidget;
  auto* sf = new QFormLayout(scl);
  sf->setContentsMargins(16, 16, 16, 16);
  auto* lock = new QCheckBox(QString::fromUtf8("Сохранять пропорции"));
  lock->setChecked(true);
  connect(lock, &QCheckBox::toggled, this, [this](bool on) { lockScale_ = on; });
  sf->addRow(lock);
  sf->addRow("X", scaleX_);
  sf->addRow("Y", scaleY_);
  sf->addRow("Z", scaleZ_);
  transformTabs_->addTab(scl, QString::fromUtf8("Масштаб"));
  v->addWidget(transformTabs_);

  auto* prof = new QWidget;
  auto* pv = new QVBoxLayout(prof);
  pv->setContentsMargins(16, 10, 16, 14);
  auto* cap = new QLabel(QString::fromUtf8("ПРОФИЛЬ ПЕЧАТИ"));
  cap->setObjectName("caption");
  pv->addWidget(cap);
  auto* summary = new QLabel;
  summary->setObjectName("muted");
  summary->setObjectName("profileSummary");
  pv->addWidget(summary);
  v->addStretch();
  v->addWidget(prof);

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
  return panel;
}

void MainWindow::refreshList() {
  list_->blockSignals(true);
  list_->clear();
  for (int i = 0; i < scene_.count(); ++i) {
    const ModelItem& m = scene_.at(i);
    auto* it = new QListWidgetItem(m.name + "\n" + dims(m.box));
    it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
    it->setCheckState(m.visible ? Qt::Checked : Qt::Unchecked);
    list_->addItem(it);
  }
  list_->setCurrentRow(scene_.selected());
  list_->blockSignals(false);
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
  if (b.valid()) {
    layers = rs::MeshSlicer::layerCountFor(b.mx.z, p.layerHeight);
    for (int i = 0; i < layers; ++i) secs += rs::estimateLayerSeconds(rs::layerParams(p, i));
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) volume += std::fabs(scene_.at(i).world.volume());
  }
  sbResin_->setText(QString::fromUtf8("Смола: %1 · %2 г/мл").arg(QString::fromStdString(state_.resin.name)).arg(state_.resin.density, 0, 'f', 2));
  sbLayers_->setText(QString::fromUtf8("   Слоёв: %1").arg(layers));
  sbVolume_->setText(QString::fromUtf8("   Объём: %1 мл").arg(volume / 1000.0, 0, 'f', 1));
  sbMass_->setText(QString::fromUtf8("   Масса: %1 г").arg(volume / 1000.0 * state_.resin.density, 0, 'f', 1));
  const int m = static_cast<int>(secs / 60.0 + 0.5);
  sbTime_->setText(layers ? QString::fromUtf8("Печать ≈ %1 ч %2 мин").arg(m / 60).arg(m % 60) : QString());

  const rs::PrinterProfile& pr = state_.printer;
  bool outside = false;
  if (b.valid())
    outside = b.mn.x < -pr.sizeX / 2 || b.mx.x > pr.sizeX / 2 || b.mn.y < -pr.sizeY / 2 || b.mx.y > pr.sizeY / 2 ||
              b.mx.z > pr.sizeZ;
  sbFit_->setText(outside ? QString::fromUtf8("<span style='color:#e26a6a'>Модель выходит за пределы платформы</span>")
                          : QString::fromUtf8("<span style='color:#4cc38a'>●</span> Платформа %1 × %2 мм")
                                .arg(pr.sizeX, 0, 'f', 1)
                                .arg(pr.sizeY, 0, 'f', 2));
  if (auto* s = findChild<QLabel*>("profileSummary"))
    s->setText(QString::fromUtf8("Слой %1 мм\nЭкспозиция %2 с / низ %3 с\nСглаживание: %4")
                   .arg(p.layerHeight, 0, 'f', 3)
                   .arg(p.exposure, 0, 'f', 1)
                   .arg(p.bottomExposure, 0, 'f', 0)
                   .arg(p.antiAlias > 1 ? QString("%1x").arg(p.antiAlias) : QString::fromUtf8("выкл")));
}

bool MainWindow::loadModel(const QString& path) {
  rs::Mesh m;
  std::string err;
  if (!rs::loadMesh(path.toStdString(), m, err)) {
    QMessageBox::warning(this, QString::fromUtf8("Не удалось открыть модель"), QString::fromStdString(err));
    return false;
  }
  const bool first = scene_.count() == 0;
  scene_.add(QFileInfo(path).completeBaseName(), std::move(m));
  if (!first) autoArrange();
  if (first) projectLabel_->setText(QString::fromUtf8("Проект: <span style='color:#d6dbe3'>%1</span>").arg(QFileInfo(path).completeBaseName()));
  state_.lastDir = QFileInfo(path).absolutePath();
  return true;
}

void MainWindow::openFiles() {
  const QStringList files = QFileDialog::getOpenFileNames(
      this, QString::fromUtf8("Открыть модели"), state_.lastDir,
      QString::fromUtf8("Модели (*.stl *.obj *.3mf *.ply);;Все файлы (*)"));
  for (const QString& f : files) loadModel(f);
  state_.save();
}

void MainWindow::exportStl() {
  const rs::Mesh m = scene_.combinedWorld();
  if (m.empty()) return;
  const QString p = QFileDialog::getSaveFileName(this, QString::fromUtf8("Экспорт STL"), state_.lastDir + "/export.stl", "STL (*.stl)");
  if (p.isEmpty()) return;
  std::string err;
  if (!rs::saveSTL(p.toStdString(), m, err)) QMessageBox::warning(this, "STL", QString::fromStdString(err));
}

void MainWindow::autoArrange() {
  std::vector<std::string> warnings;
  scene_.arrange(state_.printer, gap_ ? gap_->value() : 5.0, &warnings);
  if (!warnings.empty()) statusBar()->showMessage(QString::fromUtf8("Модели не помещаются на платформе"), 5000);
}

void MainWindow::showSlicePage() {
  slicePage_->refresh();
  stack_->setCurrentIndex(1);
  if (modes_->currentIndex() != 4) modes_->setCurrentIndex(4);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
  if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
  for (const QUrl& u : e->mimeData()->urls())
    if (u.isLocalFile()) loadModel(u.toLocalFile());
}
