#include "SlicePage.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "PrinterDialog.h"
#include "SendDialog.h"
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

QString duration(double secs) {
  const int m = static_cast<int>(secs / 60.0 + 0.5);
  return m >= 60 ? QString::fromUtf8("%1 ч %2 мин").arg(m / 60).arg(m % 60) : QString::fromUtf8("%1 мин").arg(m);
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
  lift1Speed_ = dspin(1, 1000, 10, 0);
  lift2_ = dspin(0, 100, 0.5, 2);
  lift2Speed_ = dspin(1, 1000, 10, 0);
  aa_ = new QComboBox;
  aa_->addItem(QString::fromUtf8("выкл"), 1);
  aa_->addItem("2x", 2);
  aa_->addItem("4x", 4);
  aa_->addItem("8x", 8);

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
  auto* note = new QLabel(QString::fromUtf8("Режим «выкл» повторяет файл родного слайсера побайтно. "
                                            "Сглаживание пока не проверено на принтере."));
  note->setObjectName("muted");
  note->setWordWrap(true);
  lv->addWidget(note);
  lv->addStretch();
  auto* printerBtn = new QPushButton(QString::fromUtf8("Параметры принтера…"));
  connect(printerBtn, &QPushButton::clicked, this, [this] {
    PrinterDialog dlg(*state_, this);
    if (dlg.exec() == QDialog::Accepted) {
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
  auto* fmt = new QLabel(QString::fromUtf8("Формат Goo v5.1 · MD5-контроль · превью 116 и 290 px"));
  fmt->setObjectName("muted");
  fmt->setWordWrap(true);
  rv->addWidget(fmt);
  rv->addWidget(caption(QString::fromUtf8("Предупреждения")));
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
  sendBtn_ = new QPushButton(QString::fromUtf8("Отправить на принтер…"));
  sendBtn_->setEnabled(false);
  sendBtn_->setToolTip(QString::fromUtf8("Доступно, когда файл .goo уже сохранён"));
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
  connect(fileEdit_, &QLineEdit::textChanged, this, [this] { sendBtn_->setEnabled(QFileInfo::exists(outputFile())); });
  connect(sendBtn_, &QPushButton::clicked, this, [this] {
    SendDialog dlg(outputFile(), this);
    dlg.exec();
  });
}

QString SlicePage::outputFile() const {
  QString out = fileEdit_->text();
  if (!out.isEmpty() && !out.endsWith(".goo", Qt::CaseInsensitive)) out += ".goo";
  return out;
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
  p.antiAlias = aa_->currentData().toInt();
  state_->save();
  emit profileChanged();
  refresh();
}

void SlicePage::refresh() {
  updating_ = true;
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
  aa_->setCurrentIndex(std::max(0, aa_->findData(p.antiAlias)));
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
  double secs = 0;
  for (int i = 0; i < layerCount_; ++i) secs += rs::estimateLayerSeconds(rs::layerParams(p, i));
  double volume = 0;
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) volume += std::fabs(scene_->at(i).world.volume());
  timeCard_->setText(layerCount_ ? duration(secs) : QStringLiteral("—"));
  resinCard_->setText(layerCount_ ? QString::fromUtf8("%1 г").arg(volume / 1000.0 * state_->resin.density, 0, 'f', 1)
                                  : QStringLiteral("—"));
  volumeCard_->setText(layerCount_ ? QString::fromUtf8("%1 мл").arg(volume / 1000.0, 0, 'f', 1) : QStringLiteral("—"));
  layersCard_->setText(layerCount_ ? QString::number(layerCount_) : QStringLiteral("—"));
  QStringList w;
  const rs::Box b = scene_->combinedBox();
  const rs::PrinterProfile& pr = state_->printer;
  if (b.valid() && (b.mn.x < -pr.sizeX / 2 || b.mx.x > pr.sizeX / 2 || b.mn.y < -pr.sizeY / 2 || b.mx.y > pr.sizeY / 2))
    w << QString::fromUtf8("Часть модели выходит за область печати и будет обрезана.");
  if (b.valid() && b.mx.z > pr.sizeZ) w << QString::fromUtf8("Модель выше рабочей высоты принтера.");
  w << QString::fromUtf8("Опоры пока не генерируются: нависания могут не пропечататься.");
  warn_->setText(w.join('\n'));
  goBtn_->setEnabled(layerCount_ > 0 && !running_);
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
  spec.width = 1000;
  spec.pxPerMmX = spec.width / pr.sizeX;
  spec.pxPerMmY = spec.pxPerMmX;
  spec.height = static_cast<int>(std::lround(pr.sizeY * spec.pxPerMmY));
  spec.partitions = 1;
  spec.maxLevel = 255;
  spec.aa = 1;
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
  if (start.isEmpty()) start = state_->lastDir.isEmpty() ? QStringLiteral("model.goo") : state_->lastDir + "/model.goo";
  const QString p = QFileDialog::getSaveFileName(this, QString::fromUtf8("Сохранить слайс"), start, "Goo (*.goo)");
  if (!p.isEmpty()) fileEdit_->setText(p);
}

void SlicePage::startSlice() {
  if (running_ || layerCount_ == 0) return;
  if (fileEdit_->text().isEmpty()) browse();
  if (fileEdit_->text().isEmpty()) return;
  QString out = fileEdit_->text();
  if (!out.endsWith(".goo", Qt::CaseInsensitive)) out += ".goo";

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
          progress_->setValue(100 * done / std::max(1, total));
          progressLabel_->setText(QString::fromUtf8("Слои %1 / %2").arg(done).arg(total));
        },
        Qt::QueuedConnection);
  };
  running_ = true;
  goBtn_->setEnabled(false);
  cancelBtn_->setEnabled(true);
  progress_->setValue(0);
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
  cancelBtn_->setEnabled(false);
  goBtn_->setEnabled(layerCount_ > 0);
  QString msg;
  if (ok) {
    progress_->setValue(100);
    msg = QString::fromUtf8("Готово: %1 слоёв, %2 г смолы, %3 с").arg(layers).arg(grams, 0, 'f', 1).arg(secs, 0, 'f', 1);
    if (!warnings.isEmpty()) msg += "\n" + warnings.join('\n');
    state_->lastDir = QFileInfo(fileEdit_->text()).absolutePath();
    state_->save();
    sendBtn_->setEnabled(QFileInfo::exists(outputFile()));
  } else {
    progress_->setValue(0);
    msg = err == "cancelled" ? QString::fromUtf8("Нарезка прервана") : QString::fromUtf8("Ошибка: ") + err;
  }
  progressLabel_->setText(msg);
  emit finished(ok, msg);
}
