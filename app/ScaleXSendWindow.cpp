#include "ScaleXSendWindow.h"
#include "Lang.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QScrollArea>
#include <QStyle>
#include <algorithm>

namespace {

QString u8(const char* s) { return lang::tr(s); }

constexpr int kRefreshMs = 5000;       // the farm list stays live while the window is open
constexpr int kRetryCooldownMs = 800;  // a near-instant failure must not make the retry button flicker

const char* kWindowStyle = R"(
QFrame#sxCard { background: #262626; border: 1px solid #343434; border-radius: 6px; }
QFrame#sxCard:hover { border-color: #4a4a4a; }
QFrame#sxCard[selected="true"] { background: #1d2733; border-color: #1a8cff; }
QLabel#sxName { font-size: 13px; font-weight: 600; color: #f3f5f8; }
QLabel#sxMeta { color: #8a8f98; }
QLabel#sxFit { font-size: 11px; color: #6fbf8e; }
QLabel#sxFit[fit="no"] { color: #e08a8a; }
QLabel#sxState { font-size: 11px; font-weight: 600; padding: 2px 8px; border-radius: 9px; background: #2e2e2e; color: #8a8f98; }
QLabel#sxState[state="ready"] { background: #1d3328; color: #4cc38a; }
QLabel#sxState[state="busy"] { background: #3a2f1a; color: #f7c277; }
QLabel#sxRec { color: #8a8f98; }
QLabel#sxNotice { background: #22262c; border: 1px solid #333a44; border-radius: 6px; padding: 8px 10px; color: #c9cdd2; }
QLabel#sxEyebrow { color: #6b8fb8; font-size: 10px; font-weight: 600; letter-spacing: 1px; }
QLabel#sxProgressText { color: #9aa0a8; font-size: 11px; }
QProgressBar#sxBar { background: #2c2c2c; border: 0; border-radius: 3px; min-height: 6px; max-height: 6px; }
QProgressBar#sxBar::chunk { background: #1a8cff; border-radius: 3px; }
QProgressBar#sxBar[phase="done"]::chunk, QProgressBar#sxBar[phase="queued_prepared"]::chunk { background: #4cc38a; }
QProgressBar#sxBar[phase="error"]::chunk { background: #d9534f; }
QPushButton#sxRetry { padding: 2px 10px; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)";

QLabel* label(const QString& text, const char* object) {
  auto* l = new QLabel(text);
  l->setObjectName(object);
  return l;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- card

ScaleXPrinterCard::ScaleXPrinterCard(const QJsonObject& printer, qint64 fileSize, bool patchable, QWidget* parent)
    : QFrame(parent), fileSize_(fileSize), patchable_(patchable) {
  setObjectName("sxCard");
  setCursor(Qt::PointingHandCursor);
  // a grid: the box, the printer's texts and its state on top; the recommendations and the progress below start
  // under the name and run to the right edge of the card
  auto* grid = new QGridLayout(this);
  grid->setContentsMargins(10, 8, 10, 8);
  grid->setHorizontalSpacing(10);
  grid->setVerticalSpacing(0);
  grid->setColumnStretch(1, 1);
  box_ = new QCheckBox;
  grid->addWidget(box_, 0, 0, Qt::AlignTop);
  auto* names = new QVBoxLayout;
  names->setSpacing(1);
  grid->addLayout(names, 0, 1);
  state_ = label({}, "sxState");
  grid->addWidget(state_, 0, 2, Qt::AlignTop);
  auto* body = new QVBoxLayout;
  body->setSpacing(0);
  grid->addLayout(body, 1, 1, 1, 2);

  name_ = label({}, "sxName");
  meta_ = label({}, "sxMeta");
  fit_ = label({}, "sxFit");
  names->addWidget(name_);
  names->addWidget(meta_);
  names->addWidget(fit_);
  // the texts let a click through to the card, which toggles the selection
  for (QLabel* l : {name_, meta_, fit_, state_}) l->setAttribute(Qt::WA_TransparentForMouseEvents);

  recRow_ = new QWidget;
  auto* rl = new QHBoxLayout(recRow_);
  rl->setContentsMargins(0, 4, 0, 0);
  rl->setSpacing(6);
  rec_ = new QCheckBox(u8("применить рекомендации:"));
  recText_ = label({}, "sxRec");
  rl->addWidget(rec_);
  rl->addWidget(recText_, 1);
  recRow_->hide();
  body->addWidget(recRow_);

  progressRow_ = new QWidget;
  auto* pl = new QVBoxLayout(progressRow_);
  pl->setContentsMargins(0, 6, 0, 0);
  pl->setSpacing(4);
  bar_ = new QProgressBar;
  bar_->setObjectName("sxBar");
  bar_->setRange(0, 100);
  bar_->setTextVisible(false);
  auto* pr = new QHBoxLayout;
  pr->setSpacing(8);
  progressText_ = label({}, "sxProgressText");
  progressText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // long errors wrap, not widen
  retry_ = new QPushButton(u8("Повторить"));
  retry_->setObjectName("sxRetry");
  retry_->hide();
  pr->addWidget(progressText_, 1);
  pr->addWidget(retry_);
  pl->addWidget(bar_);
  pl->addLayout(pr);
  progressRow_->hide();
  body->addWidget(progressRow_);

  connect(box_, &QCheckBox::toggled, this, [this](bool on) {
    restyle(this, "selected", on ? "true" : "false");
    // the recommendations only matter for a printer that is being sent to: on by default once it is chosen
    const bool rec = on && patchable_ && sx::hasRecommendations(printer_);
    recRow_->setVisible(rec);
    if (rec) rec_->setChecked(true);
    emit toggled();
  });
  connect(retry_, &QPushButton::clicked, this, [this] {
    retry_->setEnabled(false);
    emit retryRequested(id());
  });
  apply(printer);
}

void ScaleXPrinterCard::restyle(QWidget* w, const char* prop, const QVariant& v) {
  w->setProperty(prop, v);
  w->style()->unpolish(w);
  w->style()->polish(w);
}

void ScaleXPrinterCard::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && box_->isEnabled()) {
    box_->toggle();
    e->accept();
    return;
  }
  QFrame::mousePressEvent(e);
}

void ScaleXPrinterCard::apply(const QJsonObject& printer) {
  printer_ = printer;
  name_->setText(sx::printerName(printer));
  const QString model = sx::printerModel(printer), ip = sx::printerIp(printer);
  meta_->setText(model.isEmpty() && ip.isEmpty() ? QString() : model + u8(" — ") + ip);

  const sx::MemoryFit fit = sx::memoryFit(printer, fileSize_);
  fit_->setVisible(fit.known);
  fit_->setText(fit.text);
  restyle(fit_, "fit", fit.fits ? "yes" : "no");

  const QJsonObject status = printer.value("status").toObject();
  QString state, text;
  if (status.isEmpty() || !status.value("online").toBool(true)) {
    state = "offline";
    text = u8("Оффлайн");
  } else if (sx::isUploading(printer)) {
    state = "busy";
    text = u8("Загружается");
  } else if (sx::isBusy(printer)) {
    state = "busy";
    text = u8("Печатает");
  } else {
    state = "ready";
    text = printer.value("operatorPrepared").toBool() ? u8("Доступен и подготовлен") : u8("Доступен");
  }
  state_->setText(text);
  restyle(state_, "state", state);

  const bool rec = patchable_ && sx::hasRecommendations(printer);
  recText_->setText(sx::recommendationSummary(printer));
  recRow_->setVisible(rec && box_->isChecked());
}

bool ScaleXPrinterCard::matches(bool onlineOnly, bool hideBusy, bool machineOnly, const QString& machine) const {
  if (onlineOnly && !sx::isOnline(printer_)) return false;
  if (hideBusy && sx::isBusy(printer_)) return false;
  if (machineOnly && !sx::matchesMachine(printer_, machine)) return false;
  return true;
}

void ScaleXPrinterCard::lockForSend() {
  box_->setEnabled(false);
  rec_->setEnabled(false);
  retry_->hide();
  progressRow_->show();
  restyle(bar_, "phase", "sending");
  bar_->setRange(0, 0);
  progressText_->setText(u8("В очереди…"));
}

void ScaleXPrinterCard::setProgress(const QString& phase, double percent, const QString& message) {
  restyle(bar_, "phase", phase);
  progressText_->setText(message);
  progressText_->setToolTip(message);
  // only an error may need several lines: a wrapping label reserves height it does not use
  progressText_->setWordWrap(phase == "error");
  const bool terminal = phase != "sending";
  retry_->setVisible(phase == "error");
  if (phase == "error") {
    retry_->setEnabled(false);
    QTimer::singleShot(kRetryCooldownMs, retry_, [r = retry_] { r->setEnabled(true); });
  }
  if (terminal || percent >= 0) {
    bar_->setRange(0, 100);
    bar_->setValue(terminal ? 100 : std::clamp(static_cast<int>(percent), 4, 100));
  } else {
    bar_->setRange(0, 0);  // unknown: a moving bar
  }
  if (terminal) {
    // the card can be chosen again: after a success for another send, after an error to deselect it
    box_->setEnabled(true);
    rec_->setEnabled(true);
    if (phase != "error") box_->setChecked(false);
  }
}

// ---------------------------------------------------------------------------------------------------- window

ScaleXSendWindow::ScaleXSendWindow(const Input& in, QWidget* parent)
    : QWidget(parent, Qt::Window), in_(in), draft_(std::make_shared<ScaleXUpload::Draft>()) {
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(u8("Отправка в ScaleX — ") + in_.name);
  setStyleSheet(kWindowStyle);
  resize(760, 820);
  const QFileInfo fi(in_.file);
  if (fi.isFile()) fileSize_ = fi.size();
  client_ = new ScaleXClient(sx::loadAddress(), this);
  buildUi();

  refresh_.setInterval(kRefreshMs);
  connect(&refresh_, &QTimer::timeout, this, &ScaleXSendWindow::fetchPrinters);
  fetchPrinters();
  if (!in_.models.isEmpty()) {
    compText_->setText(u8("Состав: подбираю складские артикулы для моделей стола…"));
    compText_->show();
    client_->fetchComponents([this](const QVector<QJsonObject>& c, const QString& err) { onComponents(c, err); });
  }
}

void ScaleXSendWindow::buildUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 16, 20, 16);
  root->setSpacing(8);
  auto* eyebrow = label(u8("SCALEX LAN MANAGER · ОТПРАВКА · ") + client_->address().host + ":" +
                            QString::number(client_->address().port),
                        "sxEyebrow");
  auto* title = label(u8("Куда отправить файл?"), "bigTitle");
  loading_ = label(u8("Загружаю список принтеров с ScaleX…"), "muted");
  loading_->setWordWrap(true);
  // the texts above the form keep their height: only the form (or, while loading, the empty space) grows
  for (QLabel* l : {eyebrow, title, loading_}) {
    l->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    root->addWidget(l);
  }

  form_ = new QWidget;
  auto* form = new QVBoxLayout(form_);
  form->setContentsMargins(0, 0, 0, 0);
  form->setSpacing(8);
  form_->hide();
  root->addWidget(form_, 1);
  root->addStretch(0);

  const QString info = fileSize_ >= 0 ? u8("Имя файла · %1 МБ").arg(fileSize_ / 1048576.0, 0, 'f', 1) : u8("Имя файла");
  form->addWidget(label(info.toUpper(), "caption"));
  name_ = new QLineEdit(in_.name);
  form->addWidget(name_);

  machine_ = label(u8("Нарезано под: ") + in_.machine, "sxNotice");
  machine_->setVisible(!in_.machine.isEmpty());
  form->addWidget(machine_);

  compText_ = label({}, "sxNotice");
  compText_->setWordWrap(true);
  compText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  compText_->hide();
  form->addWidget(compText_);
  choicesBox_ = new QWidget;
  choicesLay_ = new QVBoxLayout(choicesBox_);
  choicesLay_->setContentsMargins(0, 0, 0, 0);
  choicesLay_->setSpacing(4);
  choicesBox_->hide();
  form->addWidget(choicesBox_);

  test_ = new QCheckBox(u8("Тестовая печать — без учёта склада (состав не сохраняется)"));
  connect(test_, &QCheckBox::toggled, choicesBox_, [this](bool on) { choicesBox_->setEnabled(!on); });
  form->addWidget(test_);

  auto* filters = new QHBoxLayout;
  onlineOnly_ = new QCheckBox(u8("Показывать включённые"));
  hideBusy_ = new QCheckBox(u8("Скрывать занятые"));
  machineOnly_ = new QCheckBox(u8("Подходит под файл"));
  for (QCheckBox* c : {onlineOnly_, hideBusy_, machineOnly_}) {
    c->setChecked(true);
    connect(c, &QCheckBox::toggled, this, &ScaleXSendWindow::render);
    filters->addWidget(c);
  }
  machineOnly_->setVisible(!in_.machine.isEmpty());
  filters->addStretch();
  form->addLayout(filters);

  auto* tools = new QHBoxLayout;
  auto* all = new QPushButton(u8("Выбрать все видимые"));
  auto* none = new QPushButton(u8("Снять всё"));
  connect(all, &QPushButton::clicked, this, [this] {
    for (ScaleXPrinterCard* c : std::as_const(cards_))
      if (c->isVisible() && c->selectable()) c->setChecked(true);
  });
  connect(none, &QPushButton::clicked, this, [this] {
    for (ScaleXPrinterCard* c : std::as_const(cards_))
      if (c->selectable()) c->setChecked(false);
  });
  count_ = label(u8("Выбрано: 0"), "muted");
  tools->addWidget(all);
  tools->addWidget(none);
  tools->addStretch();
  tools->addWidget(count_);
  form->addLayout(tools);

  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  listHost_ = new QWidget;
  listHost_->setObjectName("root");
  list_ = new QVBoxLayout(listHost_);
  list_->setContentsMargins(0, 0, 4, 0);
  list_->setSpacing(6);
  list_->addStretch();
  scroll->setWidget(listHost_);
  form->addWidget(scroll, 1);

  auto* actions = new QHBoxLayout;
  actions->addStretch();
  closeBtn_ = new QPushButton(u8("Закрыть"));
  startBtn_ = new QPushButton(u8("Загрузить и запустить"));
  sendBtn_ = new QPushButton(u8("Загрузить"));
  sendBtn_->setObjectName("primary");
  sendBtn_->setMinimumWidth(120);
  for (QPushButton* b : {closeBtn_, startBtn_, sendBtn_}) actions->addWidget(b);
  form->addLayout(actions);
  connect(closeBtn_, &QPushButton::clicked, this, &QWidget::close);
  connect(sendBtn_, &QPushButton::clicked, this, [this] { send(false); });
  connect(startBtn_, &QPushButton::clicked, this, [this] { send(true); });
  connect(name_, &QLineEdit::returnPressed, sendBtn_, &QPushButton::click);
  updateCount();
}

void ScaleXSendWindow::fetchPrinters() {
  if (fetching_) return;
  fetching_ = true;
  client_->fetchPrinters([this](const QVector<QJsonObject>& p, const QString& err) {
    fetching_ = false;
    onPrinters(p, err);
  });
}

void ScaleXSendWindow::onPrinters(const QVector<QJsonObject>& printers, const QString& error) {
  if (!error.isEmpty()) {
    if (!loaded_) {  // a failed background refresh keeps the last list
      loading_->setText(u8("Не удалось получить список принтеров с ScaleX (%1:%2): %3\n"
                           "Проверьте, что ScaleX LAN Manager запущен. Адрес меняется в «Все параметры принтера и печати» → "
                           "«Отправка (ScaleX)». Повторяю каждые 5 с…")
                            .arg(client_->address().host)
                            .arg(client_->address().port)
                            .arg(error));
      QTimer::singleShot(kRefreshMs, this, &ScaleXSendWindow::fetchPrinters);
    }
    return;
  }
  loaded_ = true;
  loading_->hide();
  form_->show();
  const bool patchable = in_.file.endsWith(".ctb", Qt::CaseInsensitive);
  for (const QJsonObject& p : printers) {
    const QString id = sx::printerId(p);
    if (id.isEmpty()) continue;
    if (ScaleXPrinterCard* c = cards_.value(id)) {
      c->apply(p);
      continue;
    }
    // every card gets its parent at once: a card the filters never show must not become a window of its own
    auto* c = new ScaleXPrinterCard(p, fileSize_, patchable, listHost_);
    c->hide();
    connect(c, &ScaleXPrinterCard::toggled, this, &ScaleXSendWindow::updateCount);
    connect(c, &ScaleXPrinterCard::retryRequested, this, [this](const QString& pid) {
      if (ScaleXPrinterCard* card = cards_.value(pid)) startUpload(card);
    });
    cards_.insert(id, c);
  }
  render();
  if (!refresh_.isActive() && !closing_) refresh_.start();
}

void ScaleXSendWindow::onComponents(const QVector<QJsonObject>& components, const QString& error) {
  if (!error.isEmpty()) {
    compText_->setText(u8("Состав: склад ScaleX недоступен (%1), состав не будет сохранён").arg(error));
    return;
  }
  composition_ = sx::matchComposition(in_.models, components);

  // one choice per name that several articles share: which one leaves the stock is the operator's decision
  while (QLayoutItem* it = choicesLay_->takeAt(0)) {
    if (it->widget()) it->widget()->deleteLater();
    delete it;
  }
  choices_.clear();
  for (const sx::Ambiguous& a : composition_.ambiguous) {
    auto* row = new QWidget;
    auto* rl = new QHBoxLayout(row);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(new QLabel(u8("%1 ×%2:").arg(a.model).arg(a.quantity)));
    auto* combo = new QComboBox;
    for (const QJsonObject& c : a.candidates)
      combo->addItem(c.value("code").toString().isEmpty() ? sx::componentLabel(c) : c.value("code").toString(), c);
    rl->addWidget(combo, 1);
    choices_.insert(a.model, combo);
    choicesLay_->addWidget(row);
  }
  choicesBox_->setVisible(!composition_.ambiguous.isEmpty());

  QStringList parts;
  QString tip;
  if (!composition_.matched.isEmpty()) {
    QStringList items;
    for (const auto& [c, n] : composition_.matched) items << u8("%1 ×%2").arg(sx::componentLabel(c)).arg(n);
    parts << u8("Состав: ") + items.join(", ");
  } else if (composition_.ambiguous.isEmpty()) {
    parts << u8("Состав: ни одна модель стола не совпала со складским артикулом");
  }
  if (!composition_.ambiguous.isEmpty())
    parts << u8("Несколько артикулов с одним названием (%1) — выберите нужный ниже:").arg(composition_.ambiguous.size());
  if (!composition_.unmatched.isEmpty()) {
    QStringList shown, distinct;
    for (const QString& n : composition_.unmatched)
      if (!distinct.contains(n)) distinct << n;
    for (const QString& n : distinct) {
      const int copies = static_cast<int>(composition_.unmatched.count(n));
      QString item = copies == 1 ? n : u8("%1 ×%2").arg(n).arg(copies);
      const QStringList similar = sx::similarComponents(n, components);
      if (!similar.isEmpty()) item += u8(" (на складе есть похожие: %1)").arg(similar.join(" / "));
      shown << item;
    }
    const QString detail = u8("Без совпадения (%1): %2").arg(composition_.unmatched.size()).arg(shown.join(", "));
    if (distinct.size() > 3) {  // a whole plate of unknown parts: by article, the details in the tool tip
      QStringList groups;
      for (const auto& [article, n] : sx::summarizeUnmatched(composition_.unmatched)) groups << u8("%1 ×%2").arg(article).arg(n);
      parts << u8("Без совпадения (%1): %2 — подробности во всплывающей подсказке")
                   .arg(composition_.unmatched.size())
                   .arg(groups.join(", "));
      tip = detail;
    } else {
      parts << detail;
    }
  }
  compText_->setText(parts.join('\n'));
  compText_->setToolTip(tip);
  compText_->show();
}

void ScaleXSendWindow::render() {
  while (list_->count() > 1) list_->takeAt(0);  // the cards stay children of the list; only the layout is rebuilt
  QVector<ScaleXPrinterCard*> ordered(cards_.begin(), cards_.end());
  std::sort(ordered.begin(), ordered.end(), [](ScaleXPrinterCard* a, ScaleXPrinterCard* b) {
    return QString::localeAwareCompare(sx::printerName(a->printer()).toLower(), sx::printerName(b->printer()).toLower()) < 0;
  });
  const bool machineOnly = machineOnly_->isChecked() && !in_.machine.isEmpty();
  for (ScaleXPrinterCard* c : ordered) {
    // a card that is sending or shows a result stays whatever the filters say (an upload makes its printer busy)
    const bool show = c->showsProgress() || c->matches(onlineOnly_->isChecked(), hideBusy_->isChecked(), machineOnly, in_.machine);
    c->setVisible(show);
    if (show) list_->insertWidget(list_->count() - 1, c);
  }
  updateCount();
}

void ScaleXSendWindow::updateCount() {
  int n = 0;
  for (ScaleXPrinterCard* c : std::as_const(cards_))
    if (c->isChecked() && c->selectable()) ++n;
  count_->setText(u8("Выбрано: %1").arg(n));
  sendBtn_->setEnabled(n > 0 && fileSize_ >= 0);
  startBtn_->setEnabled(n > 0 && fileSize_ >= 0);
}

void ScaleXSendWindow::selectFirst(int n) {
  for (int i = 0; i < list_->count() && n > 0; ++i)
    if (auto* c = qobject_cast<ScaleXPrinterCard*>(list_->itemAt(i)->widget()); c && c->selectable()) {
      c->setChecked(true);
      --n;
    }
}

bool ScaleXSendWindow::uploadTo(const QString& ips) {
  const QStringList wanted = ips.split(',', Qt::SkipEmptyParts);
  bool any = false;
  for (ScaleXPrinterCard* c : std::as_const(cards_))
    if (wanted.contains(sx::printerIp(c->printer())) && c->selectable()) {
      c->setChecked(true);
      any = true;
    }
  if (any) send(false);
  return any;
}

QString ScaleXSendWindow::uploadName() {
  QString name = name_->text().trimmed();
  if (name.isEmpty()) name = in_.name;
  const QString ext = "." + QFileInfo(in_.file).suffix();
  if (ext.size() > 1 && !name.endsWith(ext, Qt::CaseInsensitive)) name += ext;
  name = sx::sanitizeUploadName(name);
  name_->setText(name);  // what is actually sent
  return name;
}

void ScaleXSendWindow::send(bool startPrint) {
  QVector<ScaleXPrinterCard*> chosen;
  for (ScaleXPrinterCard* c : std::as_const(cards_))
    if (c->isChecked() && c->selectable()) chosen << c;
  if (chosen.isEmpty()) return;
  const QString name = uploadName();
  const bool test = test_->isChecked();
  // the composition replaces what ScaleX has for this name: once per name from this window
  if (!test && !compositionSaved_.contains(name)) {
    compositionSaved_ << name;
    saveComposition(name);
  }
  for (ScaleXPrinterCard* c : chosen) {
    params_[c->id()] = {name, startPrint, test};
    startUpload(c);
  }
  updateCount();
}

void ScaleXSendWindow::startUpload(ScaleXPrinterCard* card) {
  const Params p = params_.value(card->id());
  if (p.name.isEmpty()) return;
  if (draftName_ != p.name) {  // the server keeps the draft under the name it was given
    draft_ = std::make_shared<ScaleXUpload::Draft>();
    draftName_ = p.name;
  }
  ScaleXUpload::Job job;
  job.file = in_.file;
  job.name = p.name;
  job.printer = card->printer();
  job.applyRec = card->applyRecommendations();
  job.startPrint = p.start;
  job.testPrint = p.test;
  card->lockForSend();
  render();  // a card that the filters had hidden comes back with its progress
  auto* up = new ScaleXUpload(client_, job, draft_, this);
  ++active_;
  QPointer<ScaleXPrinterCard> c(card);
  connect(up, &ScaleXUpload::progress, this, [this, c, up](const QString& phase, double pct, const QString& msg) {
    if (c) c->setProgress(phase, pct, msg);
    if (phase == "sending") return;
    up->deleteLater();
    updateCount();
    fetchPrinters();  // the printer's state ("Загружается") is stale now: ask at once instead of in 5 s
    if (--active_ > 0) return;
    emit allDone();
    if (closing_) deleteLater();  // the window was closed during the upload
  });
  // started from the event loop: an upload that fails at once must not count as the end of the whole batch
  // while the next cards of the same send are not started yet
  QTimer::singleShot(0, up, &ScaleXUpload::start);
}

void ScaleXSendWindow::saveComposition(const QString& fileName) {
  // components of the two warehouses have their own ids and are saved each under its own context
  QHash<QString, QVector<std::pair<QString, int>>> byContext;
  auto add = [&byContext](const QJsonObject& c, int n) {
    const QString ctx = c.value("warehouseContext").toString().isEmpty() ? QStringLiteral("warehouse")
                                                                          : c.value("warehouseContext").toString();
    const QString id = c.value("id").isDouble() ? QString::number(c.value("id").toDouble(), 'g', 15) : c.value("id").toString();
    auto& list = byContext[ctx];
    auto it = std::find_if(list.begin(), list.end(), [&](const auto& e) { return e.first == id; });
    if (it != list.end()) it->second += n;
    else list.append({id, n});
  };
  for (const auto& [c, n] : composition_.matched) add(c, n);
  for (const sx::Ambiguous& a : composition_.ambiguous) {
    QComboBox* combo = choices_.value(a.model);
    add(combo ? combo->currentData().toJsonObject() : a.candidates.first(), a.quantity);
  }
  for (auto it = byContext.cbegin(); it != byContext.cend(); ++it) {
    if (it.value().isEmpty()) continue;  // never an empty write: it would wipe a composition set by hand
    QPointer<QLabel> text(compText_);
    client_->saveComposition(fileName, it.value(), it.key(), [text](const QString& err) {
      if (!err.isEmpty() && text) text->setText(text->text() + u8("\n✖ Состав не сохранён: ") + err);
    });
  }
}

void ScaleXSendWindow::closeEvent(QCloseEvent* e) {
  if (active_ > 0) {
    // nothing is lost by closing: the uploads go on and the window goes away when they end
    closing_ = true;
    refresh_.stop();
    hide();
    e->ignore();
    return;
  }
  QWidget::closeEvent(e);
}
