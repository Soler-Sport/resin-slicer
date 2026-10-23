#include "PrinterDialog.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QTcpSocket>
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
  setMinimumWidth(580);
  selectedId_ = state.printerId;

  catalog_ = new QComboBox;
  int current = 0;
  for (const rs::CatalogEntry& e : state.catalog.entries()) {
    catalog_->addItem(QString("%1  (%2)").arg(QString::fromStdString(e.printer.name),
                                              e.printer.format == rs::FileFormat::Ctb5 ? "CTB" : "Goo"),
                      QString::fromStdString(e.printer.id));
    if (e.printer.id == state.printerId) current = catalog_->count() - 1;
  }
  catalog_->setCurrentIndex(current);
  formatInfo_ = new QLabel;
  formatInfo_->setObjectName("muted");
  formatInfo_->setWordWrap(true);

  name_ = new QLineEdit;
  xres_ = new QSpinBox;
  xres_->setRange(64, 100000);
  yres_ = new QSpinBox;
  yres_->setRange(64, 100000);
  sizeX_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  sizeY_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  sizeZ_ = dspin(1, 5000, 1, 2, QString::fromUtf8(" мм"));
  partitions_ = new QSpinBox;
  partitions_->setRange(1, 8);
  bits_ = new QSpinBox;
  bits_->setRange(1, 7);
  mirrorX_ = new QCheckBox(QString::fromUtf8("Флаг зеркала по X в файле (Goo)"));
  mirrorY_ = new QCheckBox(QString::fromUtf8("Флаг зеркала по Y в файле (Goo)"));
  flipX_ = new QCheckBox(QString::fromUtf8("Отражать изображение по X при растеризации"));
  flipY_ = new QCheckBox(QString::fromUtf8("Отражать изображение по Y при растеризации"));
  pixelInfo_ = new QLabel;
  pixelInfo_->setObjectName("muted");
  pixelInfo_->setWordWrap(true);

  auto* printerTab = new QWidget;
  auto* f = new QFormLayout(printerTab);
  f->addRow(QString::fromUtf8("Принтер из каталога"), catalog_);
  f->addRow(formatInfo_);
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

  // Sending: the ScaleX LAN Manager address handed to slm_chitu_send, and where that app lives.
  const ScaleXBridge::Settings sx = ScaleXBridge::loadSettings();
  scaleHost_ = new QLineEdit(sx.host);
  scaleHost_->setPlaceholderText(QString::fromUtf8("пусто = адрес из настроек slm_chitu_send"));
  scalePort_ = new QSpinBox;
  scalePort_->setRange(0, 65535);
  scalePort_->setSpecialValueText(QString::fromUtf8("не задан"));
  scalePort_->setValue(sx.port);
  installDir_ = new QLineEdit(QDir::toNativeSeparators(sx.installDir));
  auto* browseDir = new QPushButton("…");
  browseDir->setFixedWidth(36);
  auto* testBtn = new QPushButton(QString::fromUtf8("Проверить соединение"));
  scaleResult_ = new QLabel;
  scaleResult_->setObjectName("muted");
  scaleResult_->setWordWrap(true);
  auto* note = new QLabel(QString::fromUtf8(
      "Нарезанный файл передаётся в slm_chitu_send, а он отправляет его в ScaleX LAN Manager. "
      "Адрес ниже слайсер передаёт вместе с каждым файлом, slm_chitu_send запоминает его у себя. "
      "Пустой адрес оставляет то, что уже настроено в slm_chitu_send."));
  note->setObjectName("muted");
  note->setWordWrap(true);
  auto* dirRow = new QHBoxLayout;
  dirRow->addWidget(installDir_);
  dirRow->addWidget(browseDir);
  auto* scaleTab = new QWidget;
  auto* sf = new QFormLayout(scaleTab);
  sf->addRow(note);
  sf->addRow(QString::fromUtf8("Адрес ScaleX LAN Manager"), scaleHost_);
  sf->addRow(QString::fromUtf8("Порт"), scalePort_);
  sf->addRow(testBtn);
  sf->addRow(scaleResult_);
  sf->addRow(QString::fromUtf8("Папка slm_chitu_send"), dirRow);
  connect(testBtn, &QPushButton::clicked, this, &PrinterDialog::testScaleX);
  connect(browseDir, &QPushButton::clicked, this, &PrinterDialog::browseInstallDir);

  auto* tabs = new QTabWidget;
  tabs->addTab(printerTab, QString::fromUtf8("Принтер"));
  tabs->addTab(resinTab, QString::fromUtf8("Смола"));
  tabs->addTab(scaleTab, QString::fromUtf8("Отправка (ScaleX)"));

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
  connect(catalog_, qOverload<int>(&QComboBox::currentIndexChanged), this, &PrinterDialog::catalogChanged);
  fillFields(state.printer);
}

void PrinterDialog::fillFields(const rs::PrinterProfile& p) {
  name_->setText(QString::fromStdString(p.name));
  xres_->setValue(p.xres);
  yres_->setValue(p.yres);
  sizeX_->setValue(p.sizeX);
  sizeY_->setValue(p.sizeY);
  sizeZ_->setValue(p.sizeZ);
  partitions_->setValue(p.partitions);
  bits_->setValue(p.pixelBitWidth);
  mirrorX_->setChecked(p.mirrorX);
  mirrorY_->setChecked(p.mirrorY);
  flipX_->setChecked(p.flipImageX);
  flipY_->setChecked(p.flipImageY);
  const bool ctb = p.format == rs::FileFormat::Ctb5;
  formatInfo_->setText(QString::fromUtf8("Формат файла: %1 · сетевой протокол: %2")
                           .arg(ctb ? "CTB v5 (.ctb)" : "Goo v5.1 (.goo)", p.protocol.empty() ? QString::fromUtf8("—") : QString::fromStdString(p.protocol)));
  // The container fixes these for a given format.
  bits_->setEnabled(false);
  partitions_->setEnabled(false);
  mirrorX_->setEnabled(!ctb);
  mirrorY_->setEnabled(!ctb);
  updatePixelSize();
}

void PrinterDialog::catalogChanged(int index) {
  selectedId_ = catalog_->itemData(index).toString().toStdString();
  if (const rs::CatalogEntry* e = state_.catalog.find(selectedId_)) fillFields(e->printer);
}

void PrinterDialog::updatePixelSize() {
  pixelInfo_->setText(QString::fromUtf8("Размер пикселя: %1 × %2 мм. Проверьте ориентацию на асимметричной модели: "
                                        "флаги зеркала лишь записываются в файл, принтер применяет их сам.")
                          .arg(sizeX_->value() / xres_->value(), 0, 'f', 4)
                          .arg(sizeY_->value() / yres_->value(), 0, 'f', 4));
}

void PrinterDialog::testScaleX() {
  const QString host = scaleHost_->text().trimmed();
  const int port = scalePort_->value();
  if (host.isEmpty() || port == 0) {
    scaleResult_->setText(QString::fromUtf8("Адрес не задан: будет использован адрес из slm_chitu_send."));
    return;
  }
  const QString bad = ScaleXBridge::validateAddress(host, port);
  if (!bad.isEmpty()) {
    scaleResult_->setText(QString::fromUtf8("✖ ") + bad);
    return;
  }
  QApplication::setOverrideCursor(Qt::WaitCursor);
  QTcpSocket s;
  s.connectToHost(host, static_cast<quint16>(port));
  const bool ok = s.waitForConnected(2500);
  const QString why = s.errorString();
  QApplication::restoreOverrideCursor();
  scaleResult_->setText(ok ? QString::fromUtf8("✔ %1:%2 отвечает").arg(host).arg(port)
                           : QString::fromUtf8("✖ нет соединения с %1:%2 (%3)").arg(host).arg(port).arg(why));
}

void PrinterDialog::browseInstallDir() {
  const QString d = QFileDialog::getExistingDirectory(this, QString::fromUtf8("Папка slm_chitu_send"), installDir_->text());
  if (!d.isEmpty()) installDir_->setText(QDir::toNativeSeparators(d));
}

void PrinterDialog::apply() {
  ScaleXBridge::Settings sx;
  sx.host = scaleHost_->text().trimmed();
  sx.port = sx.host.isEmpty() ? 0 : scalePort_->value();
  sx.installDir = QDir::fromNativeSeparators(installDir_->text().trimmed());
  if (!sx.host.isEmpty()) {
    const QString bad = ScaleXBridge::validateAddress(sx.host, sx.port);
    if (!bad.isEmpty()) {
      QMessageBox::warning(this, QString::fromUtf8("Адрес ScaleX"), bad);
      return;
    }
  }
  if (sx.installDir.isEmpty()) sx.installDir = ScaleXBridge::loadSettings().installDir;
  ScaleXBridge::saveSettings(sx);

  if (selectedId_ != state_.printerId) state_.selectPrinter(selectedId_);  // brings the printer's default profile
  rs::PrinterProfile& p = state_.printer;
  const std::string newName = name_->text().toStdString();
  if (newName != p.name) p.machineType = newName;  // the machine type written to files only follows a rename
  p.name = newName;
  p.xres = xres_->value();
  p.yres = yres_->value();
  p.sizeX = sizeX_->value();
  p.sizeY = sizeY_->value();
  p.sizeZ = sizeZ_->value();
  p.mirrorX = mirrorX_->isChecked();
  p.mirrorY = mirrorY_->isChecked();
  p.flipImageX = flipX_->isChecked();
  p.flipImageY = flipY_->isChecked();
  if (p.xres % p.partitions != 0) p.xres -= p.xres % p.partitions;
  state_.resin.name = resinName_->text().toStdString();
  state_.resin.density = density_->value();
  state_.resin.pricePerLiter = price_->value();
  state_.save();
  accept();
}
