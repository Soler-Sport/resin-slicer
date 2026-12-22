#include "SetupWizard.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QColorDialog>
#include <QDesktopServices>
#include <QConicalGradient>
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
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSysInfo>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>
#include <QWizardPage>

#include "ChituLink.h"
#include "Lang.h"
#include "PrinterDialog.h"
#include "ScaleXClient.h"
#include "Settings.h"
#include "Theme.h"
#include "Updater.h"

namespace {

QString u8(const char* s) { return lang::tr(s); }

constexpr int kDeviceNameMax = 100;   // ScaleX's limit (the "Enrollment" schema of its API)
constexpr int kAccessPollMs = 10000;  // how often ScaleX's own access page asks again
constexpr int kSettingsWidth = 980;
constexpr int kTempHoursMax = 24 * 30;
constexpr int kPortMax = 65535;
constexpr int kPartColumns = 4;
constexpr int kThemeColumns = 4;
constexpr const char* kAccents[] = {"#1a8cff", "#12a5b5", "#2e9e6b", "#e0a100", "#e8702a", "#e0457b", "#9b6dff"};
constexpr int kOwnAccent = 1 + static_cast<int>(std::size(kAccents));  // the dot after them
const int kFileTheme = static_cast<int>(theme::builtins().size());     // the card after the built-in ones
// the parts of the slice file name ("Общие настройки"): the AppState::outputName field and its check box
constexpr std::pair<const char*, const char*> kNameParts[] = {
    {"{model}", "menu.model"}, {"{printer}", "common.printer"}, {"{profile}", "profile.print"}, {"{resin}", "printerDialog.resin"},
    {"{models}", "setup.modelCount"}, {"{date}", "setup.date"}, {"{time}", "setup.time"}};

// A theme to pick: a small picture of the program in its colours, the name below.
class ThemeCard : public QAbstractButton {
 public:
  ThemeCard(const QString& title, const theme::Colors& c) : colors(c) {
    setText(title);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFixedSize(kW, kH + kTitle);
  }
  theme::Colors colors;

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF all = QRectF(0, 0, kW, kH).adjusted(3.5, 3.5, -3.5, -3.5);
    QPainterPath round;
    round.addRoundedRect(all, 6, 6);
    p.save();
    p.setClipPath(round);
    auto box = [&](double x, double y, double w, double h, theme::Name n, double r = 0) {
      p.setPen(Qt::NoPen);
      p.setBrush(colors[n]);
      p.drawRoundedRect(QRectF(all.x() + x, all.y() + y, w, h), r, r);
    };
    const double w = all.width(), h = all.height(), side = 34;  // the panel on the right
    box(0, 0, w, h, theme::View3d);
    box(0, 0, w, 9, theme::Bar);
    box(0, 9, 8, h - 9, theme::Bar);
    box(w - side, 9, side, h - 9, theme::Panel);
    box(5, 3, 20, 3, theme::Strong, 1.5);
    box(w - side + 4, 14, side - 8, 3, theme::Text, 1.5);
    box(w - side + 4, 20, side - 14, 3, theme::Muted, 1.5);
    box(w - side, 27, side, 8, theme::Accent);
    box(w - side + 4, 39, side - 8, 5, theme::Button, 2);
    box(w - side + 4, h - 10, side - 8, 7, theme::Accent, 2);
    box(2, 13, 4, 4, theme::Accent, 1);
    box(2, 20, 4, 4, theme::Muted, 1);
    box(22, 28, 24, 18, theme::BorderHover, 2);  // the model
    p.restore();
    p.setBrush(Qt::NoBrush);
    const bool ring = isChecked() || hasFocus();
    p.setPen(QPen(theme::color(isChecked() ? theme::Accent : ring || underMouse() ? theme::BorderHover : theme::Border), isChecked() ? 2 : 1));
    p.drawPath(round);
    if (ring) {
      p.setPen(QPen(p.pen().color(), hasFocus() ? 2 : 1));
      p.drawRoundedRect(QRectF(0, 0, kW, kH).adjusted(1, 1, -1, -1), 8, 8);
    }
    p.setPen(theme::color(isChecked() ? theme::Strong : theme::Text));
    p.drawText(QRect(0, kH, kW, kTitle), Qt::AlignCenter, fontMetrics().elidedText(text(), Qt::ElideMiddle, kW));
  }
  void enterEvent(QEnterEvent*) override { update(); }
  void leaveEvent(QEvent*) override { update(); }

 private:
  static constexpr int kW = 108, kH = 76, kTitle = 20;
};

// An accent colour to pick: a dot, with a ring around the picked one. Without a colour: a rainbow, "any other".
class AccentDot : public QAbstractButton {
 public:
  AccentDot(const QColor& c, const QString& name) : color(c) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setToolTip(name);
    setAccessibleName(name);
    setFixedSize(kSize, kSize);
  }
  QColor color;

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF mid(kSize / 2.0, kSize / 2.0);
    QBrush fill(color);
    if (!color.isValid()) {
      QConicalGradient g(mid, 0);
      for (int i = 0; i <= 6; ++i) g.setColorAt(i / 6.0, QColor::fromHsv(i % 6 * 60, 190, 235));
      fill = g;
    }
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawEllipse(mid, 9, 9);
    if (!isChecked() && !hasFocus()) return;
    p.setPen(QPen(isChecked() && color.isValid() ? color : theme::color(theme::BorderHover), 2));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(mid, 12, 12);
  }

 private:
  static constexpr int kSize = 28;
};

class PrinterStep : public QWizardPage {
 public:
  explicit PrinterStep(AppState& state) : state_(state) {
    setTitle(u8("common.printer"));
    setSubTitle(u8("setup.printer.note"));
    current_ = new QLabel;
    auto* choose = new QPushButton(u8("setup.choosePrinter"));
    auto* f = new QFormLayout(this);
    f->addRow(u8("common.printer"), current_);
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

// The last step unless the manager is the farm's own, which lets in only the devices it knows.
class ManagerStep : public QWizardPage {
 public:
  ManagerStep() {
    setTitle(u8("manager.title"));
    setSubTitle(u8("manager.note"));
    box_ = new ManagerBox;
    auto* v = new QVBoxLayout(this);
    v->addWidget(box_);
    v->addStretch();
    box_->changed = [this] {
      setFinalPage(!own());  // the wizard swaps "Next" and "Finish" of an open page only on this
      emit completeChanged();
    };
  }
  bool own() const { return box_->manager() == sx::Manager::Own; }
  int nextId() const override { return own() ? QWizardPage::nextId() : -1; }
  bool validatePage() override { return box_->save(); }

 private:
  ManagerBox* box_;
};

class AccessStep : public QWizardPage {
 public:
  AccessStep() {
    setTitle(u8("setup.managerAccess"));
    setSubTitle(u8("setup.managerAccess.note"));
    box_ = new ScaleXAccessBox;
    (new QVBoxLayout(this))->addWidget(box_);
  }
  void initializePage() override { box_->start(sx::loadAddress()); }
  void cleanupPage() override { box_->stop(); }

 private:
  ScaleXAccessBox* box_;
};

}  // namespace

// --------------------------------------------------------------------------------------------- address box

ScaleXAddressBox::ScaleXAddressBox(QWidget* parent) : QWidget(parent) {
  const sx::Address a = sx::loadAddress();
  host_ = new QLineEdit(a.host);
  port_ = new QSpinBox;
  port_->setRange(1, kPortMax);
  port_->setValue(a.port);
  auto* testBtn = new QPushButton(u8("connection.check"));
  result_ = new QLabel;
  result_->setObjectName("muted");
  result_->setWordWrap(true);
  auto* sf = new QFormLayout(this);
  sf->setContentsMargins(0, 0, 0, 0);
  sf->addRow(u8("manager.address"), host_);
  sf->addRow(u8("connection.port"), port_);
  sf->addRow(testBtn);
  sf->addRow(result_);
  connect(testBtn, &QPushButton::clicked, this, &ScaleXAddressBox::test);
  const auto edited = [this] {
    if (changed) changed();
  };
  connect(host_, &QLineEdit::editingFinished, this, edited);
  connect(port_, &QSpinBox::editingFinished, this, edited);
}

void ScaleXAddressBox::test() {
  constexpr int kConnectWaitMs = 2500;
  const QString host = host_->text().trimmed();
  const int port = port_->value();
  const QString bad = sx::validateAddress(host, port);
  if (!bad.isEmpty()) {
    result_->setText(QString::fromUtf8("✖ ") + bad);
    return;
  }
  delete probe_;  // a check still running would answer for an address no longer in the fields
  auto* s = new QTcpSocket(this);
  probe_ = s;
  result_->setText(u8("connection.checking"));
  const auto finish = [this, s](const QString& text) {
    if (probe_ != s) return;  // already answered (the timeout can fire before the socket is gone)
    probe_ = nullptr;
    result_->setText(text);
    s->abort();
    s->deleteLater();
  };
  connect(s, &QTcpSocket::connected, this, [finish, host, port] { finish(u8("connection.answers").arg(host).arg(port)); });
  connect(s, &QTcpSocket::errorOccurred, this, [finish, s, host, port] {
    finish(u8("connection.failed").arg(host).arg(port).arg(s->errorString()));
  });
  QTimer::singleShot(kConnectWaitMs, s, [finish, host, port] {
    finish(u8("connection.failed").arg(host).arg(port).arg(u8("connection.noAnswer")));
  });
  s->connectToHost(host, static_cast<quint16>(port));
}

sx::Address ScaleXAddressBox::address() const {
  sx::Address a;
  if (!host_->text().trimmed().isEmpty()) a.host = host_->text().trimmed();  // empty: the default farm
  a.port = port_->value();
  return a;
}

bool ScaleXAddressBox::save() {
  const sx::Address a = address();
  const QString bad = sx::validateAddress(a.host, a.port);
  if (!bad.isEmpty()) {
    QMessageBox::warning(this, u8("manager.address"), bad);
    return false;
  }
  sx::saveAddress(a);
  return true;
}

// --------------------------------------------------------------------------------------------- manager box

ManagerBox::ManagerBox(QWidget* parent) : QWidget(parent) {
  choice_ = new QComboBox;
  choice_->addItem(u8("manager.none"), int(sx::Manager::None));
  choice_->addItem(QString::fromUtf8("ChituManager"), int(sx::Manager::Chitu));
  choice_->addItem(u8("manager.own"), int(sx::Manager::Own));
  choice_->setCurrentIndex(choice_->findData(int(sx::manager())));
  note_ = new QLabel;
  note_->setObjectName("muted");
  note_->setWordWrap(true);
  download_ = new QPushButton(u8("chitu.download"));
  connect(download_, &QPushButton::clicked, this, &ManagerBox::download);
  address_ = new ScaleXAddressBox;
  window_ = new QComboBox;
  window_->addItem(u8("manager.window.builtin"));
  window_->addItem(u8("manager.window.manager"));
  window_->setCurrentIndex(sx::managerWindow() ? 1 : 0);
  windowRow_ = new QWidget;
  auto* wf = new QFormLayout(windowRow_);
  wf->setContentsMargins(0, 0, 0, 0);
  wf->addRow(u8("manager.window"), window_);
  connect(window_, qOverload<int>(&QComboBox::currentIndexChanged), this, &ManagerBox::showChoice);
  auto* f = new QFormLayout;
  f->addRow(u8("manager.sendThrough"), choice_);
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(0, 0, 0, 0);
  v->addLayout(f);
  v->addWidget(windowRow_);
  v->addWidget(note_);
  v->addWidget(download_);
  v->addWidget(address_);
  const auto edited = [this] {
    if (changed) changed();
  };
  address_->changed = edited;
  connect(choice_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, edited] {
    showChoice();
    edited();
  });
  showChoice();
}

// Only what the picked manager needs.
void ManagerBox::showChoice() {
  const sx::Manager m = manager();
  const bool own = m == sx::Manager::Own;
  address_->setVisible(own);
  windowRow_->setVisible(own);
  note_->setVisible(!own || window_->currentIndex() == 1);
  if (own) note_->setText(u8("manager.window.manager.note"));
  download_->setVisible(m == sx::Manager::Chitu);
  if (m == sx::Manager::None) note_->setText(u8("manager.none.note"));
  if (m == sx::Manager::Chitu) {
    const QString exe = ChituLink::program();
    note_->setText(exe.isEmpty() ? u8("chitu.notInstalled")
                                 : u8("chitu.installed").arg(QDir::toNativeSeparators(exe)));
  }
}

void ManagerBox::download() {
  constexpr int kAnswerWaitMs = 10000;
  download_->setEnabled(false);
  auto* nam = new QNetworkAccessManager(this);
  QNetworkRequest request{QUrl(ChituLink::kInfoUrl)};
  request.setTransferTimeout(kAnswerWaitMs);
  QNetworkReply* r = nam->get(request);
  connect(r, &QNetworkReply::finished, this, [this, nam, r] {
    download_->setEnabled(true);
    const QUrl url = ChituLink::installerUrl(r->readAll());
    nam->deleteLater();  // with the reply
    if (url.isEmpty() || !QDesktopServices::openUrl(url))
      QMessageBox::warning(this, QStringLiteral("ChituManager"),
                           u8("chitu.noLink"));
  });
}

sx::Manager ManagerBox::manager() const { return static_cast<sx::Manager>(choice_->currentData().toInt()); }

bool ManagerBox::save() {
  if (manager() == sx::Manager::Own && !address_->save()) return false;
  sx::setManager(manager());
  sx::setManagerWindow(window_->currentIndex() == 1);
  return true;
}

// --------------------------------------------------------------------------------------------- access box

ScaleXAccessBox::ScaleXAccessBox(QWidget* parent) : QWidget(parent) {
  name_ = new QLineEdit(appSettings().value("scalex/deviceName", QSysInfo::machineHostName()).toString());
  name_->setMaxLength(kDeviceNameMax);
  ask_ = new QPushButton(u8("setup.requestAccess"));
  state_ = new QLabel;
  state_->setWordWrap(true);
  auto* f = new QFormLayout(this);
  f->setContentsMargins(0, 0, 0, 0);
  f->addRow(u8("setup.pcName"), name_);
  f->addRow(ask_);
  f->addRow(state_);
  poll_.setInterval(kAccessPollMs);
  connect(&poll_, &QTimer::timeout, this, &ScaleXAccessBox::refresh);
  connect(ask_, &QPushButton::clicked, this, &ScaleXAccessBox::ask);
}

void ScaleXAccessBox::start(const sx::Address& address) {
  delete client_;
  client_ = new ScaleXClient(address, this);
  seenPending_ = false;
  state_->setText(u8("setup.checkingAccess"));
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
    state_->setText(u8("setup.needName"));
    return;
  }
  ask_->setEnabled(false);
  state_->setText(u8("setup.sending"));
  client_->requestAccess(name, [this](const QString& error) {
    if (error.isEmpty()) {
      saveName();
      return refresh();
    }
    state_->setText(u8("setup.notSent").arg(error));
    ask_->setEnabled(true);
  });
}

void ScaleXAccessBox::show(const QJsonObject& me, const QString& error) {
  if (!error.isEmpty()) {
    state_->setText(u8("setup.managerNoAnswer").arg(error));
    return;
  }
  const QString known = me.value("device").toObject().value("name").toString();
  if (!known.isEmpty()) name_->setText(known);  // once sent, only the administrator renames the device
  const sx::Access a = sx::accessState(me);
  switch (a) {
    case sx::Access::Open:
      state_->setText(u8("setup.accessNotNeeded"));
      break;
    case sx::Access::NotRequested:
      // a request that disappears while it was waiting was declined (the administrator deleted it)
      state_->setText(seenPending_ ? u8("setup.rejected") : u8("setup.notRequested"));
      break;
    case sx::Access::Pending:
      seenPending_ = true;
      state_->setText(u8("setup.waiting").arg(known));
      break;
    case sx::Access::Granted:
      state_->setText(u8("setup.granted"));
      break;
    case sx::Access::Revoked:
      state_->setText(u8("setup.revoked"));
      break;
  }
  ask_->setEnabled(a == sx::Access::NotRequested);
  name_->setReadOnly(a != sx::Access::NotRequested);
}

// --------------------------------------------------------------------------------------------- wizard

SetupWizard::SetupWizard(AppState& state, QWidget* parent) : QWizard(parent), state_(state) {
  setWindowTitle(u8("setup.title"));
  setWizardStyle(QWizard::ClassicStyle);  // the other styles draw native chrome that ignores the program's theme
  setOption(QWizard::NoBackButtonOnStartPage);
  setButtonText(QWizard::BackButton, u8("setup.back"));
  setButtonText(QWizard::NextButton, u8("printers.next"));
  setButtonText(QWizard::FinishButton, u8("common.done"));
  setButtonText(QWizard::CancelButton, u8("common.cancel"));
  setPage(PrinterPage, new PrinterStep(state));
  auto* manager = new ManagerStep;
  setPage(ManagerPage, manager);
  setPage(AccessPage, new AccessStep);
  QStringList titles;
  for (int id : pageIds()) titles << page(id)->title();
  const auto number = [this, manager, titles] {  // without the access step there is one less
    const int steps = static_cast<int>(titles.size()) - (manager->own() ? 0 : 1);
    for (int id : pageIds()) page(id)->setTitle(u8("setup.step").arg(id + 1).arg(steps).arg(titles[id]));
  };
  connect(manager, &QWizardPage::completeChanged, this, number);
  number();
}

bool SetupWizard::firstRun() { return !appSettings().contains("printers/mine"); }

void SetupWizard::accept() {
  state_.save();
  QWizard::accept();
}

// --------------------------------------------------------------------------------------------- general settings

QWidget* GeneralSettingsDialog::buildThemeBox() {
  const QSettings s = appSettings();
  themeFile_ = s.value("ui/themeFile").toString();
  if (const QString a = s.value("ui/accent").toString(); theme::isHex(a)) accent_ = a;
  themes_ = new QButtonGroup(this);
  auto* cards = new QGridLayout;
  cards->setSpacing(6);
  auto addCard = [&](const QString& title, const theme::Colors& c) {
    const int i = static_cast<int>(themes_->buttons().size());
    auto* card = new ThemeCard(title, c);
    themes_->addButton(card, i);
    cards->addWidget(card, i / kThemeColumns, i % kThemeColumns);
    return card;
  };
  const QString id = s.value("ui/theme", theme::kDefaultId).toString();
  for (const theme::Builtin& b : theme::builtins()) {
    if (id == b.id || (id.isEmpty() && QString(b.id) == theme::kDefaultId)) shownTheme_ = static_cast<int>(themes_->buttons().size());
    addCard(u8(b.title), b.colors);
  }
  ThemeCard* own = addCard(QFileInfo(themeFile_).completeBaseName(), theme::dark());
  own->setToolTip(QDir::toNativeSeparators(themeFile_));
  own->setHidden(themeFile_.isEmpty());
  if (QString error; !themeFile_.isEmpty() && theme::loadFile(themeFile_, own->colors, error)) shownTheme_ = kFileTheme;
  themes_->button(shownTheme_)->setChecked(true);
  connect(themes_, &QButtonGroup::idClicked, this, &GeneralSettingsDialog::showTheme);

  accents_ = new QButtonGroup(this);
  auto* dots = new QHBoxLayout;
  dots->setSpacing(4);
  dots->addWidget(new QLabel(u8("theme.accent")));
  dots->addSpacing(6);
  auto addDot = [&](const QColor& c, const QString& name) {
    auto* dot = new AccentDot(c, name);
    accents_->addButton(dot, static_cast<int>(accents_->buttons().size()));
    dots->addWidget(dot);
  };
  addDot(theme::color(theme::Accent), u8("theme.accentOfTheme"));
  for (const char* c : kAccents) addDot(QColor(c), c);
  addDot(QColor(), u8("theme.accentOther"));
  dots->addStretch();
  connect(accents_, &QButtonGroup::idClicked, this, &GeneralSettingsDialog::pickAccent);

  auto* load = new QPushButton(u8("theme.load"));
  load->setToolTip(u8("theme.load.tip"));
  connect(load, &QPushButton::clicked, this, &GeneralSettingsDialog::loadTheme);
  auto* save = new QPushButton(u8("theme.save"));
  save->setToolTip(u8("theme.save.tip"));
  connect(save, &QPushButton::clicked, this, &GeneralSettingsDialog::saveTheme);
  auto* files = new QHBoxLayout;
  files->addWidget(load);
  files->addWidget(save);
  files->addStretch();

  auto* box = new QGroupBox(u8("theme.group"));
  auto* v = new QVBoxLayout(box);
  v->addLayout(cards);
  v->addSpacing(8);
  v->addLayout(dots);
  v->addSpacing(8);
  v->addLayout(files);
  v->addStretch();
  connect(this, &QDialog::rejected, this, [] { theme::set(theme::saved()); });  // not applied: as it was
  showTheme();
  return box;
}

void GeneralSettingsDialog::showTheme() {
  auto* card = static_cast<ThemeCard*>(themes_->checkedButton());
  if (themes_->checkedId() == kFileTheme) {  // read anew every time: the file may have been edited meanwhile
    QString error;
    if (!theme::loadFile(themeFile_, card->colors, error)) {
      themes_->button(shownTheme_)->setChecked(true);
      QMessageBox::warning(this, u8("theme.title"), error);
      return;
    }
  }
  shownTheme_ = themes_->checkedId();
  theme::Colors c = card->colors;
  static_cast<AccentDot*>(accents_->button(0))->color = c[theme::Accent];
  int dot = 0;
  if (!accent_.isEmpty()) {
    c[theme::Accent] = QColor(accent_);
    const auto known = std::find_if(std::begin(kAccents), std::end(kAccents), [&](const char* a) { return accent_ == a; });
    dot = 1 + static_cast<int>(known - std::begin(kAccents));  // kOwnAccent: none of them
  }
  static_cast<AccentDot*>(accents_->button(kOwnAccent))->color = dot == kOwnAccent ? QColor(accent_) : QColor();
  accents_->button(dot)->setChecked(true);
  theme::set(c);
}

void GeneralSettingsDialog::loadTheme() {
  const QString path = QFileDialog::getOpenFileName(this, u8("theme.load.title"), themeFile_, "JSON (*.json)");
  if (path.isEmpty()) return;
  auto* own = static_cast<ThemeCard*>(themes_->button(kFileTheme));
  QString error;
  if (!theme::loadFile(path, own->colors, error)) {  // the theme on screen and the file before it stay
    QMessageBox::warning(this, u8("theme.title"), error);
    return;
  }
  themeFile_ = path;
  accent_.clear();  // the file brings its own
  own->setText(QFileInfo(path).completeBaseName());
  own->setToolTip(QDir::toNativeSeparators(path));
  own->show();
  own->setChecked(true);
  showTheme();
}

void GeneralSettingsDialog::saveTheme() {
  const QString path = QFileDialog::getSaveFileName(this, u8("theme.save.title"), "theme.json", "JSON (*.json)");
  if (path.isEmpty()) return;
  QString error;
  if (!theme::saveFile(path, theme::state().colors, error))
    QMessageBox::warning(this, u8("theme.title"), u8("shortcuts.writeFailed").arg(QDir::toNativeSeparators(path)) + '\n' + error);
}

void GeneralSettingsDialog::pickAccent() {
  const int dot = accents_->checkedId();
  if (dot == 0) {
    accent_.clear();
  } else if (dot < kOwnAccent) {
    accent_ = kAccents[dot - 1];
  } else if (const QColor c = QColorDialog::getColor(theme::color(theme::Accent), this, u8("theme.accent")); c.isValid()) {
    accent_ = c.name();
  }
  showTheme();
}

GeneralSettingsDialog::GeneralSettingsDialog(const AppState& state, QWidget* parent) : QDialog(parent) {
  setWindowTitle(u8("setup.general"));
  setMinimumWidth(static_cast<int>(std::lround(kSettingsWidth * theme::fontScale())));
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
    preview_->setText(u8("setup.example").arg(state.outputName("model", 1, nameTemplate()) + ext));
  };
  for (QCheckBox* c : parts_) connect(c, &QCheckBox::toggled, this, updatePreview);
  updatePreview();
  dir_ = new QLineEdit(s.value("output/dir").toString());
  dir_->setPlaceholderText(u8("setup.lastUsed"));
  auto* browse = new QPushButton(u8("setup.browse"));
  connect(browse, &QPushButton::clicked, this, [this, &state] {
    const QString d = QFileDialog::getExistingDirectory(this, u8("setup.sliceFolder"), state.outputDir());
    if (!d.isEmpty()) dir_->setText(QDir::toNativeSeparators(d));
  });
  auto* dirRow = new QHBoxLayout;
  dirRow->addWidget(dir_);
  dirRow->addWidget(browse);

  access_ = new ScaleXAccessBox;
  tempHours_ = new QSpinBox;
  tempHours_->setRange(1, kTempHoursMax);
  tempHours_->setValue(s.value("scalex/tempHours", sx::kTempKeepHours).toInt());

  auto* out = new QGroupBox(u8("setup.outputFile"));
  auto* of = new QFormLayout(out);
  of->addRow(u8("scalex.fileName"), partsBox);
  of->addRow(preview_);
  of->addRow(u8("common.folder"), dirRow);
  manager_ = new ManagerBox;
  manager_->changed = [this] { showAccess(); };
  auto* sending = new QGroupBox(u8("manager.title"));
  auto* sf = new QVBoxLayout(sending);
  sf->addWidget(manager_);
  sf->addWidget(access_);
  auto* tf = new QFormLayout;
  tf->addRow(u8("setup.keepTempHours"), tempHours_);
  sf->addLayout(tf);

  channel_ = new QComboBox;
  channel_->addItem(u8("setup.releases"), "release");
  channel_->addItem(u8("setup.nightly"), "nightly");
  channel_->setCurrentIndex(upd::savedChannel() == upd::Channel::Nightly ? 1 : 0);
  updateOnStart_ = new QCheckBox(u8("setup.checkAtStart"));
  updateOnStart_->setChecked(upd::checkOnStart());
  auto* checkNow = new QPushButton(u8("setup.checkNow"));
  connect(checkNow, &QPushButton::clicked, this, [this] {  // the channel picked here, saved or not
    upd::check(this, channel_->currentData() == "nightly" ? upd::Channel::Nightly : upd::Channel::Release, false);
  });
  auto* updates = new QGroupBox(u8("setup.updates"));
  auto* uf = new QFormLayout(updates);
  uf->addRow(u8("setup.channel"), channel_);
  uf->addRow(updateOnStart_);
  auto* nowRow = new QHBoxLayout;
  nowRow->addWidget(new QLabel(u8("setup.installed").arg(QString(RS_VERSION), QString(RS_GIT_REV))));
  nowRow->addStretch();
  nowRow->addWidget(checkNow);
  uf->addRow(nowRow);

  auto* buttons = new QDialogButtonBox;
  buttons->addButton(u8("common.apply"), QDialogButtonBox::AcceptRole);
  buttons->addButton(u8("common.cancel"), QDialogButtonBox::RejectRole);
  connect(buttons, &QDialogButtonBox::accepted, this, &GeneralSettingsDialog::apply);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto* rest = new QVBoxLayout;
  rest->addWidget(out);
  rest->addWidget(sending);
  rest->addWidget(updates);
  rest->addStretch();
  auto* columns = new QHBoxLayout;
  columns->addWidget(buildThemeBox());
  columns->addLayout(rest, 1);
  auto* v = new QVBoxLayout(this);
  v->addLayout(columns);
  v->addWidget(buttons);
  themes_->button(shownTheme_)->setFocus();  // not the first card, which would look picked as well
  showAccess();
}

// The access is asked from the address in the fields, saved or not.
void GeneralSettingsDialog::showAccess() {
  const bool own = manager_->manager() == sx::Manager::Own;
  access_->setVisible(own);
  const sx::Address a = manager_->address();
  if (own && sx::validateAddress(a.host, a.port).isEmpty()) access_->start(a);
  else access_->stop();
}

QString GeneralSettingsDialog::nameTemplate() const {
  QStringList fields;
  for (const QCheckBox* c : parts_)
    if (c->isChecked()) fields << c->property("field").toString();
  return fields.join('_');
}

void GeneralSettingsDialog::apply() {
  if (!manager_->save()) return;
  QSettings s = appSettings();
  const QString templ = nameTemplate();
  if (templ.isEmpty() || templ == AppState::kOutputTemplateDefault) s.remove("output/name");
  else s.setValue("output/name", templ);
  if (dir_->text().trimmed().isEmpty()) s.remove("output/dir");
  else s.setValue("output/dir", QDir::fromNativeSeparators(dir_->text().trimmed()));
  if (shownTheme_ == kFileTheme) {
    s.setValue("ui/themeFile", themeFile_);  // ui/theme stays: the theme to show if the file is gone one day
  } else {
    s.setValue("ui/theme", QString(theme::builtins()[shownTheme_].id));
    s.remove("ui/themeFile");
  }
  if (accent_.isEmpty()) s.remove("ui/accent");
  else s.setValue("ui/accent", accent_);
  s.setValue("scalex/tempHours", tempHours_->value());
  s.setValue("update/channel", channel_->currentData());
  s.setValue("update/onStart", updateOnStart_->isChecked());
  access_->saveName();
  accept();
}
