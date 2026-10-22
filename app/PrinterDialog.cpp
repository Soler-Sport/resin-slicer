#include "PrinterDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
QDoubleSpinBox* dspin(double lo, double hi, double step, int dec, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  return s;
}
}  // namespace

PrinterDialog::PrinterDialog(AppState& state, QWidget* parent) : QDialog(parent), state_(state) {
  setWindowTitle(QString::fromUtf8("Параметры принтера"));
  setMinimumWidth(560);
  const rs::PrinterProfile& p = state.printer;

  name_ = new QLineEdit(QString::fromStdString(p.name));
  xres_ = new QSpinBox;
  xres_->setRange(64, 100000);
  xres_->setValue(p.xres);
  yres_ = new QSpinBox;
  yres_->setRange(64, 100000);
  yres_->setValue(p.yres);
  sizeX_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  sizeX_->setValue(p.sizeX);
  sizeY_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  sizeY_->setValue(p.sizeY);
  sizeZ_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  sizeZ_->setValue(p.sizeZ);
  partitions_ = new QSpinBox;
  partitions_->setRange(1, 8);
  partitions_->setValue(p.partitions);
  bits_ = new QSpinBox;
  bits_->setRange(1, 3);
  bits_->setValue(p.pixelBitWidth);
  mirrorX_ = new QCheckBox(QString::fromUtf8("Флаг зеркала по X в файле"));
  mirrorX_->setChecked(p.mirrorX);
  mirrorY_ = new QCheckBox(QString::fromUtf8("Флаг зеркала по Y в файле"));
  mirrorY_->setChecked(p.mirrorY);
  flipX_ = new QCheckBox(QString::fromUtf8("Отражать изображение по X при растеризации"));
  flipX_->setChecked(p.flipImageX);
  flipY_ = new QCheckBox(QString::fromUtf8("Отражать изображение по Y при растеризации"));
  flipY_->setChecked(p.flipImageY);
  pixelInfo_ = new QLabel;
  pixelInfo_->setObjectName("muted");
  pixelInfo_->setWordWrap(true);

  auto* printerTab = new QWidget;
  auto* f = new QFormLayout(printerTab);
  f->addRow(QString::fromUtf8("Название"), name_);
  f->addRow(QString::fromUtf8("Разрешение X, px"), xres_);
  f->addRow(QString::fromUtf8("Разрешение Y, px"), yres_);
  f->addRow(QString::fromUtf8("Область печати X"), sizeX_);
  f->addRow(QString::fromUtf8("Область печати Y"), sizeY_);
  f->addRow(QString::fromUtf8("Высота Z"), sizeZ_);
  f->addRow(QString::fromUtf8("Секций изображения"), partitions_);
  f->addRow(QString::fromUtf8("Глубина серого, бит"), bits_);
  f->addRow(mirrorX_);
  f->addRow(mirrorY_);
  f->addRow(flipX_);
  f->addRow(flipY_);
  f->addRow(pixelInfo_);

  resinName_ = new QLineEdit(QString::fromStdString(state.resin.name));
  density_ = dspin(0.5, 3, 0.01, 2, QString::fromUtf8(" г/мл"));
  density_->setValue(state.resin.density);
  price_ = dspin(0, 100000, 1, 2, QString::fromUtf8(" за литр"));
  price_->setValue(state.resin.pricePerLiter);
  auto* resinTab = new QWidget;
  auto* rf = new QFormLayout(resinTab);
  rf->addRow(QString::fromUtf8("Название"), resinName_);
  rf->addRow(QString::fromUtf8("Плотность"), density_);
  rf->addRow(QString::fromUtf8("Цена"), price_);

  auto* tabs = new QTabWidget;
  tabs->addTab(printerTab, QString::fromUtf8("Принтер"));
  tabs->addTab(resinTab, QString::fromUtf8("Смола"));

  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  box->button(QDialogButtonBox::Ok)->setText(QString::fromUtf8("Применить"));
  box->button(QDialogButtonBox::Ok)->setObjectName("primary");
  box->button(QDialogButtonBox::Cancel)->setText(QString::fromUtf8("Отмена"));
  connect(box, &QDialogButtonBox::accepted, this, &PrinterDialog::apply);
  connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto* lay = new QVBoxLayout(this);
  lay->addWidget(tabs);
  lay->addWidget(box);

  for (auto* s : {sizeX_, sizeY_}) connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PrinterDialog::updatePixelSize);
  for (auto* s : {xres_, yres_}) connect(s, qOverload<int>(&QSpinBox::valueChanged), this, &PrinterDialog::updatePixelSize);
  updatePixelSize();
}

void PrinterDialog::updatePixelSize() {
  pixelInfo_->setText(QString::fromUtf8("Размер пикселя: %1 × %2 мм. Проверьте ориентацию на асимметричной модели: "
                                        "флаги зеркала лишь записываются в файл, принтер применяет их сам.")
                          .arg(sizeX_->value() / xres_->value(), 0, 'f', 4)
                          .arg(sizeY_->value() / yres_->value(), 0, 'f', 4));
}

void PrinterDialog::apply() {
  rs::PrinterProfile& p = state_.printer;
  p.name = name_->text().toStdString();
  p.machineType = p.name;
  p.xres = xres_->value();
  p.yres = yres_->value();
  p.sizeX = sizeX_->value();
  p.sizeY = sizeY_->value();
  p.sizeZ = sizeZ_->value();
  p.partitions = partitions_->value();
  p.pixelBitWidth = bits_->value();
  p.mirrorX = mirrorX_->isChecked();
  p.mirrorY = mirrorY_->isChecked();
  p.flipImageX = flipX_->isChecked();
  p.flipImageY = flipY_->isChecked();
  if (p.xres % p.partitions != 0) p.partitions = 1;
  state_.resin.name = resinName_->text().toStdString();
  state_.resin.density = density_->value();
  state_.resin.pricePerLiter = price_->value();
  state_.save();
  accept();
}
