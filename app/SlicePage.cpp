#include "SlicePage.h"
#include "Lang.h"
#include "Profile.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QListWidget>
#include <QMap>
#include <QMessageBox>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>
#include <cstring>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include "GrayLevels.h"
#include "GrayScaleBar.h"
#include "PrinterDialog.h"
#include "ChituLink.h"
#include "ScaleXCore.h"
#include "Settings.h"
#include "ScaleXSendWindow.h"
#include "ThemeColors.h"
#include "rs/raster.h"

#include <QPainter>
#include <QPainterPath>

// The film load of every layer of the last slice: a line over the layers (bottom to top, left to right), the limit
// of the film dashed, the layer shown by the slider marked with its load.
class FilmLoadChart : public QWidget {
 public:
  FilmLoadChart() {
    setMinimumHeight(kHeight);
    setToolTip(lang::tr("slice.filmGraph.tip"));
  }
  void set(std::vector<float> kgf, double limit) {
    kgf_ = std::move(kgf);
    limit_ = limit;
    update();
  }
  void setCurrent(int layer) {  // 0-based, the layer the preview shows
    current_ = layer;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    if (kgf_.empty()) return;
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(kMargin, kMargin, -kMargin, -kMargin - kLabel);
    // scaled to the peak, so the shape shows; the limit joins in once the peak comes near it
    const float peak = *std::max_element(kgf_.begin(), kgf_.end());
    const bool showLimit = limit_ > 0 && peak >= kLimitShare * limit_;
    const float top = std::max(showLimit ? std::max(peak, static_cast<float>(limit_)) : peak, 1e-3f) * 1.15f;
    auto at = [&](size_t i, float v) {
      const double x = r.left() + r.width() * (kgf_.size() > 1 ? static_cast<double>(i) / (kgf_.size() - 1) : 0.5);
      return QPointF(x, r.bottom() - r.height() * v / std::max(top, 1e-6f));
    };
    g.fillRect(r, theme::neutral(QColor(0x26, 0x28, 0x2c)));
    QPainterPath line;
    // one point per pixel column at most: the heaviest layer in it, so a thin spike is never lost
    const size_t step = std::max<size_t>(1, kgf_.size() / static_cast<size_t>(std::max(1.0, r.width())));
    for (size_t i = 0; i < kgf_.size(); i += step) {
      float v = 0;
      for (size_t k = i; k < std::min(kgf_.size(), i + step); ++k) v = std::max(v, kgf_[k]);
      i == 0 ? line.moveTo(at(i, v)) : line.lineTo(at(i, v));
    }
    g.setPen(QPen(theme::accentShade("accentCurve"), 1.5));
    g.drawPath(line);
    if (showLimit) {
      g.setPen(QPen(QColor(0xe5, 0x53, 0x4b), 1, Qt::DashLine));
      const double ly = at(0, static_cast<float>(limit_)).y();
      g.drawLine(QPointF(r.left(), ly), QPointF(r.right(), ly));
    }
    g.setPen(theme::neutral(QColor(0x9a, 0xa0, 0xa8)));
    if (current_ >= 0 && static_cast<size_t>(current_) < kgf_.size()) {
      const float v = kgf_[static_cast<size_t>(current_)];
      const QPointF p = at(static_cast<size_t>(current_), v);
      g.setPen(QPen(theme::neutral(QColor(0x9a, 0xa0, 0xa8)), 1, Qt::DotLine));
      g.drawLine(QPointF(p.x(), r.top()), QPointF(p.x(), r.bottom()));
      g.setPen(Qt::NoPen);
      g.setBrush(v > limit_ ? QColor(0xe5, 0x53, 0x4b) : theme::neutral(QColor(0xf3, 0xf5, 0xf8)));
      g.drawEllipse(p, 3.5, 3.5);
      g.setPen(theme::neutral(QColor(0x9a, 0xa0, 0xa8)));
      g.drawText(r.adjusted(4, 2, 0, 0), Qt::AlignLeft | Qt::AlignTop,
                 lang::tr("slice.graphPoint").arg(current_ + 1).arg(v, 0, 'f', 2));
    }
    const QRectF labels(r.left(), r.bottom() + 2, r.width(), kLabel);
    g.drawText(labels, Qt::AlignLeft | Qt::AlignVCenter, lang::tr("slice.graphFirst"));
    g.drawText(labels, Qt::AlignRight | Qt::AlignVCenter, lang::tr("slice.graphLayer").arg(kgf_.size()));
    g.drawText(r.adjusted(0, 2, -4, 0), Qt::AlignRight | Qt::AlignTop, lang::tr("unit.kgfValue").arg(top, 0, 'f', 1));
  }

 private:
  static constexpr int kHeight = 120, kMargin = 2, kLabel = 16;
  static constexpr double kLimitShare = 0.5;  // the peak at half the limit or more: the limit is drawn too
  std::vector<float> kgf_;
  double limit_ = 0;
  int current_ = -1;
};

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
  return m >= 60 ? lang::tr("unit.hoursMinutes").arg(m / 60).arg(m % 60) : lang::tr("unit.minutes").arg(m);
}

// The models on the plate, one line per file name with the number of copies ("WM-35041W_LA ×1"), by name.
QString listModels(const QStringList& names) {
  QMap<QString, int> counts;
  for (const QString& n : names) ++counts[n];
  QStringList lines;
  for (auto it = counts.cbegin(); it != counts.cend(); ++it)
    lines << QString::fromUtf8("%1 ×%2").arg(it.key()).arg(it.value());
  return lines.join('\n');
}

}  // namespace

SlicePage::SlicePage(Scene* scene, AppState* state, QWidget* parent) : QWidget(parent), scene_(scene), state_(state) {
  buildUi();
  // slices for sending left behind by an earlier run
  sx::removeOldTempFolders(appSettings().value("scalex/tempHours", sx::kTempKeepHours).toInt());
}

SlicePage::~SlicePage() {
  if (ctl_) ctl_->cancel = true;
  if (worker_.joinable()) worker_.join();
  if (islandCtl_) islandCtl_->cancel = true;
  if (islandWorker_.joinable()) islandWorker_.join();
  // the slices made only for sending go with the program (a file still being uploaded stays until the next start)
  QStringList dirs = tempUsers_.keys();
  if (!tempFolder_.isEmpty()) dirs << tempFolder_;
  for (const QString& d : dirs) QDir(d).removeRecursively();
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
  grayBar_ = new GrayScaleBar;
  grayBar_->setToolTip(lang::tr("slice.edgeLight.tip"));
  pwm_ = new QSpinBox;
  bottomPwm_ = new QSpinBox;
  for (QSpinBox* s : {pwm_, bottomPwm_}) {
    s->setRange(1, 255);
    s->setToolTip(lang::tr("slice.pwm.tip"));
  }
  contourOffset_ = dspin(-1, 1, 0.01, 2);
  contourOffset_->setToolTip(lang::tr("slice.edgeShift.tip"));
  footShrink_ = dspin(0, 1, 0.01, 2);
  footShrink_->setToolTip(lang::tr("slice.elephantFoot.tip"));
  footFade_ = new QSpinBox;
  footFade_->setRange(0, 100);
  footFade_->setToolTip(lang::tr("slice.fade.tip"));

  lv->addWidget(caption(lang::tr("profile.print")));
  profileBox_ = new QComboBox;
  lv->addWidget(profileBox_);
  lv->addWidget(caption(lang::tr("printerDialog.layers")));
  auto* f1 = new QFormLayout;
  f1->addRow(lang::tr("slice.layerHeight"), layerH_);
  f1->addRow(lang::tr("printerDialog.bottomLayers"), bottomLayers_);
  f1->addRow(lang::tr("printerDialog.transitionLayers"), transition_);
  lv->addLayout(f1);
  lv->addWidget(caption(lang::tr("slice.exposure")));
  auto* f2 = new QFormLayout;
  f2->addRow(lang::tr("printerDialog.normalLayers"), exposure_);
  f2->addRow(lang::tr("param.bottomLayers.title"), bottomExposure_);
  f2->addRow(lang::tr("slice.pwmNormal"), pwm_);
  f2->addRow(lang::tr("slice.pwmBottom"), bottomPwm_);
  lv->addLayout(f2);
  lv->addWidget(caption(lang::tr("slice.movement")));
  auto* f3 = new QFormLayout;
  f3->addRow(lang::tr("slice.lift1"), lift1_);
  f3->addRow(lang::tr("printerDialog.speed1"), lift1Speed_);
  f3->addRow(lang::tr("slice.lift2"), lift2_);
  f3->addRow(lang::tr("printerDialog.speed2"), lift2Speed_);
  lv->addLayout(f3);
  lv->addWidget(caption(lang::tr("slice.image")));
  auto* f4 = new QFormLayout;
  f4->addRow(lang::tr("param.aa.title"), aa_);
  f4->addRow("Gray Scale Level", grayBar_);
  lv->addLayout(f4);
  auto showEdge = [this, f4] {  // the gray scale range only while it is chosen
    const bool on = aa_->currentData().toInt() == graylevels::kGrayScale;
    f4->setRowVisible(grayBar_, on);
  };
  connect(aa_, qOverload<int>(&QComboBox::currentIndexChanged), this, showEdge);
  showEdge();
  lv->addWidget(caption(lang::tr("slice.compensation")));
  auto* f5 = new QFormLayout;
  f5->addRow(lang::tr("slice.allEdges"), contourOffset_);
  f5->addRow(lang::tr("slice.elephantFoot"), footShrink_);
  f5->addRow(lang::tr("slice.fade"), footFade_);
  lv->addLayout(f5);
  lv->addStretch();
  auto* printerBtn = new QPushButton(lang::tr("slice.allParams"));
  connect(printerBtn, &QPushButton::clicked, this, [this] {
    PrinterDialog dlg(*state_, this);
    if (dlg.exec() == QDialog::Accepted) {
      stale_ = true;
      dropIslands();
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
  // which plate is previewed and sliced (shown when the project has more than one)
  plateBox_ = new QComboBox;
  rv->addWidget(plateBox_);
  rv->addWidget(caption(lang::tr("slice.result")));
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
  rv->addWidget(caption(lang::tr("slice.filmLoad")));
  loadInfo_ = new QLabel(lang::tr("slice.afterSlicing"));
  loadInfo_->setWordWrap(true);
  rv->addWidget(loadInfo_);
  loadChart_ = new FilmLoadChart;
  rv->addWidget(loadChart_);
  rv->addWidget(caption(lang::tr("slice.islands")));
  islandsBtn_ = new QPushButton(lang::tr("slice.islands.find"));
  islandsBtn_->setToolTip(lang::tr("slice.islands.find.tip"));
  rv->addWidget(islandsBtn_);
  islandsInfo_ = new QLabel;
  islandsInfo_->setObjectName("muted");
  islandsInfo_->setWordWrap(true);
  islandsInfo_->hide();
  rv->addWidget(islandsInfo_);
  islandsList_ = new QListWidget;
  islandsList_->setMaximumHeight(150);
  islandsList_->hide();
  rv->addWidget(islandsList_);
  modelsCap_ = caption(lang::tr("slice.models"));
  rv->addWidget(modelsCap_);
  warnCap_ = caption(lang::tr("slice.warnings"));
  warn_ = new QLabel;
  warn_->setObjectName("warn");
  warn_->setWordWrap(true);
  // a full plate lists dozens of files: the list scrolls in the free space above the buttons
  models_ = new QLabel;
  models_->setWordWrap(true);
  models_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  models_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  modelsBox_ = new QScrollArea;
  modelsBox_->setWidget(models_);
  modelsBox_->setWidgetResizable(true);
  modelsBox_->setFrameShape(QFrame::NoFrame);
  modelsBox_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  modelsBox_->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }");
  rv->addWidget(modelsBox_, 1);
  rv->addWidget(warnCap_);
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
  goBtn_ = new QPushButton(lang::tr("slice.sliceAndSave"));
  goBtn_->setObjectName("primary");
  goBtn_->setMinimumHeight(38);
  previewBtn_ = new QPushButton(lang::tr("slice.button"));
  previewBtn_->setToolTip(lang::tr("slice.button.tip"));
  cancelBtn_ = new QPushButton(lang::tr("common.abort"));
  cancelBtn_->setEnabled(false);
  sendBtn_ = new QPushButton(lang::tr("slice.networkSend"));
  sendBtn_->setEnabled(false);
  allBtn_ = new QPushButton(lang::tr("slice.allPlates"));
  allBtn_->setToolTip(lang::tr("slice.allPlates.tip"));
  rv->addWidget(goBtn_);
  rv->addWidget(allBtn_);
  rv->addWidget(previewBtn_);  // one place for both: "slice without saving" while idle, "stop" while a job runs
  rv->addWidget(cancelBtn_);
  rv->addWidget(sendBtn_);
  showManager();  // once the button has its place: shown without one it would be a window
  root->addWidget(right);

  // --- wiring
  auto touched = [this] {
    if (!updating_) pullProfile();
  };
  for (auto* s : {layerH_, exposure_, bottomExposure_, lift1_, lift1Speed_, lift2_, lift2Speed_, contourOffset_, footShrink_})
    connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, touched);
  for (auto* s : {bottomLayers_, transition_, footFade_, pwm_, bottomPwm_})
    connect(s, qOverload<int>(&QSpinBox::valueChanged), this, touched);
  grayBar_->changed = touched;
  connect(aa_, qOverload<int>(&QComboBox::currentIndexChanged), this, touched);
  connect(slider_, &QSlider::valueChanged, this, &SlicePage::renderLayer);
  connect(islandsBtn_, &QPushButton::clicked, this, &SlicePage::findIslands);
  // an island picked in the list (by mouse or keys, or clicked again after the slider moved): its layer is shown
  auto pickIsland = [this](QListWidgetItem* item) {
    if (!item || !item->data(Qt::UserRole).isValid()) return;
    const int i = item->data(Qt::UserRole).toInt();
    if (i < 0 || static_cast<size_t>(i) >= islands_.size()) return;
    pickedIsland_ = i;
    const int layer1 = islands_[static_cast<size_t>(i)].layer + 1;
    if (slider_->value() == layer1) renderLayer(layer1);
    else slider_->setValue(layer1);
  };
  connect(islandsList_, &QListWidget::currentItemChanged, this, pickIsland);
  connect(islandsList_, &QListWidget::itemClicked, this, pickIsland);
  connect(goBtn_, &QPushButton::clicked, this, [this] {
    if (!running_ && layerCount_ > 0 && chooseOutput()) startSlice();
  });
  connect(cancelBtn_, &QPushButton::clicked, this, &SlicePage::cancelSlice);
  connect(previewBtn_, &QPushButton::clicked, this, &SlicePage::sliceWithoutSaving);
  connect(allBtn_, &QPushButton::clicked, this, &SlicePage::sliceAllPlates);
  connect(plateBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (!updating_ && i >= 0 && !running_) scene_->setCurrentPlate(i);
  });
  connect(scene_, &Scene::platesChanged, this, [this] {
    meshDirty_ = true;  // another plate shown
    dropIslands();
    fillPlateBox();
    if (isVisible()) refresh();
  });
  // a job of "slice all plates" ends: the next plate, or the summary
  connect(this, &SlicePage::finished, this, [this](bool ok, const QString&) {
    if (!allActive_) return;
    allDone_ << (ok ? QString::fromUtf8("✔ ") + QDir::toNativeSeparators(outputFile())
                    : lang::tr("slice.plateFailed").arg(scene_->plateName(scene_->currentPlate())));
    if (ok) ++allOk_;
    if (ok && !allQueue_.empty()) {
      QTimer::singleShot(0, this, &SlicePage::nextPlateJob);
      return;
    }
    allQueue_.clear();
    allActive_ = false;
    progressLabel_->setText(lang::tr("slice.platesDone").arg(allOk_) + allDone_.join('\n'));
    updateButtons();
  });
  fillPlateBox();
  connect(sendBtn_, &QPushButton::clicked, this, &SlicePage::sendToManager);
  connect(profileBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (updating_ || i < 0 || i == state_->profileIndex) return;
    state_->applyProfile(i);
    stale_ = true;
    emit profileChanged();
    refresh();
  });
  connect(scene_, &Scene::changed, this, [this] {
    stale_ = true;
    meshDirty_ = true;
    dropIslands();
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
  const bool chain = allActive_;
  goBtn_->setEnabled(layerCount_ > 0 && !running_ && !chain);
  allBtn_->setEnabled(!running_ && !chain);
  cancelBtn_->setEnabled(running_);
  cancelBtn_->setVisible(running_);
  previewBtn_->setVisible(!running_);
  previewBtn_->setEnabled(layerCount_ > 0 && !chain);
  sendBtn_->setEnabled(canSend() && !chain);
  profileBox_->setEnabled(!running_ && !chain);
  plateBox_->setEnabled(!running_ && !chain);
  showLoad();
}

void SlicePage::showLoad() {
  const rs::PrinterProfile& pr = state_->printer;
  loadInfo_->setToolTip(lang::tr("slice.allowedLoad").arg(pr.filmLimitKgf, 0, 'f', 1));
  if (const rs::SliceReport* l = filmLoad())
    loadInfo_->setText(lang::tr("slice.maxLoad")
                           .arg(l->peakKgf, 0, 'f', 1)
                           .arg(l->peakLayer + 1)
                           .arg(l->peakAreaMm2 / 100, 0, 'f', 1)
                           .arg(pr.film == rs::FilmType::Acf ? "ACF" : "NFEP"));
  else if (estKgf_ >= 0)
    loadInfo_->setText(lang::tr("slice.loadEstimate").arg(estKgf_, 0, 'f', 1).arg(estLayer_ + 1));
  else
    loadInfo_->setText(running_ ? lang::tr("common.calculating") : lang::tr("slice.afterSlicing"));
}

void SlicePage::fillPlateBox() {
  updating_ = true;
  plateBox_->clear();
  for (int p = 0; p < scene_->plateCount(); ++p)
    plateBox_->addItem(lang::tr("plate.title").arg(scene_->plateName(p)).arg(scene_->plateModelCount(p)));
  plateBox_->setCurrentIndex(scene_->currentPlate());
  updating_ = false;
  const bool many = scene_->plateCount() > 1;
  plateBox_->setVisible(many);
  allBtn_->setVisible(many);
}

// Slices every plate that has models into its own file, one after another: the save dialog names the set and
// the plates get "_1", "_2"… after that name.
void SlicePage::sliceAllPlates() {
  if (running_ || allActive_) return;
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  QString first = "model";
  int models = 0;
  for (int p = 0; p < scene_->plateCount() && first == "model"; ++p) {
    first = scene_->plateModelNames(p).value(0, first);
    models = scene_->plateModelNames(p).size();
  }
  const QString name = state_->outputName(first, models);
  const QString p = QFileDialog::getSaveFileName(this, lang::tr("slice.savePlates"), QDir(state_->outputDir()).filePath(name + ext),
                                                 QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext));
  if (!p.isEmpty()) sliceAllPlatesTo(p);
}

void SlicePage::sliceAllPlatesTo(const QString& path) {
  if (running_ || allActive_) return;
  std::vector<int> plates;
  for (int p = 0; p < scene_->plateCount(); ++p)
    if (!scene_->plateModelNames(p).isEmpty()) plates.push_back(p);
  if (plates.empty()) return;
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  const QFileInfo fi(path);
  allBase_ = fi.absolutePath() + "/" + (fi.suffix().compare(ext.mid(1), Qt::CaseInsensitive) == 0 ? fi.completeBaseName() : fi.fileName());
  allQueue_ = plates;
  allDone_.clear();
  allOk_ = 0;
  allActive_ = true;
  nextPlateJob();
}

void SlicePage::nextPlateJob() {
  if (allQueue_.empty()) return;
  const int p = allQueue_.front();
  allQueue_.erase(allQueue_.begin());
  scene_->setCurrentPlate(p);
  refresh();
  setOutputPath(QString("%1_%2%3").arg(allBase_).arg(p + 1).arg(QString::fromLatin1(state_->printer.fileExtension())));
  startSlice();
  if (!running_) {  // nothing to slice after all
    allQueue_.clear();
    allActive_ = false;
    updateButtons();
  }
}

QString SlicePage::autoOutputPath() const {
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  QString model = "model";
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) {
      model = scene_->at(i).name;
      break;
    }
  QString name = state_->outputName(model, scene_->plateModelNames(scene_->currentPlate()).size());
  if (scene_->plateCount() > 1) name += QString("_%1").arg(scene_->currentPlate() + 1);  // one file per plate
  return QDir(state_->outputDir()).filePath(name + ext);
}

// A slice into a new temporary folder, nothing saved: the summary and the film load fill in, and sending to ScaleX
// afterwards takes this file instead of slicing again.
void SlicePage::sliceWithoutSaving() {
  if (running_ || layerCount_ == 0) return;
  const QString old = tempFolder_;
  tempFolder_ = sx::newTempFolder();
  releaseTempFolder(old);
  runJob(tempFolder_ + "/" + QFileInfo(autoOutputPath()).fileName(), true);
}

// The send button works without a manual save: the last slice when nothing changed since, otherwise a new one
// in the temporary folder; then the window of the print manager for it.
void SlicePage::sendToManager() {
  if (sx::manager() == sx::Manager::None) return;
  if (running_) {  // the slice of this scene is already being made (opening the tab starts it): no second one
    pendingSend_ = true;
    return;
  }
  if (!lastFile_.isEmpty() && !stale_ && QFileInfo::exists(lastFile_)) {
    openSendWindow();
    return;
  }
  if (layerCount_ == 0) return;
  const QString old = tempFolder_;
  tempFolder_ = sx::newTempFolder();
  releaseTempFolder(old);
  pendingSend_ = true;
  runJob(tempFolder_ + "/" + QFileInfo(autoOutputPath()).fileName(), true);
  if (!running_) pendingSend_ = false;
}

void SlicePage::showManager() {
  sendBtn_->setVisible(sx::manager() != sx::Manager::None);
}

// ChituManager asks for the file whenever the user sends from its window, the site of the manager reads it once it has
// opened: a temporary one waits for the next send.
void SlicePage::keepHandedFile() {
  const QString old = std::exchange(handedFolder_, sx::isTempFile(lastFile_) ? QFileInfo(lastFile_).absolutePath() : QString());
  if (!handedFolder_.isEmpty()) ++tempUsers_[handedFolder_];
  if (!old.isEmpty() && --tempUsers_[old] <= 0) releaseTempFolder(old);
}

void SlicePage::sendToChitu() {
  if (!chitu_) {
    chitu_ = new ChituLink(this);
    chitu_->status = [this](const QString& text) { progressLabel_->setText(text); };
    chitu_->failed = [this](const QString& reason) {
      progressLabel_->setText(QString::fromUtf8("✖ ") + reason);
      QMessageBox::warning(this, QStringLiteral("ChituManager"), reason);
    };
  }
  keepHandedFile();
  chitu_->send({lastFile_, QFileInfo(sx::defaultUploadName(lastModels_, lastFile_)).completeBaseName(), lastMachine_,
                state_->printer.xres, state_->printer.yres});
}

void SlicePage::openSendWindow() {
  if (sx::manager() == sx::Manager::Chitu) return sendToChitu();
  if (sx::managerWindow()) {
    keepHandedFile();
    emit openInManager(lastFile_, sx::defaultUploadName(lastModels_, lastFile_), lastModels_);
    return;
  }
  // no owner: an owned window gets no button of its own in the Windows taskbar; the main window closes it (closeEvent)
  auto* w = new ScaleXSendWindow({lastFile_, sx::defaultUploadName(lastModels_, lastFile_), lastModels_, lastMachine_});
  connect(this, &QObject::destroyed, w, [w] { delete w; });
  if (sx::isTempFile(lastFile_)) {
    const QString dir = QFileInfo(lastFile_).absolutePath();
    ++tempUsers_[dir];
    connect(w, &QObject::destroyed, this, [this, dir] {
      if (--tempUsers_[dir] <= 0) releaseTempFolder(dir);
    });
  }
  if (window()->testAttribute(Qt::WA_ShowWithoutActivating)) {  // a scripted run: off screen, no focus taken
    w->setAttribute(Qt::WA_ShowWithoutActivating);
    w->move(window()->pos());
    w->show();
    return;
  }
  w->show();
  w->raise();
  w->activateWindow();
  progressLabel_->setText(lang::tr("slice.sendOpened") + QFileInfo(lastFile_).fileName());
}

void SlicePage::releaseTempFolder(const QString& dir) {
  if (dir.isEmpty() || tempUsers_.value(dir) > 0 || dir == tempFolder_) return;
  tempUsers_.remove(dir);
  QDir(dir).removeRecursively();
}

// The original model names in "<slice name>.json" next to a saved slice, the sidecar CHITUBOX's hook writes:
// slm_chitu_send reads it for its warehouse composition when such a file is sent from there.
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
  QString out = outPath_;
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  if (!out.isEmpty() && !out.endsWith(ext, Qt::CaseInsensitive)) out += ext;
  return out;
}

bool SlicePage::canSend() const { return layerCount_ > 0; }  // while a job runs: its file is sent when it is done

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
  p.grayScaleMin = grayBar_->from();
  p.grayScaleMax = grayBar_->to();
  p.pwm = pwm_->value();
  p.bottomPwm = bottomPwm_->value();
  p.contourOffset = contourOffset_->value();
  p.footShrink = footShrink_->value();
  p.footFade = footFade_->value();
  dropIslands();
  state_->save();
  stale_ = true;
  emit profileChanged();
  refresh();
}

void SlicePage::refresh() {
  fillPlateBox();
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
  grayBar_->setValues(p.grayScaleMin, p.grayScaleMax);
  pwm_->setValue(p.pwm);
  bottomPwm_->setValue(p.bottomPwm);
  contourOffset_->setValue(p.contourOffset);
  footShrink_->setValue(p.footShrink);
  footFade_->setValue(p.footFade);
  updating_ = false;

  // the whole plate as one mesh and its slicer for the layer preview: made again only when the scene or the layer
  // height changed (opening the tab of a big plate that was already sliced must not wait for it)
  if (meshDirty_ || builtLayerH_ != p.layerHeight) {
    const profile::Scope n("slicePage.mesh");
    mesh_ = scene_->combinedWorld();
    cuts_ = scene_->combinedCuts();
    slicer_.reset();
    cutSlicer_.reset();
    layerCount_ = 0;
    if (!mesh_.empty()) {
      const rs::Box b = mesh_.bounds();
      layerCount_ = rs::MeshSlicer::layerCountFor(b.mx.z, p.layerHeight);
      slicer_ = std::make_unique<rs::MeshSlicer>(mesh_, p.layerHeight, layerCount_);
      if (!cuts_.empty()) cutSlicer_ = std::make_unique<rs::MeshSlicer>(cuts_, p.layerHeight, layerCount_);
    }
    meshDirty_ = false;
    builtLayerH_ = p.layerHeight;
    dropIslands();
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
    if (scene_->at(i).visible) volume += scene_->at(i).local ? std::fabs(scene_->at(i).local->volume()) : 0;
  timeCard_->setText(layerCount_ ? duration(secs) : QStringLiteral("—"));
  resinCard_->setText(layerCount_ ? lang::tr("unit.gValue").arg(volume / 1000.0 * state_->resin.density, 0, 'f', 1)
                                  : QStringLiteral("—"));
  volumeCard_->setText(layerCount_ ? lang::tr("unit.mlValue").arg(volume / 1000.0, 0, 'f', 1) : QStringLiteral("—"));
  layersCard_->setText(layerCount_ ? QString::number(layerCount_) : QStringLiteral("—"));
  QStringList names;
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) names << scene_->at(i).name;
  modelsCap_->setText(lang::tr("slice.modelsCount").arg(names.size()));
  models_->setText(listModels(names));
  modelsCap_->setVisible(!names.isEmpty());
  modelsBox_->setVisible(!names.isEmpty());
  QStringList w;
  const rs::Box b = scene_->combinedBox();
  const rs::PrinterProfile& pr = state_->printer;
  if (b.valid() && !pr.fitsArea(b.mn.x, b.mn.y, b.mx.x, b.mx.y))
    w << lang::tr("slice.warnOutside");
  if (b.valid() && b.mx.z > pr.sizeZ) w << lang::tr("slice.warnTooTall");
  for (int i : scene_->floating())
    w << lang::tr("slice.warnFloating").arg(scene_->at(i).name);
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
  if (loadChart_) loadChart_->setCurrent(layer1 - 1);  // the load graph marks the layer shown
  if (updating_) return;
  const rs::PrinterProfile& pr = state_->printer;
  if (!slicer_ || layerCount_ == 0) {
    view_->setImage(QImage());
    view_->setMarks({}, -1);
    layerInfo_->clear();
    areaInfo_->clear();
    return;
  }
  const int idx = std::clamp(layer1, 1, layerCount_) - 1;
  std::vector<rs::Contour> cs, cut;
  slicer_->slice(idx, cs);
  rs::offsetContours(cs, rs::layerOffset(state_->print, idx));  // the layer as it will be exposed
  if (cutSlicer_) cutSlicer_->slice(idx, cut);
  rs::RasterSpec spec;
  spec.width = std::max(1000, std::min(3000, pr.xres));  // enough pixels to look at an enlarged layer
  spec.pxPerMmX = spec.width / pr.sizeX;
  spec.pxPerMmY = spec.pxPerMmX;
  spec.height = static_cast<int>(std::lround(pr.sizeY * spec.pxPerMmY));
  spec.partitions = 1;
  spec.maxLevel = 255;
  spec.aa = state_->print.antiAlias;  // the gray edges the printer will get
  spec.grayLevels = state_->print.grayLevels;
  rs::setGrayScale(spec, state_->print.grayScale, state_->print.grayScaleMin, state_->print.grayScaleMax);
  // no flips: the preview shows the layer as the 3D view does from above, however the file orders its pixels
  std::vector<uint8_t> bmp;
  const uint64_t area = rs::rasterizeToBitmap(cs, spec, bmp, &cut);
  QImage img(spec.width, spec.height, QImage::Format_Grayscale8);
  for (int y = 0; y < spec.height; ++y) std::memcpy(img.scanLine(y), &bmp[static_cast<size_t>(y) * spec.width], static_cast<size_t>(spec.width));
  view_->setImage(img);
  // the islands of this layer, when a search found any: framed on the picture, the one picked in the list bolder.
  // The picture has no flips: x to the right, y up (row 0 at the back).
  std::vector<QRectF> marks;
  int picked = -1;
  for (size_t i = 0; i < islands_.size(); ++i) {
    const rs::LayerIsland& is = islands_[i];
    if (is.layer != idx) continue;
    if (static_cast<int>(i) == pickedIsland_) picked = static_cast<int>(marks.size());
    marks.emplace_back(QPointF(spec.width * 0.5 + is.mn.x * spec.pxPerMmX, spec.height * 0.5 - is.mx.y * spec.pxPerMmY),
                       QPointF(spec.width * 0.5 + is.mx.x * spec.pxPerMmX, spec.height * 0.5 - is.mn.y * spec.pxPerMmY));
  }
  const int onLayer = static_cast<int>(marks.size());
  view_->setMarks(std::move(marks), picked);
  const double z = (idx + 1) * state_->print.layerHeight;
  layerInfo_->setText(lang::tr("sliceView.layer").arg(idx + 1).arg(layerCount_).arg(z, 0, 'f', 2));
  const double mm2 = static_cast<double>(area) / 255.0 / (spec.pxPerMmX * spec.pxPerMmY);
  areaInfo_->setText(lang::tr("slice.layerSummary")
                         .arg(mm2, 0, 'f', 0)
                         .arg(cs.size())
                         .arg(rs::layerParams(state_->print, idx).exposure, 0, 'f', 2) +
                     (onLayer ? lang::tr("slice.islands.onLayer").arg(onLayer) : QString()));
}

// --- the island search

void SlicePage::findIslands() {
  if (islandWorker_.joinable()) {  // the button stops a search under way
    stopIslands();
    islandsInfo_->setText(lang::tr("slice.islands.stopped"));
    islandsInfo_->show();
    return;
  }
  if (meshDirty_ || builtLayerH_ != state_->print.layerHeight) refresh();
  if (!slicer_ || layerCount_ < 2) return;
  struct Input {
    rs::Mesh mesh, cuts;
    rs::PrintProfile print;
    rs::IslandSearch search;
    double layerH = 0;
    int layers = 0;
  };
  // the worker has its own copy: the page makes its mesh anew whenever the scene changes
  auto in = std::make_shared<Input>();
  in->mesh = mesh_;
  in->cuts = cuts_;
  in->print = state_->print;
  in->layerH = builtLayerH_;
  in->layers = layerCount_;
  const rs::PrinterProfile& pr = state_->printer;
  // the printer's own pixel: what the file will hold
  in->search.pixel = pr.xres > 0 && pr.sizeX > 0 ? pr.sizeX / pr.xres : 0.05;
  dropIslands(false);
  islandCtl_ = std::make_unique<rs::IslandControl>();
  rs::IslandControl* ctl = islandCtl_.get();
  const int run = islandRun_;
  ctl->progress = [this, run](int done, int total) {
    QMetaObject::invokeMethod(
        this,
        [this, run, done, total] {
          if (run == islandRun_) islandsInfo_->setText(lang::tr("slice.islands.running").arg(done).arg(total));
        },
        Qt::QueuedConnection);
  };
  islandsInfo_->setText(lang::tr("slice.islands.running").arg(0).arg(layerCount_ - 1));
  islandsInfo_->show();
  islandsBtn_->setText(lang::tr("common.abort"));
  islandWorker_ = std::thread([this, in, ctl, run] {
    const rs::MeshSlicer slicer(in->mesh, in->layerH, in->layers);
    std::unique_ptr<rs::MeshSlicer> cutSlicer;
    if (!in->cuts.empty()) cutSlicer = std::make_unique<rs::MeshSlicer>(in->cuts, in->layerH, in->layers);
    auto layers = [&](int layer, std::vector<rs::Contour>& solid, std::vector<rs::Contour>& cut) {
      slicer.slice(layer, solid);
      rs::offsetContours(solid, rs::layerOffset(in->print, layer));  // as it will be exposed
      if (cutSlicer) cutSlicer->slice(layer, cut);
    };
    auto found = std::make_shared<std::vector<rs::LayerIsland>>(
        rs::findLayerIslands(layers, in->layers, in->mesh.bounds(), in->search, ctl));
    const bool cancelled = ctl->cancel;
    QMetaObject::invokeMethod(
        this, [this, run, found, cancelled] { islandsDone(run, std::move(*found), cancelled); }, Qt::QueuedConnection);
  });
}

void SlicePage::stopIslands() {
  if (!islandWorker_.joinable()) return;
  if (islandCtl_) islandCtl_->cancel = true;
  islandWorker_.join();
  ++islandRun_;  // what it still posts is dropped
  islandsBtn_->setText(lang::tr("slice.islands.find"));
}

void SlicePage::dropIslands(bool stale) {
  const bool had = islandsSearched_ || islandWorker_.joinable();
  stopIslands();
  ++islandRun_;
  islands_.clear();
  islandsSearched_ = false;
  pickedIsland_ = -1;
  islandsList_->clear();
  islandsList_->hide();
  islandsInfo_->setText(stale && had ? lang::tr("slice.islands.stale") : QString());
  islandsInfo_->setVisible(stale && had);
  view_->setMarks({}, -1);
}

void SlicePage::islandsDone(int run, std::vector<rs::LayerIsland> found, bool cancelled) {
  if (run != islandRun_) return;  // stopped or overtaken meanwhile
  if (islandWorker_.joinable()) islandWorker_.join();  // posting this was its last step
  islandsBtn_->setText(lang::tr("slice.islands.find"));
  if (cancelled) return;
  islands_ = std::move(found);
  islandsSearched_ = true;
  showIslands();
  renderLayer(slider_->value());
}

void SlicePage::showIslands() {
  islandsList_->clear();
  if (islands_.empty()) {
    islandsInfo_->setText(lang::tr("slice.islands.none"));
    islandsInfo_->show();
    islandsList_->hide();
    return;
  }
  int layers = 0;
  for (size_t i = 0; i < islands_.size(); ++i) layers += i == 0 || islands_[i].layer != islands_[i - 1].layer;
  islandsInfo_->setText(lang::tr("slice.islands.found").arg(static_cast<qulonglong>(islands_.size())).arg(layers));
  islandsInfo_->show();
  constexpr size_t kListed = 1000;  // the first ones from the bottom: a list of thousands helps nobody
  const size_t listed = std::min(islands_.size(), kListed);
  for (size_t i = 0; i < listed; ++i) {
    const rs::LayerIsland& is = islands_[i];
    auto* item = new QListWidgetItem(lang::tr("slice.islands.item")
                                         .arg(is.layer + 1)
                                         .arg(is.area, 0, 'f', 2)
                                         .arg(is.center.x, 0, 'f', 1)
                                         .arg(is.center.y, 0, 'f', 1));
    item->setData(Qt::UserRole, static_cast<int>(i));
    islandsList_->addItem(item);
  }
  if (islands_.size() > listed) {
    auto* more = new QListWidgetItem(lang::tr("slice.islands.more").arg(static_cast<qulonglong>(islands_.size() - listed)));
    more->setFlags(Qt::NoItemFlags);
    islandsList_->addItem(more);
  }
  islandsList_->show();
}

bool SlicePage::chooseOutput() {
  const QString ext = QString::fromLatin1(state_->printer.fileExtension());
  // the models' name in the last used folder; a format change keeps the name but takes the new extension
  QString start = autoOutputPath();
  if (!outPath_.isEmpty()) start = QFileInfo(outPath_).absolutePath() + "/" + QFileInfo(start).fileName();
  const QString p = QFileDialog::getSaveFileName(this, lang::tr("slice.saveSliceTitle"), start,
                                                 QString("%1 (*%2)").arg(ext == ".ctb" ? "CTB" : "Goo", ext));
  if (p.isEmpty()) return false;
  setOutputPath(p);
  return true;
}

void SlicePage::startSlice() {
  if (running_ || layerCount_ == 0) return;
  if (outPath_.isEmpty() && !chooseOutput()) return;
  runJob(outputFile(), false);
}

void SlicePage::runJob(const QString& out, bool forSending) {
  if (running_ || layerCount_ == 0) return;
  const profile::Scope note("sliceStart");
  jobOut_ = out;
  jobForSending_ = forSending;
  stale_ = false;  // a change during the job makes it stale again (Scene::changed), so its file is not reused
  sliceModels_.clear();
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible) sliceModels_ << scene_->at(i).fileName;

  rs::SliceJobInput in;
  in.mesh = mesh_;
  in.cuts = cuts_;
  in.shapes = sliceShapes(*scene_);  // copies of a model are cut once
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
              lang::tr("slice.progress")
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
  worker_ = std::thread([this, in = std::move(in), out] {
    const auto t0 = std::chrono::steady_clock::now();
    rs::SliceReport rep;
    std::string err;
    const bool ok = rs::sliceToGoo(in, out.toStdString(), ctl_.get(), &rep, err);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    QStringList warnings;
    for (const std::string& w : rep.warnings) warnings << QString::fromStdString(w);
    QMetaObject::invokeMethod(
        this,
        [this, ok, secs, rep, warnings, e = QString::fromStdString(err)] {
          if (ok) load_ = rep;
          onDone(ok, secs, rep.layerCount, rep.grams, warnings, e);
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
  profile::note("sliceJob", secs * 1000);
  profile::note("sliceShown", static_cast<double>(sliceTimer_.elapsed()));
  QString msg;
  if (ok) {
    progress_->setValue(100);
    msg = lang::tr("slice.ready")
              .arg(layers)
              .arg(grams, 0, 'f', 1)
              .arg(clockText(secs), jobForSending_ ? lang::tr("slice.sendFile")
                                                   : QDir::toNativeSeparators(jobOut_));
    if (!warnings.isEmpty()) msg += "\n" + warnings.join('\n');
    if (!jobForSending_) {  // a slice for sending changes neither the save folder nor the saved file
      state_->lastDir = QFileInfo(jobOut_).absolutePath();
      state_->save();
      writeSidecar(jobOut_);
      const QString old = tempFolder_;  // the temporary slice is no longer the current one
      tempFolder_.clear();
      releaseTempFolder(old);
    }
    lastFile_ = jobOut_;
    lastModels_ = sliceModels_;
    // the machine written into the file (as CHITUBOX names it), not the display name of the printer tab
    lastMachine_ = QString::fromStdString(state_->printer.machineType.empty() ? state_->printer.name
                                                                             : state_->printer.machineType);
    const rs::PrinterProfile& pr = state_->printer;
    std::vector<float> kgf;
    kgf.reserve(load_.layerAreaMm2.size());
    for (float a : load_.layerAreaMm2) kgf.push_back(static_cast<float>(rs::filmPeelKgf(pr.film, a)));
    loadChart_->set(std::move(kgf), pr.filmLimitKgf);
    loadChart_->setCurrent(slider_->value() - 1);
  } else {
    stale_ = true;
    progress_->setValue(0);
    msg = err == "cancelled" ? lang::tr("slice.aborted") : lang::tr("slice.error") + err;
  }
  progressLabel_->setText(msg);
  updateButtons();
  emit busyChanged(false);
  const bool send = pendingSend_ && ok;
  pendingSend_ = false;
  emit finished(ok, msg);
  if (send) openSendWindow();  // the send button was pressed before the file existed
}
