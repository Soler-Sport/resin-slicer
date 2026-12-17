#include "ShortcutsDialog.h"
#include "Lang.h"
#include "ThemeColors.h"

#include <QFile>
#include <QSaveFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMessageBox>
#include <QVBoxLayout>

ShortcutsDialog::ShortcutsDialog(std::vector<ShortcutRow> rows, QWidget* parent) : QDialog(parent), rows_(std::move(rows)) {
  setWindowTitle(lang::tr("Горячие клавиши"));
  resize(680, 640);
  auto* v = new QVBoxLayout(this);

  auto* hint = new QLabel(QString::fromUtf8(
      "Нажмите на поле и введите новое сочетание или нажмите на нём боковую кнопку мыши (можно с Ctrl/Alt/Shift). "
      "Одинаковые сочетания у разных действий не принимаются."));
  hint->setObjectName("muted");
  hint->setWordWrap(true);
  v->addWidget(hint);

  table_ = new QTableWidget(static_cast<int>(rows_.size()), 4);
  table_->setHorizontalHeaderLabels({lang::tr("Раздел"), lang::tr("Действие"),
                                     lang::tr("Сочетание"), lang::tr("По умолчанию")});
  table_->verticalHeader()->hide();
  table_->setSelectionMode(QAbstractItemView::NoSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setShowGrid(false);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  table_->setColumnWidth(0, 110);
  table_->setColumnWidth(2, 190);
  for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
    const ShortcutRow& r = rows_[static_cast<size_t>(i)];
    table_->setItem(i, 0, new QTableWidgetItem(r.group));
    table_->setItem(i, 1, new QTableWidgetItem(r.title));
    table_->setItem(i, 3, new QTableWidgetItem(r.def.toString(QKeySequence::NativeText)));
    auto* cell = new QWidget;
    auto* h = new QHBoxLayout(cell);
    h->setContentsMargins(4, 2, 4, 2);
    h->setSpacing(4);
    auto* edit = new QKeySequenceEdit(r.cur);
    edit->setMaximumSequenceLength(1);
    auto* clear = new QPushButton(QString::fromUtf8("✕"));
    clear->setFixedWidth(28);
    clear->setToolTip(lang::tr("Снять сочетание"));
    h->addWidget(edit, 1);
    h->addWidget(clear);
    table_->setCellWidget(i, 2, cell);
    edits_.push_back(edit);
    edit->installEventFilter(this);
    for (QWidget* w : edit->findChildren<QWidget*>()) w->installEventFilter(this);
    connect(edit, &QKeySequenceEdit::keySequenceChanged, this, [this, i](const QKeySequence& s) {
      rows_[static_cast<size_t>(i)].cur = s;
      recheck();
    });
    connect(clear, &QPushButton::clicked, edit, &QKeySequenceEdit::clear);
  }
  v->addWidget(table_, 1);

  status_ = new QLabel;
  status_->setWordWrap(true);
  v->addWidget(status_);

  auto* b = new QHBoxLayout;
  auto* reset = new QPushButton(lang::tr("Сбросить всё"));
  auto* exp = new QPushButton(lang::tr("Экспорт…"));
  auto* imp = new QPushButton(lang::tr("Импорт…"));
  ok_ = new QPushButton(lang::tr("Сохранить"));
  ok_->setObjectName("primary");
  auto* cancel = new QPushButton(lang::tr("Отмена"));
  b->addWidget(reset);
  b->addWidget(exp);
  b->addWidget(imp);
  b->addStretch();
  b->addWidget(cancel);
  b->addWidget(ok_);
  v->addLayout(b);

  connect(reset, &QPushButton::clicked, this, &ShortcutsDialog::resetAll);
  connect(exp, &QPushButton::clicked, this, &ShortcutsDialog::exportJson);
  connect(imp, &QPushButton::clicked, this, &ShortcutsDialog::importJson);
  connect(ok_, &QPushButton::clicked, this, &QDialog::accept);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  recheck();
}

bool ShortcutsDialog::eventFilter(QObject* o, QEvent* e) {
  if (e->type() == QEvent::MouseButtonPress)
    for (QKeySequenceEdit* edit : edits_)
      if (o == edit || edit->isAncestorOf(qobject_cast<QWidget*>(o)))
        if (const QKeySequence s = mouseShortcut(static_cast<QMouseEvent*>(e)); !s.isEmpty()) {
          edit->setKeySequence(s);
          return true;
        }
  return QDialog::eventFilter(o, e);
}

void ShortcutsDialog::recheck() {
  QMap<QString, QStringList> byKey;
  for (const ShortcutRow& r : rows_)
    if (!r.cur.isEmpty()) byKey[r.cur.toString(QKeySequence::PortableText)] << r.title;
  QStringList problems;
  for (size_t i = 0; i < rows_.size(); ++i) {
    const QString key = rows_[i].cur.toString(QKeySequence::PortableText);
    const bool clash = !rows_[i].cur.isEmpty() && byKey.value(key).size() > 1;
    edits_[i]->setStyleSheet(clash ? theme::fill("QLineEdit { border: 1px solid ~#e26a6a; }") : QString());
    if (clash && byKey.contains(key)) {
      problems << QString::fromUtf8("%1 — %2").arg(rows_[i].cur.toString(QKeySequence::NativeText), byKey.value(key).join(" / "));
      byKey.remove(key);
    }
  }
  ok_->setEnabled(problems.isEmpty());
  status_->setText(problems.isEmpty() ? QString()
                                      : lang::tr("<span style='color:#e26a6a'>Конфликт: %1</span>")
                                            .replace("#e26a6a", theme::signal(QColor("#e26a6a")).name())
                                            .arg(problems.join("; ")));
}

void ShortcutsDialog::resetAll() {
  for (size_t i = 0; i < rows_.size(); ++i) edits_[i]->setKeySequence(rows_[i].def);
}

void ShortcutsDialog::exportJson() {
  const QString path = QFileDialog::getSaveFileName(this, lang::tr("Экспорт сочетаний"), "shortcuts.json", "JSON (*.json)");
  if (path.isEmpty()) return;
  QJsonObject map;
  for (const ShortcutRow& r : rows_) map[r.id] = r.cur.toString(QKeySequence::PortableText);
  QJsonObject root;
  root["version"] = 1;
  root["shortcuts"] = map;
  QSaveFile f(path);  // the old file stays until the new one is whole
  if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson()) < 0 || !f.commit())
    QMessageBox::warning(this, windowTitle(), lang::tr("Не удалось записать файл: %1").arg(path));
}

void ShortcutsDialog::importJson() {
  const QString path = QFileDialog::getOpenFileName(this, lang::tr("Импорт сочетаний"), {}, "JSON (*.json)");
  if (path.isEmpty()) return;
  QFile f(path);
  QJsonParseError pe;
  const QJsonDocument doc = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll(), &pe) : QJsonDocument();
  const QJsonObject map = doc.object().value("shortcuts").toObject();
  if (map.isEmpty()) {
    QMessageBox::warning(this, windowTitle(), lang::tr("В файле нет раздела \"shortcuts\": %1").arg(path));
    return;
  }
  for (size_t i = 0; i < rows_.size(); ++i)
    if (map.contains(rows_[i].id))
      edits_[i]->setKeySequence(QKeySequence::fromString(map.value(rows_[i].id).toString(), QKeySequence::PortableText));
}
