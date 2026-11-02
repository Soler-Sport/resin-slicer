#include "SlicePage.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMap>
#include <QMessageBox>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include "GrayLevels.h"
#include "PrinterDialog.h"
#include "rs/raster.h"

namespace {

QDoubleSpinBox* dspin(double lo, double hi, double step, int dec) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  return s;
}

QLabel* caption(const QString& t) {
  auto* l = new QLabel(t.toUpper());
  l->setObjectName("caption");
  return l;
}

// 75 -> "1:15", 3725 -> "1:02:05"
QString clockText(double secs) {
  const int s = static_cast<int>(secs + 0.5);
  return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                   : QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

QString duration(double secs) {
  const int m = static_cast<int>(secs / 60.0 + 0.5);
  return m >= 60 ? QString::fromUtf8("%1 ч %2 мин").arg(m / 60).arg(m % 60) : QString::fromUtf8("%1 мин").arg(m);
}

// The models on the plate as slm_chitu_send shows a composition: equal names grouped as "name ×N", biggest
// group first. Past three names the groups are taken by article (the leading code, WW-35001_W_L.stl ->
// WW-35001) and the full list goes to the tooltip.
struct ModelSummary {
  QString text, tooltip;
};

ModelSummary summarizeModels(const QStringList& names) {
  auto grouped = [](const QStringList& keys) {
    QMap<QString, int> counts;
    for (const QString& k : keys) ++counts[k];
    QList<QPair<QString, int>> g;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) g.append({it.key(), it.value()});
    std::stable_sort(g.begin(), g.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    QStringList parts;
    for (const auto& p : g) parts << (p.second == 1 ? p.first : QString::fromUtf8("%1 ×%2").arg(p.first).arg(p.second));
    return QPair<int, QString>(static_cast<int>(g.size()), parts.join(", "));
  };
  const auto byName = grouped(names);
  if (byName.first <= 3) return {byName.second, {}};
  static const QRegularExpression article("^[A-Za-z]{1,4}-?\\d{3,}");
  QStringList keys;
  for (const QString& n : names) {
    const QRegularExpressionMatch m = article.match(n);
    keys << (m.hasMatch() ? m.captured(0) : n);
  }
  return {grouped(keys).second, byName.second};
}

}  // namespace

SlicePage::SlicePage(Scene* scene, AppState* state, QWidget* parent) : QWidget(parent), scene_(scene), state_(state) {
  buildUi();
}

SlicePage::~SlicePage() {
  if (ctl_) ctl_->cancel = true;
  if (worker_.joinable()) worker_.join();
}

void SlicePage::buildUi() {
  auto* root = new QHBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  // --- profile column
  auto* left = new QWidget;
  left->setObjectName("panel");
  left->setFixedWidth(320);
  auto* lv = new QVBoxLayout(left);
  lv->setContentsMargins(16, 14, 16, 14);
  lv->setSpacing(8);
  layerH_ = dspin(0.01, 0.2, 0.01, 3);
  bottomLayers_ = new QSpinBox;
  bottomLayers_->setRange(0, 100);
  transition_ = new QSpinBox;
  transition_->setRange(0, 100);
  exposure_ = dspin(0.1, 600, 0.1, 2);
  bottomExposure_ = dspin(0.1, 600, 1, 2);
  lift1_ = dspin(0, 100, 0.5, 2);
  lift1Speed_ = dspin(0, 1000, 10, 2);
  lift2_ = dspin(0, 100, 0.5, 2);
  lift2Speed_ = dspin(0, 1000, 10, 2);
  aa_ = new QComboBox;
  graylevels::fill(aa_);

  lv->addWidget(caption(QString::fromUtf8("Профиль печати")));
  profileBox_ = new QComboBox;
  lv->addWidget(profileBox_);
  lv->addWidget(caption(QString::fromUtf8("Слои")));
  auto* f1 = new QFormLayout;
  f1->addRow(QString::fromUtf8("Толщина слоя, мм"), layerH_);
  f1->addRow(QString::fromUtf8("Нижних слоёв"), bottomLayers_);
  f1->addRow(QString::fromUtf8("Переходных слоёв"), transition_);
  lv->addLayout(f1);
  lv->addWidget(caption(QString::fromUtf8("Экспозиция, с")));
  auto* f2 = new QFormLayout;
  f2->addRow(QString::fromUtf8("Обычные слои"), exposure_);
  f2->addRow(QString::fromUtf8("Нижние слои"), bottomExposure_);
  lv->addLayout(f2);
  lv->addWidget(caption(QString::fromUtf8("Движение")));
  auto* f3 = new QFormLayout;
  f3->addRow(QString::fromUtf8("Подъём 1, мм"), lift1_);
  f3->addRow(QString::fromUtf8("Скорость 1, мм/мин"), lift1Speed_);
  f3->addRow(QString::fromUtf8("Подъём 2, мм"), lift2_);
  f3->addRow(QString::fromUtf8("Скорость 2, мм/мин"), lift2Speed_);
  lv->addLayout(f3);
  lv->addWidget(caption(QString::fromUtf8("Изображение")));
  auto* f4 = new QFormLayout;
  f4->addRow(QString::fromUtf8("Сглаживание"), aa_);
  lv->addLayout(f4);
  lv->addStretch();
  auto* printerBtn = new QPushButton(QString::fromUtf8("Все параметры принтера и печати…"));
  connect(printerBtn, &QPushButton::clicked, this, [this] {
    PrinterDialog dlg(*state_, this);
    if (dlg.exec() == QDialog::Accepted) {
      stale_ = true;
      emit profileChanged();
      refresh();
    }
  });
  lv->addWidget(printerBtn);
  root->addWidget(left);

  // --- preview column
  auto* mid = new QWidget;
  auto* mv = new QVBoxLayout(mid);
  mv->setContentsMargins(20, 14, 20, 14);
  auto* hdr = new QHBoxLayout;
  layerInfo_ = new QLabel;
  layerInfo_->setObjectName("value");
  hdr->addStretch();
  hdr->addWidget(layerInfo_);
  mv->addLayout(hdr);
  auto* row = new QHBoxLayout;
  view_ = new LayerView;
  row->addWidget(view_, 1);
  slider_ = new QSlider(Qt::Vertical);
  slider_->setFixedWidth(36);
  slider_->setRange(1, 1);
  row->addWidget(slider_);
  mv->addLayout(row, 1);
  areaInfo_ = new QLabel;
  areaInfo_->setObjectName("muted");
  mv->addWidget(areaInfo_);
  root->addWidget(mid, 1);

  // --- result column
  auto* right = new QWidget;
  right->setObjectName("panel");
  right->setFixedWidth(340);
  auto* rv = new QVBoxLayout(right);
  rv->setContentsMargins(16, 14, 16, 14);
  rv->setSpacing(10);
  rv->addWidget(caption(QString::fromUtf8("Результат")));
  auto* grid = new QGridLayout;
  grid->setSpacing(10);
  timeCard_ = new QLabel;
  resinCard_ = new QLabel;
  volumeCard_ = new QLabel;
  layersCard_ = new QLabel;
  for (auto* c : {timeCard_, resinCard_, volumeCard_, layersCard_}) c->setObjectName("card");
  grid->addWidget(timeCard_, 0, 0);
  grid->addWidget(resinCard_, 0, 1);
  grid->addWidget(volumeCard_, 1, 0);
  grid->addWidget(layersCard_, 1, 1);
  rv->addLayout(grid);
  rv->addWidget(caption(QString::fromUtf8("Файл")));
  auto* fr = new QHBoxLayout;
  fileEdit_ = new QLineEdit;
  fileEdit_->setPlaceholderText("model.goo");
  auto* browseBtn = new QPushButton("…");
  browseBtn->setFixedWidth(36);
  fr->addWidget(fileEdit_);
  fr->addWidget(browseBtn);
  rv->addLayout(fr);
  fmtLabel_ = new QLabel;
  fmtLabel_->setObjectName("muted");
  fmtLabel_->setWordWrap(true);
  rv->addWidget(fmtLabel_);
  modelsCap_ = caption(QString::fromUtf8("Модели"));
  rv->addWidget(modelsCap_);
  models_ = new QLabel;
  models_->setWordWrap(true);
  rv->addWidget(models_);
  warnCap_ = caption(QString::fromUtf8("Предупреждения"));
  rv->addWidget(warnCap_);
  warn_ = new QLabel;
  warn_->setObjectName("warn");
  warn_->setWordWrap(true);
  rv->addWidget(warn_);
  rv->addStretch();
  progressLabel_ = new QLabel;
  progressLabel_->setObjectName("muted");
  progress_ = new QProgressBar;
  progress_->setRange(0, 100);
  progress_->setTextVisible(false);
  progress_->setFixedHeight(6);
  rv->addWidget(progressLabel_);
  rv->addWidget(progress_);
  goBtn_ = new QPushButton(QString::fromUtf8("Нарезать и сохранить"));
  goBtn_->setObjectName("primary");
  goBtn_->setMinimumHeight(38);
  cancelBtn_ = new QPushButton(QString::fromUtf8("Прервать"));
  cancelBtn_->setEnabled(false);
  sendBtn_ = new QPushButton(QString::fromUtf8("Отправить в ScaleX…"));
  sendBtn_->setEnabled(false);
  rv->addWidget(goBtn_);
  rv->addWidget(cancelBtn_);
  rv->addWidget(sendBtn_);
  root->addWidget(right);

  // --- wiring
  auto touched = [this] {
    if (!updating_) pullProfile();
  };
  for (auto* s : {layerH_, exposure_, bottomExposure_, lift1_, lift1Speed_, lift2_, lift2Speed_})
    connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, touched);
  for (auto* s : {bottomLayers_, transition_}) connect(s, qOverload<int>(&QSpinBox::valueChanged), this, touched);
  connect(aa_, qOverload<int>(&QComboBox::currentIndexChanged), this, touched);
  connect(slider_, &QSlider::valueChanged, this, &SlicePage::renderLayer);
  connect(browseBtn, &QPushButton::clicked, this, &SlicePage::browse);
  connect(goBtn_, &QPushButton::clicked, this, [this] { startSlice(); });
  connect(cancelBtn_, &QPushButton::clicked, this, &SlicePage::cancelSlice);
  connect(fileEdit_, &QLineEdit::textChanged, this, [this] {
    stale_ = true;
    updateButtons();
  });
  connect(sendBtn_, &QPushButton::clicked, this, &SlicePage::sendToScaleX);
  connect(profileBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (updating_ || i < 0 || i == state_->profileIndex) return;
    state_->applyProfile(i);
    stale_ = true;
    emit profileChanged();
    refresh();
  });
  connect(scene_, &Scene::changed, this, [this] {
    stale_ = true;
    updateButtons();
  });
  progress_->setObjectName("bigProgress");
  progress_->setTextVisible(true);
  progress_->setFormat("%p%");
  progress_->setFixedHeight(20);
  updateButtons();
}

void SlicePage::fillProfileBox() {
  profileBox_->clear();
  for (const NamedProfile& p : state_->profiles) profileBox_->addItem(p.name);
  profileBox_->setCurrentIndex(state_->profileIndex);
}

void SlicePage::updateButtons() {
  goBtn_->setEnabled(layerCount_ > 0 && !running_);
  cancelBtn_->setEnabled(running_);
  sendBtn_->setEnabled(canSend());
  profileBox_->setEnabled(!running_);
}

QString SlicePage::autoOutputPath() const {
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  QString dir = state_->lastDir;
  if (dir.isEmpty()) dir = QDir::homePath();
  QString name = "model";
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) {
      name = scene_->at(i).name;
      break;
    }
  return QDir(dir).filePath(name + ext);
}

// The send button works without a manual save: with no current file it slices and saves first (to the path in
// the file field, or next to the last used folder), then hands the result to slm_chitu_send.
void SlicePage::sendToScaleX() {
  if (running_) return;
  const QString file = outputFile();
  if (file.isEmpty() || !QFileInfo::exists(file) || stale_) {
    if (layerCount_ == 0) return;
    if (fileEdit_->text().isEmpty()) fileEdit_->setText(autoOutputPath());
    pendingSend_ = true;
    startSlice();
    if (!running_) pendingSend_ = false;
    return;
  }
  doSend();
}

void SlicePage::doSend() {
  const QString file = outputFile();
  if (!QFileInfo::exists(file)) return;
  if (!bridge_) {
    bridge_ = new ScaleXBridge({}, this);
    connect(bridge_, &ScaleXBridge::progress, this, [this](const QString& t) { progressLabel_->setText(t); });
    connect(bridge_, &ScaleXBridge::finished, this, [this](bool ok, const QString& msg) {
      progressLabel_->setText((ok ? QString::fromUtf8("✔ ") : QString::fromUtf8("✖ ")) + msg);
      updateButtons();
    });
  }
  sendBtn_->setEnabled(false);
  bridge_->sendFile(QFileInfo(file).absoluteFilePath());
}

// slm_chitu_send reads the original model names from "<slice name>.json" next to the slice and uses
// them for its warehouse composition panel (the same sidecar CHITUBOX's hook writes).
void SlicePage::writeSidecar(const QString& slicePath) const {
  if (sliceModels_.isEmpty()) return;
  const QFileInfo fi(slicePath);
  QFile f(fi.absolutePath() + "/" + fi.completeBaseName() + ".json");
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
  QJsonArray names;
  for (const QString& n : sliceModels_) names.append(n);
  f.write(QJsonDocument(names).toJson(QJsonDocument::Indented));
}

QString SlicePage::outputFile() const {
  QString out = fileEdit_->text();
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  if (!out.isEmpty() && !out.endsWith(ext, Qt::CaseInsensitive)) out += ext;
  return out;
}

bool SlicePage::canSend() const {
  return layerCount_ > 0 && !running_ && !(bridge_ && bridge_->busy());
}

void SlicePage::pullProfile() {
  rs::PrintProfile& p = state_->print;
  p.layerHeight = layerH_->value();
  p.bottomLayers = bottomLayers_->value();
  p.transitionLayers = transition_->value();
  p.exposure = exposure_->value();
  p.bottomExposure = bottomExposure_->value();
  p.liftHeight = p.bottomLiftHeight = lift1_->value();
  p.liftSpeed = p.bottomLiftSpeed = lift1Speed_->value();
  p.liftHeight2 = p.bottomLiftHeight2 = lift2_->value();
  p.liftSpeed2 = p.bottomLiftSpeed2 = lift2Speed_->value();
  graylevels::store(aa_, p);
  state_->save();
  stale_ = true;
  emit profileChanged();
  refresh();
}

void SlicePage::refresh() {
  updating_ = true;
  fillProfileBox();
  const rs::PrintProfile& p = state_->print;
  layerH_->setValue(p.layerHeight);
  bottomLayers_->setValue(p.bottomLayers);
  transition_->setValue(p.transitionLayers);
  exposure_->setValue(p.exposure);
  bottomExposure_->setValue(p.bottomExposure);
  lift1_->setValue(p.liftHeight);
  lift1Speed_->setValue(p.liftSpeed);
  lift2_->setValue(p.liftHeight2);
  lift2Speed_->setValue(p.liftSpeed2);
  graylevels::show(aa_, p);
  const bool ctb = state_->printer.format == rs::FileFormat::Ctb5;
  fmtLabel_->setText(ctb ? QString::fromUtf8("Формат CTB v5 · подпись и CRC · превью 367×404 px")
                         : QString::fromUtf8("Формат Goo v5.1 · MD5-контроль · превью 116 и 290 px"));
  fileEdit_->setPlaceholderText(QString("model") + state_->printer.fileExtension());
  updating_ = false;

  mesh_ = scene_->combinedWorld();
  slicer_.reset();
  layerCount_ = 0;
  if (!mesh_.empty()) {
    const rs::Box b = mesh_.bounds();
    layerCount_ = rs::MeshSlicer::layerCountFor(b.mx.z, p.layerHeight);
    slicer_ = std::make_unique<rs::MeshSlicer>(mesh_, p.layerHeight, layerCount_);
  }
  updating_ = true;
  const int cur = slider_->value();
  slider_->setRange(1, std::max(1, layerCount_));
  slider_->setValue(std::min(std::max(cur, 1), std::max(1, layerCount_)));
  updating_ = false;
  updateNumbers();
  renderLayer(slider_->value());
}

void SlicePage::updateNumbers() {
  const rs::PrintProfile& p = state_->print;
  const double secs = rs::estimateJobSeconds(p, state_->printer, layerCount_);
  double volume = 0;
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) volume += std::fabs(scene_->at(i).world.volume());
  timeCard_->setText(layerCount_ ? duration(secs) : QStringLiteral("—"));
  resinCard_->setText(layerCount_ ? QString::fromUtf8("%1 г").arg(volume / 1000.0 * state_->resin.density, 0, 'f', 1)
                                  : QStringLiteral("—"));
  volumeCard_->setText(layerCount_ ? QString::fromUtf8("%1 мл").arg(volume / 1000.0, 0, 'f', 1) : QStringLiteral("—"));
  layersCard_->setText(layerCount_ ? QString::number(layerCount_) : QStringLiteral("—"));
  QStringList names;
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) names << scene_->at(i).name;
  const ModelSummary ms = summarizeModels(names);
  modelsCap_->setText(QString::fromUtf8("МОДЕЛИ · %1").arg(names.size()));
  models_->setText(ms.text);
  models_->setToolTip(ms.tooltip);
  modelsCap_->setVisible(!names.isEmpty());
  models_->setVisible(!names.isEmpty());
  QStringList w;
  const rs::Box b = scene_->combinedBox();
  const rs::PrinterProfile& pr = state_->printer;
  if (b.valid() && (b.mn.x < -pr.sizeX / 2 || b.mx.x > pr.sizeX / 2 || b.mn.y < -pr.sizeY / 2 || b.mx.y > pr.sizeY / 2))
    w << QString::fromUtf8("Часть модели выходит за область печати и будет обрезана.");
  if (b.valid() && b.mx.z > pr.sizeZ) w << QString::fromUtf8("Модель выше рабочей высоты принтера.");
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible && scene_->at(i).lift > 0.05)
      w << QString::fromUtf8("«%1» поднята над платформой: без опор не напечатается.").arg(scene_->at(i).name);
  warn_->setText(w.join('\n'));
  warn_->setVisible(!w.isEmpty());
  warnCap_->setVisible(!w.isEmpty());
  updateButtons();  // the send button is available as soon as there is something to slice
}

void SlicePage::keyPressEvent(QKeyEvent* e) {
  int step = 0;
  switch (e->key()) {
    case Qt::Key_Up: step = 1; break;
    case Qt::Key_Down: step = -1; break;
    case Qt::Key_PageUp: step = 10; break;
    case Qt::Key_PageDown: step = -10; break;
    default: break;
  }
  if (step == 0) {
    QWidget::keyPressEvent(e);
    return;
  }
  slider_->setValue(std::clamp(slider_->value() + step, slider_->minimum(), slider_->maximum()));
}

void SlicePage::renderLayer(int layer1) {
  if (updating_) return;
  const rs::PrinterProfile& pr = state_->printer;
  if (!slicer_ || layerCount_ == 0) {
    view_->setImage(QImage());
    layerInfo_->clear();
    areaInfo_->clear();
    return;
  }
  const int idx = std::clamp(layer1, 1, layerCount_) - 1;
  std::vector<rs::Contour> cs;
  slicer_->slice(idx, cs);
  rs::RasterSpec spec;
  spec.width = std::max(1000, std::min(3000, pr.xres));  // enough pixels to look at an enlarged layer
  spec.pxPerMmX = spec.width / pr.sizeX;
  spec.pxPerMmY = spec.pxPerMmX;
  spec.height = static_cast<int>(std::lround(pr.sizeY * spec.pxPerMmY));
  spec.partitions = 1;
  spec.maxLevel = 255;
  spec.aa = state_->print.antiAlias;  // the gray edges the printer will get
  spec.grayLevels = state_->print.grayLevels;
  spec.flipX = pr.flipImageX;
  spec.flipY = pr.flipImageY;
  std::vector<uint8_t> bmp;
  const uint64_t area = rs::rasterizeToBitmap(cs, spec, bmp);
  QImage img(spec.width, spec.height, QImage::Format_Grayscale8);
  for (int y = 0; y < spec.height; ++y) std::memcpy(img.scanLine(y), &bmp[static_cast<size_t>(y) * spec.width], static_cast<size_t>(spec.width));
  view_->setImage(img);
  const double z = (idx + 1) * state_->print.layerHeight;
  layerInfo_->setText(QString::fromUtf8("Слой %1 / %2 · Z %3 мм").arg(idx + 1).arg(layerCount_).arg(z, 0, 'f', 2));
  const double mm2 = static_cast<double>(area) / 255.0 / (spec.pxPerMmX * spec.pxPerMmY);
  areaInfo_->setText(QString::fromUtf8("Площадь слоя: %1 мм² · контуров: %2 · экспозиция слоя: %3 с")
                         .arg(mm2, 0, 'f', 0)
                         .arg(cs.size())
                         .arg(rs::layerParams(state_->print, idx).exposure, 0, 'f', 2));
}

void SlicePage::browse() {
  QString start = fileEdit_->text();
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  const QString model = "model" + ext;
  if (start.isEmpty()) start = state_->lastDir.isEmpty() ? model : state_->lastDir + "/" + model;
  const QString p = QFileDialog::getSaveFileName(this, QString::fromUtf8("Сохранить слайс"), start,
                                                 QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext));
  if (!p.isEmpty()) fileEdit_->setText(p);
}

void SlicePage::startSlice() {
  if (running_ || layerCount_ == 0) return;
  if (fileEdit_->text().isEmpty()) browse();
  if (fileEdit_->text().isEmpty()) return;
  const QString out = outputFile();

  sliceModels_.clear();
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) sliceModels_ << scene_->at(i).fileName;

  rs::SliceJobInput in;
  in.mesh = mesh_;
  in.printer = state_->printer;
  in.print = state_->print;
  in.resin = state_->resin;
  ctl_ = std::make_unique<rs::JobControl>();
  ctl_->progress = [this](int done, int total) {
    QMetaObject::invokeMethod(
        this,
        [this, done, total] {
          const double elapsed = sliceTimer_.elapsed() / 1000.0;
          const double left = done > 0 ? elapsed * (total - done) / done : 0.0;
          progress_->setValue(100 * done / std::max(1, total));
          progressLabel_->setText(
              QString::fromUtf8("Слой %1 из %2 · прошло %3 · осталось ≈ %4")
                  .arg(done)
                  .arg(total)
                  .arg(clockText(elapsed), done > 0 ? clockText(left) : QString::fromUtf8("…")));
          emit progressChanged(done, total, elapsed);
        },
        Qt::QueuedConnection);
  };
  running_ = true;
  sliceTimer_.start();
  progress_->setValue(0);
  updateButtons();
  emit busyChanged(true);
  if (worker_.joinable()) worker_.join();
  worker_ = std::thread([this, in, out] {
    const auto t0 = std::chrono::steady_clock::now();
    rs::SliceReport rep;
    std::string err;
    const bool ok = rs::sliceToGoo(in, out.toStdString(), ctl_.get(), &rep, err);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    QStringList warnings;
    for (const std::string& w : rep.warnings) warnings << QString::fromStdString(w);
    QMetaObject::invokeMethod(
        this,
        [this, ok, secs, layers = rep.layerCount, grams = rep.grams, warnings, e = QString::fromStdString(err)] {
          onDone(ok, secs, layers, grams, warnings, e);
        },
        Qt::QueuedConnection);
  });
}

void SlicePage::cancelSlice() {
  if (ctl_) ctl_->cancel = true;
}

void SlicePage::onDone(bool ok, double secs, int layers, double grams, const QStringList& warnings, const QString& err) {
  if (worker_.joinable()) worker_.join();
  running_ = false;
  QString msg;
  if (ok) {
    progress_->setValue(100);
    msg = QString::fromUtf8("✔ Готово: %1 слоёв, %2 г смолы, за %3\n%4")
              .arg(layers)
              .arg(grams, 0, 'f', 1)
              .arg(clockText(secs), QDir::toNativeSeparators(outputFile()));
    if (!warnings.isEmpty()) msg += "\n" + warnings.join('\n');
    state_->lastDir = QFileInfo(fileEdit_->text()).absolutePath();
    state_->save();
    writeSidecar(outputFile());
    stale_ = false;
  } else {
    progress_->setValue(0);
    msg = err == "cancelled" ? QString::fromUtf8("Нарезка прервана") : QString::fromUtf8("✖ Ошибка: ") + err;
  }
  progressLabel_->setText(msg);
  updateButtons();
  emit busyChanged(false);
  const bool send = pendingSend_ && ok;
  pendingSend_ = false;
  emit finished(ok, msg);
  if (send) doSend();  // the send button was pressed before the file existed
}
