#include "SetupWizard.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>
#include <QWizardPage>

#include "Lang.h"
#include "PrinterDialog.h"
#include "ScaleXClient.h"
#include "Settings.h"
#include "Updater.h"

namespace {

QString u8(const char* s) { return lang::tr(s); }

constexpr int kDeviceNameMax = 100;   // ScaleX's limit (the "Enrollment" schema of its API)
constexpr int kAccessPollMs = 10000;  // how often ScaleX's own access page asks again
constexpr int kSettingsWidth = 520;
constexpr int kTempHoursMax = 24 * 30;
constexpr int kPartColumns = 4;
// the parts of the slice file name ("Общие настройки"): the AppState::outputName field and its check box
constexpr std::pair<const char*, const char*> kNameParts[] = {
    {"{model}", "Модель"}, {"{printer}", "Принтер"}, {"{profile}", "Профиль печати"}, {"{resin}", "Смола"},
    {"{models}", "Число моделей"}, {"{date}", "Дата"}, {"{time}", "Время"}};

class PrinterStep : public QWizardPage {
 public:
  explicit PrinterStep(AppState& state) : state_(state) {
    setTitle(u8("Принтер"));
    setSubTitle(u8("Принтер, для которого готовятся модели и нарезка. Позже его можно сменить на вкладках принтеров."));
    current_ = new QLabel;
    auto* choose = new QPushButton(u8("Выбрать принтер…"));
    auto* f = new QFormLayout(this);
    f->addRow(u8("Принтер"), current_);
    f->addRow(choose);
    connect(choose, &QPushButton::clicked, this, [this] {
      AddPrinterDialog dlg(state_, this);
      if (dlg.exec() != QDialog::Accepted || dlg.chosenId().empty()) return;
      state_.selectPrinter(dlg.chosenId());
      if (dlg.createdCustom()) PrinterDialog(state_, this, 0).exec();  // a new custom printer: its parameters first
      initializePage();
    });
  }
  void initializePage() override { current_->setText(QString::fromStdString(state_.printer.name)); }

 private:
  AppState& state_;
  QLabel* current_;
};

class AddressStep : public QWizardPage {
 public:
  AddressStep() {
    setTitle(u8("ScaleX LAN Manager"));
    setSubTitle(u8("Адрес сервера ScaleX, через который нарезка уходит на принтеры фермы."));
    box_ = new ScaleXAddressBox;
    (new QVBoxLayout(this))->addWidget(box_);
  }
  bool validatePage() override { return box_->save(); }

 private:
  ScaleXAddressBox* box_;
};

class AccessStep : public QWizardPage {
 public:
  AccessStep() {
    setTitle(u8("Доступ к ScaleX"));
    setSubTitle(u8("ScaleX принимает только устройства, которым администратор выдал доступ (ScaleX → «Доступ устройств»)."));
    box_ = new ScaleXAccessBox;
    (new QVBoxLayout(this))->addWidget(box_);
  }
  void initializePage() override { box_->start(); }
  void cleanupPage() override { box_->stop(); }

 private:
  ScaleXAccessBox* box_;
};

}  // namespace

// --------------------------------------------------------------------------------------------- access box

ScaleXAccessBox::ScaleXAccessBox(QWidget* parent) : QWidget(parent) {
  name_ = new QLineEdit(appSettings().value("scalex/deviceName", QSysInfo::machineHostName()).toString());
  name_->setMaxLength(kDeviceNameMax);
  ask_ = new QPushButton(u8("Запросить доступ"));
  state_ = new QLabel;
  state_->setWordWrap(true);
  auto* f = new QFormLayout(this);
  f->setContentsMargins(0, 0, 0, 0);
  f->addRow(u8("Имя этого ПК в менеджере"), name_);
  f->addRow(ask_);
  f->addRow(state_);
  poll_.setInterval(kAccessPollMs);
  connect(&poll_, &QTimer::timeout, this, &ScaleXAccessBox::refresh);
  connect(ask_, &QPushButton::clicked, this, &ScaleXAccessBox::ask);
}

void ScaleXAccessBox::start() {
  delete client_;
  client_ = new ScaleXClient(sx::loadAddress(), this);
  seenPending_ = false;
  state_->setText(u8("Проверка доступа…"));
  refresh();
  poll_.start();
}

void ScaleXAccessBox::saveName() {
  if (!name_->text().trimmed().isEmpty()) appSettings().setValue("scalex/deviceName", name_->text().trimmed());
}

void ScaleXAccessBox::refresh() {
  client_->fetchAccess([this](const QJsonObject& me, const QString& error) { show(me, error); });
}

void ScaleXAccessBox::ask() {
  const QString name = name_->text().trimmed();
  if (name.isEmpty()) {
    state_->setText(u8("✖ Укажите имя устройства"));
    return;
  }
  ask_->setEnabled(false);
  state_->setText(u8("Отправка заявки…"));
  client_->requestAccess(name, [this](const QString& error) {
    if (error.isEmpty()) {
      saveName();
      return refresh();
    }
    state_->setText(u8("✖ Заявка не отправлена: %1").arg(error));
    ask_->setEnabled(true);
  });
}

void ScaleXAccessBox::show(const QJsonObject& me, const QString& error) {
  if (!error.isEmpty()) {
    state_->setText(u8("✖ ScaleX не ответил: %1").arg(error));
    return;
  }
  const QString known = me.value("device").toObject().value("name").toString();
  if (!known.isEmpty()) name_->setText(known);  // once sent, only the administrator renames the device
  const sx::Access a = sx::accessState(me);
  switch (a) {
    case sx::Access::Open:
      state_->setText(u8("✔ Этот сервер ScaleX не проверяет устройства: доступ не нужен"));
      break;
    case sx::Access::NotRequested:
      // a request that disappears while it was waiting was declined (the administrator deleted it)
      state_->setText(seenPending_ ? u8("✖ Отказано: администратор отклонил заявку") : u8("Доступ ещё не запрошен"));
      break;
    case sx::Access::Pending:
      seenPending_ = true;
      state_->setText(u8("⏳ Заявка «%1» ожидает подтверждения администратора").arg(known));
      break;
    case sx::Access::Granted:
      state_->setText(u8("✔ Доступ выдан"));
      break;
    case sx::Access::Revoked:
      state_->setText(u8("✖ Отказано: администратор отозвал доступ"));
      break;
  }
  ask_->setEnabled(a == sx::Access::NotRequested);
  name_->setReadOnly(a != sx::Access::NotRequested);
}

// --------------------------------------------------------------------------------------------- wizard

SetupWizard::SetupWizard(AppState& state, QWidget* parent) : QWizard(parent), state_(state) {
  setWindowTitle(u8("Мастер настройки"));
  setWizardStyle(QWizard::ClassicStyle);  // the other styles draw native chrome that ignores the program's theme
  setOption(QWizard::NoBackButtonOnStartPage);
  setButtonText(QWizard::BackButton, u8("Назад"));
  setButtonText(QWizard::NextButton, u8("Далее"));
  setButtonText(QWizard::FinishButton, u8("Готово"));
  setButtonText(QWizard::CancelButton, u8("Отмена"));
  setPage(PrinterPage, new PrinterStep(state));
  setPage(AddressPage, new AddressStep);
  setPage(AccessPage, new AccessStep);
  for (int id : pageIds()) page(id)->setTitle(u8("Шаг %1 из %2 · %3").arg(id + 1).arg(pageIds().size()).arg(page(id)->title()));
}

bool SetupWizard::firstRun() { return !appSettings().contains("printers/mine"); }

void SetupWizard::accept() {
  state_.save();
  QWizard::accept();
}

// --------------------------------------------------------------------------------------------- general settings

GeneralSettingsDialog::GeneralSettingsDialog(const AppState& state, QWidget* parent) : QDialog(parent) {
  setWindowTitle(u8("Общие настройки"));
  setMinimumWidth(kSettingsWidth);
  const QSettings s = appSettings();

  // the name is the ticked parts joined by "_", in this order (kept as the template AppState::outputName fills)
  const QString saved = AppState::outputTemplate();
  auto* partsBox = new QWidget;
  auto* partsGrid = new QGridLayout(partsBox);
  partsGrid->setContentsMargins(0, 0, 0, 0);
  for (const auto& [field, label] : kNameParts) {
    auto* c = new QCheckBox(u8(label));
    c->setProperty("field", QString::fromLatin1(field));
    c->setChecked(saved.contains(QLatin1String(field)));
    const int i = static_cast<int>(parts_.size());
    partsGrid->addWidget(c, i / kPartColumns, i % kPartColumns);
    parts_.push_back(c);
  }
  preview_ = new QLabel;
  preview_->setObjectName("muted");
  const QString ext = QString::fromLatin1(state.printer.fileExtension());
  const auto updatePreview = [this, &state, ext] {
    preview_->setText(u8("Пример: %1").arg(state.outputName("model", 1, nameTemplate()) + ext));
  };
  for (QCheckBox* c : parts_) connect(c, &QCheckBox::toggled, this, updatePreview);
  updatePreview();
  dir_ = new QLineEdit(s.value("output/dir").toString());
  dir_->setPlaceholderText(u8("последняя использованная"));
  auto* browse = new QPushButton(u8("Обзор…"));
  connect(browse, &QPushButton::clicked, this, [this, &state] {
    const QString d = QFileDialog::getExistingDirectory(this, u8("Папка для нарезки"), state.outputDir());
    if (!d.isEmpty()) dir_->setText(QDir::toNativeSeparators(d));
  });
  auto* dirRow = new QHBoxLayout;
  dirRow->addWidget(dir_);
  dirRow->addWidget(browse);

  access_ = new ScaleXAccessBox;
  tempHours_ = new QSpinBox;
  tempHours_->setRange(1, kTempHoursMax);
  tempHours_->setValue(s.value("scalex/tempHours", sx::kTempKeepHours).toInt());

  auto* out = new QGroupBox(u8("Выходной файл"));
  auto* of = new QFormLayout(out);
  of->addRow(u8("Имя файла"), partsBox);
  of->addRow(preview_);
  of->addRow(u8("Папка"), dirRow);
  auto* scalex = new QGroupBox(u8("ScaleX"));
  auto* sf = new QVBoxLayout(scalex);
  sf->addWidget(access_);
  auto* tf = new QFormLayout;
  tf->addRow(u8("Хранить временные файлы отправки, ч"), tempHours_);
  sf->addLayout(tf);

  channel_ = new QComboBox;
  channel_->addItem(u8("Релизы"), "release");
  channel_->addItem(u8("Ночные сборки (nightly)"), "nightly");
  channel_->setCurrentIndex(upd::savedChannel() == upd::Channel::Nightly ? 1 : 0);
  updateOnStart_ = new QCheckBox(u8("Проверять обновления при запуске"));
  updateOnStart_->setChecked(upd::checkOnStart());
  auto* checkNow = new QPushButton(u8("Проверить сейчас"));
  connect(checkNow, &QPushButton::clicked, this, [this] {  // the channel picked here, saved or not
    upd::check(this, channel_->currentData() == "nightly" ? upd::Channel::Nightly : upd::Channel::Release, false);
  });
  auto* updates = new QGroupBox(u8("Обновления"));
  auto* uf = new QFormLayout(updates);
  uf->addRow(u8("Канал"), channel_);
  uf->addRow(updateOnStart_);
  auto* nowRow = new QHBoxLayout;
  nowRow->addWidget(new QLabel(u8("Установлена версия %1 (%2)").arg(QString(RS_VERSION), QString(RS_GIT_REV))));
  nowRow->addStretch();
  nowRow->addWidget(checkNow);
  uf->addRow(nowRow);

  auto* buttons = new QDialogButtonBox;
  buttons->addButton(u8("Применить"), QDialogButtonBox::AcceptRole);
  buttons->addButton(u8("Отмена"), QDialogButtonBox::RejectRole);
  connect(buttons, &QDialogButtonBox::accepted, this, &GeneralSettingsDialog::apply);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto* v = new QVBoxLayout(this);
  v->addWidget(out);
  v->addWidget(scalex);
  v->addWidget(updates);
  v->addStretch();
  v->addWidget(buttons);
  access_->start();
}

QString GeneralSettingsDialog::nameTemplate() const {
  QStringList fields;
  for (const QCheckBox* c : parts_)
    if (c->isChecked()) fields << c->property("field").toString();
  return fields.join('_');
}

void GeneralSettingsDialog::apply() {
  QSettings s = appSettings();
  const QString templ = nameTemplate();
  if (templ.isEmpty() || templ == AppState::kOutputTemplateDefault) s.remove("output/name");
  else s.setValue("output/name", templ);
  if (dir_->text().trimmed().isEmpty()) s.remove("output/dir");
  else s.setValue("output/dir", QDir::fromNativeSeparators(dir_->text().trimmed()));
  s.setValue("scalex/tempHours", tempHours_->value());
  s.setValue("update/channel", channel_->currentData());
  s.setValue("update/onStart", updateOnStart_->isChecked());
  access_->saveName();
  accept();
}
