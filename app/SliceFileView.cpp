#include "SliceFileView.h"
#include "Lang.h"

#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QPixmap>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

#include "rs/ctb.h"
#include "rs/goo_reader.h"
#include "rs/goo_writer.h"

namespace {

constexpr int kPreviewSide = 240;  // the thumbnail on the left, px
constexpr int kInfoWidth = 280;
constexpr int kCtbMaxLevel = 127;

// The header in one place, whatever the format.
struct Header {
  QString printer;
  int width = 0, height = 0, layers = 0, bottomLayers = 0;
  double layerHeight = 0, exposure = 0, bottomExposure = 0, liftHeight = 0, liftSpeed = 0, retractSpeed = 0;
  double printSeconds = 0, milliliters = 0, grams = 0;
  QImage preview;
};

QString number(double v, int decimals) { return QString::number(v, 'f', decimals); }

}  // namespace

SliceFileView::SliceFileView(const QString& path, QWidget* parent) : QWidget(parent, Qt::Window) {
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(lang::tr("Просмотр файла нарезки — %1").arg(QFileInfo(path).fileName()));
  const std::string file = path.toStdString();
  std::string err;
  Header h;
  if (path.endsWith(".ctb", Qt::CaseInsensitive)) {
    auto info = std::make_shared<rs::CtbInfo>();
    if (!rs::readCtbInfo(file, *info, err)) {
      error_ = QString::fromStdString(err);
      return;
    }
    h = {QString::fromStdString(info->machineName), int(info->xres), int(info->yres), int(info->layerCount),
         int(info->bottomLayers), info->layerHeight, info->exposure, info->bottomExposure, info->liftHeight,
         info->liftSpeed, info->retractSpeed, double(info->printSeconds), info->milliliters, info->grams, {}};
    if (!info->previewRgb.empty())
      h.preview = QImage(info->previewRgb.data(), info->previewW, info->previewH, info->previewW * 3, QImage::Format_RGB888)
                      .copy();
    maxLevel_ = kCtbMaxLevel;
    load_ = [file, info](int i, std::vector<uint8_t>& lv, double& z, double& exposure, std::string& e) {
      z = info->layers[size_t(i)].z;
      exposure = info->layers[size_t(i)].exposure;
      return rs::readCtbLayer(file, *info, uint32_t(i), lv, e);
    };
  } else {
    auto info = std::make_shared<rs::GooInfo>();
    if (!rs::readGooInfo(file, *info, err)) {
      error_ = QString::fromStdString(err);
      return;
    }
    h = {QString::fromStdString(info->machineName), info->xres, info->yres, int(info->layerCount),
         int(info->bottomLayers), info->layerHeight, info->exposure, info->bottomExposure, info->liftHeight,
         info->liftSpeed, info->retractSpeed, double(info->printSeconds), info->volume / 1000, info->grams, {}};
    if (!info->bigPreview565.empty())  // little-endian RGB565, as QImage keeps it on this host
      h.preview = QImage(info->bigPreview565.data(), rs::kBigPreview, rs::kBigPreview, rs::kBigPreview * 2,
                         QImage::Format_RGB16)
                      .copy();
    maxLevel_ = (1 << info->pixelBitWidth) - 1;
    load_ = [file, info](int i, std::vector<uint8_t>& lv, double& z, double& exposure, std::string& e) {
      rs::LayerParams lp;
      if (!rs::readGooLayerParams(file, *info, uint32_t(i), z, lp, e)) return false;
      exposure = lp.exposure;
      return rs::readGooLayer(file, *info, uint32_t(i), lv, e);
    };
  }
  if (h.layers <= 0 || h.width <= 0 || h.height <= 0 || maxLevel_ <= 0) {
    error_ = lang::tr("В файле нет слоёв");
    return;
  }
  layerCount_ = h.layers;
  width_ = h.width;
  height_ = h.height;

  auto* preview = new QLabel;
  preview->setFixedSize(kPreviewSide, kPreviewSide);
  preview->setAlignment(Qt::AlignCenter);
  if (!h.preview.isNull())
    preview->setPixmap(QPixmap::fromImage(h.preview.scaled(kPreviewSide, kPreviewSide, Qt::KeepAspectRatio,
                                                           Qt::SmoothTransformation)));
  auto* form = new QFormLayout;
  auto row = [&](const char* label, const QString& value) {
    auto* v = new QLabel(value);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(lang::tr(label), v);
  };
  const int secs = int(h.printSeconds);
  row("Принтер:", h.printer);
  row("Разрешение:", lang::tr("%1 × %2 пикс.").arg(h.width).arg(h.height));
  row("Слоёв:", QString::number(h.layers));
  row("Высота слоя:", lang::tr("%1 мм").arg(number(h.layerHeight, 3)));
  row("Экспозиция:", lang::tr("%1 с").arg(number(h.exposure, 2)));
  row("Нижние слои:", lang::tr("%1 по %2 с").arg(h.bottomLayers).arg(number(h.bottomExposure, 2)));
  row("Подъём:", lang::tr("%1 мм, %2 мм/мин").arg(number(h.liftHeight, 2), number(h.liftSpeed, 0)));
  row("Опускание:", lang::tr("%1 мм/мин").arg(number(h.retractSpeed, 0)));
  row("Время печати:", lang::tr("%1 ч %2 мин").arg(secs / 3600).arg(secs / 60 % 60));
  row("Смола:", lang::tr("%1 мл, %2 г").arg(number(h.milliliters, 1), number(h.grams, 1)));

  auto* side = new QVBoxLayout;
  side->addWidget(preview, 0, Qt::AlignHCenter);
  side->addLayout(form);
  side->addStretch();
  auto* sideBox = new QWidget;
  sideBox->setFixedWidth(kInfoWidth);
  sideBox->setLayout(side);

  view_ = new LayerView;
  layerInfo_ = new QLabel;
  slider_ = new QSlider(Qt::Vertical);
  slider_->setRange(1, layerCount_);
  connect(slider_, &QSlider::valueChanged, this, &SliceFileView::showLayer);
  auto* center = new QVBoxLayout;
  center->addWidget(view_, 1);
  center->addWidget(layerInfo_);
  auto* top = new QHBoxLayout(this);
  top->addWidget(sideBox);
  top->addLayout(center, 1);
  top->addWidget(slider_);
  resize(1200, 640);
  showLayer(1);
  slider_->setFocus();  // Up / Down / PageUp / PageDown step the layers
}

void SliceFileView::showLayer(int layer1) {
  const int i = std::clamp(layer1, 1, layerCount_) - 1;
  std::vector<uint8_t> lv;
  double z = 0, exposure = 0;
  std::string err;
  if (!load_(i, lv, z, exposure, err) || lv.size() != size_t(width_) * height_) {
    view_->setImage(QImage());
    layerInfo_->setText(QString::fromStdString(err));
    return;
  }
  QImage img(width_, height_, QImage::Format_Grayscale8);
  for (int y = 0; y < height_; ++y) {
    uint8_t* dst = img.scanLine(y);
    const uint8_t* src = &lv[size_t(y) * width_];
    for (int x = 0; x < width_; ++x) dst[x] = uint8_t(src[x] * 255 / maxLevel_);
  }
  view_->setImage(img);
  layerInfo_->setText(lang::tr("Слой %1 / %2 · Z %3 мм").arg(i + 1).arg(layerCount_).arg(z, 0, 'f', 2) + " · " +
                      lang::tr("экспозиция %1 с").arg(number(exposure, 2)));
}
