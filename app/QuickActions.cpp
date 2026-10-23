#include "QuickActions.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>

namespace {

QJsonObject toJson(const QuickProfile& p) {
  QJsonObject scale{{"on", p.scale}, {"mode", p.scaleMode == 1 ? "size" : "percent"}, {"percent", p.scalePercent},
                    {"axis", p.scaleAxis}, {"size", p.scaleSize}};
  QJsonObject orient{{"on", p.orient}, {"rot", QJsonArray{p.rotX, p.rotY, p.rotZ}}};
  QJsonObject exp{{"on", p.exportModel}, {"ask", p.exportAsk}, {"dir", p.exportDir}};
  QJsonObject save{{"on", p.saveSlice}, {"ask", p.saveAsk}, {"dir", p.saveDir}};
  return QJsonObject{{"name", p.name}, {"scale", scale}, {"orient", orient}, {"layout", p.layout},
                     {"exportModel", exp}, {"saveSlice", save}, {"openManager", p.openManager}};
}

QuickProfile fromJson(const QJsonObject& o) {
  QuickProfile p;
  p.name = o.value("name").toString(p.name);
  const QJsonObject s = o.value("scale").toObject();
  p.scale = s.value("on").toBool(p.scale);
  p.scaleMode = s.value("mode").toString() == "size" ? 1 : 0;
  p.scalePercent = s.value("percent").toDouble(p.scalePercent);
  p.scaleAxis = std::clamp(s.value("axis").toInt(p.scaleAxis), 0, 2);
  p.scaleSize = s.value("size").toDouble(p.scaleSize);
  const QJsonObject r = o.value("orient").toObject();
  p.orient = r.value("on").toBool(p.orient);
  const QJsonArray rot = r.value("rot").toArray();
  if (rot.size() == 3) {
    p.rotX = rot[0].toDouble();
    p.rotY = rot[1].toDouble();
    p.rotZ = rot[2].toDouble();
  }
  p.layout = o.value("layout").toBool(p.layout);
  const QJsonObject e = o.value("exportModel").toObject();
  p.exportModel = e.value("on").toBool(p.exportModel);
  p.exportAsk = e.value("ask").toBool(p.exportAsk);
  p.exportDir = e.value("dir").toString();
  const QJsonObject v = o.value("saveSlice").toObject();
  p.saveSlice = v.value("on").toBool(p.saveSlice);
  p.saveAsk = v.value("ask").toBool(p.saveAsk);
  p.saveDir = v.value("dir").toString();
  p.openManager = o.value("openManager").toBool(p.openManager);
  return p;
}

}  // namespace

QString QuickSettings::filePath() {
  // RS_QUICK_CONFIG points the settings elsewhere (used by automated checks, never touches the user's file)
  const QString override = qEnvironmentVariable("RS_QUICK_CONFIG");
  if (!override.isEmpty()) return override;
  return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("quick_actions.json");
}

bool QuickSettings::load(QString* err) {
  QFile f(filePath());
  if (!f.exists()) return true;  // first run: defaults
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QString::fromUtf8("Не удалось открыть %1").arg(f.fileName());
    return false;
  }
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if (doc.isNull() || !doc.isObject()) {
    if (err) *err = QString::fromUtf8("Ошибка разбора %1: %2").arg(f.fileName(), pe.errorString());
    return false;
  }
  std::vector<QuickProfile> list;
  for (const QJsonValue& v : doc.object().value("profiles").toArray()) list.push_back(fromJson(v.toObject()));
  if (list.empty()) {
    if (err) *err = QString::fromUtf8("В %1 нет профилей").arg(f.fileName());
    return false;
  }
  profiles = std::move(list);
  current = std::clamp(doc.object().value("current").toInt(0), 0, static_cast<int>(profiles.size()) - 1);
  return true;
}

bool QuickSettings::save(QString* err) const {
  QDir().mkpath(QFileInfo(filePath()).absolutePath());
  QJsonArray arr;
  for (const QuickProfile& p : profiles) arr.append(toJson(p));
  QJsonObject root{{"version", 1}, {"current", current}, {"profiles", arr}};
  QFile f(filePath());
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(QJsonDocument(root).toJson()) < 0) {
    if (err) *err = QString::fromUtf8("Не удалось записать %1").arg(f.fileName());
    return false;
  }
  return true;
}

// --------------------------------------------------------------------------- dialog

namespace {

QDoubleSpinBox* spin(double lo, double hi, double step, int dec, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  return s;
}

}  // namespace

QLineEdit* QuickActionsDialog::dirRow(QFormLayout* form, const QString& label) {
  auto* row = new QWidget;
  auto* h = new QHBoxLayout(row);
  h->setContentsMargins(0, 0, 0, 0);
  auto* edit = new QLineEdit;
  edit->setPlaceholderText(QString::fromUtf8("Папка"));
  auto* browse = new QPushButton("…");
  browse->setFixedWidth(34);
  h->addWidget(edit, 1);
  h->addWidget(browse);
  form->addRow(label, row);
  connect(browse, &QPushButton::clicked, this, [this, edit] {
    const QString d = QFileDialog::getExistingDirectory(this, QString::fromUtf8("Папка"), edit->text());
    if (!d.isEmpty()) edit->setText(d);
  });
  return edit;
}

QuickActionsDialog::QuickActionsDialog(QuickSettings settings, QWidget* parent) : QDialog(parent), s_(std::move(settings)) {
  setWindowTitle(QString::fromUtf8("Быстрые действия"));
  resize(560, 720);
  auto* root = new QVBoxLayout(this);

  auto* top = new QHBoxLayout;
  top->addWidget(new QLabel(QString::fromUtf8("Профиль")));
  profile_ = new QComboBox;
  top->addWidget(profile_, 1);
  auto* add = new QPushButton(QString::fromUtf8("Новый"));
  auto* ren = new QPushButton(QString::fromUtf8("Переименовать"));
  auto* del = new QPushButton(QString::fromUtf8("Удалить"));
  for (auto* b : {add, ren, del}) top->addWidget(b);
  root->addLayout(top);

  auto* hint = new QLabel(QString::fromUtf8(
      "Шаги выполняются по порядку для выбранных моделей (если ничего не выбрано, для всех). "
      "Ctrl+D запускает текущий профиль."));
  hint->setObjectName("muted");
  hint->setWordWrap(true);
  root->addWidget(hint);

  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* bv = new QVBoxLayout(body);
  scroll->setWidget(body);
  root->addWidget(scroll, 1);

  auto group = [&](const QString& title, QCheckBox*& on) {
    auto* g = new QGroupBox;
    auto* gv = new QVBoxLayout(g);
    on = new QCheckBox(title);
    gv->addWidget(on);
    auto* form = new QFormLayout;
    gv->addLayout(form);
    bv->addWidget(g);
    return form;
  };

  auto* fs = group(QString::fromUtf8("2. Масштаб"), scaleOn_);
  scaleMode_ = new QComboBox;
  scaleMode_->addItem(QString::fromUtf8("в процентах"));
  scaleMode_->addItem(QString::fromUtf8("до заданного размера"));
  scalePercent_ = spin(1, 5000, 5, 1, " %");
  scaleAxis_ = new QComboBox;
  for (const char* a : {"X", "Y", "Z"}) scaleAxis_->addItem(a);
  scaleSize_ = spin(0.1, 5000, 1, 2, QString::fromUtf8(" мм"));
  fs->addRow(QString::fromUtf8("Режим"), scaleMode_);
  fs->addRow(QString::fromUtf8("Коэффициент"), scalePercent_);
  fs->addRow(QString::fromUtf8("Ось размера"), scaleAxis_);
  fs->addRow(QString::fromUtf8("Размер"), scaleSize_);

  auto* fo = group(QString::fromUtf8("3. Ориентация (заданные углы)"), orientOn_);
  rotX_ = spin(-360, 360, 5, 1, "°");
  rotY_ = spin(-360, 360, 5, 1, "°");
  rotZ_ = spin(-360, 360, 5, 1, "°");
  fo->addRow(QString::fromUtf8("Вокруг X"), rotX_);
  fo->addRow(QString::fromUtf8("Вокруг Y"), rotY_);
  fo->addRow(QString::fromUtf8("Вокруг Z"), rotZ_);

  group(QString::fromUtf8("7. Авто-раскладка"), layoutOn_);

  auto* fe = group(QString::fromUtf8("8. Экспорт модели (STL)"), exportOn_);
  exportAsk_ = new QCheckBox(QString::fromUtf8("Спрашивать путь"));
  fe->addRow(exportAsk_);
  exportDir_ = dirRow(fe, QString::fromUtf8("Папка"));

  auto* fv = group(QString::fromUtf8("10. Сохранение нарезки"), saveOn_);
  saveAsk_ = new QCheckBox(QString::fromUtf8("Спрашивать путь"));
  fv->addRow(saveAsk_);
  saveDir_ = dirRow(fv, QString::fromUtf8("Папка"));

  group(QString::fromUtf8("11. Открыть выбор принтеров (ScaleX) после сохранения"), managerOn_);

  auto* later = new QGroupBox(QString::fromUtf8("Шаги, которых пока нет в программе"));
  auto* lv = new QVBoxLayout(later);
  for (const char* t : {"1. Ремонт сетки", "4. Выдалбливание", "5. Заполнение", "6. Опоры", "9. Экспорт проекта"}) {
    auto* c = new QCheckBox(QString::fromUtf8(t));
    c->setEnabled(false);
    lv->addWidget(c);
  }
  bv->addWidget(later);
  bv->addStretch();

  auto* b = new QHBoxLayout;
  auto* save = new QPushButton(QString::fromUtf8("Сохранить"));
  auto* run = new QPushButton(QString::fromUtf8("Сохранить и запустить"));
  run->setObjectName("primary");
  auto* cancel = new QPushButton(QString::fromUtf8("Отмена"));
  b->addStretch();
  b->addWidget(cancel);
  b->addWidget(save);
  b->addWidget(run);
  root->addLayout(b);

  fillCombo();
  push();

  connect(profile_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (loading_ || i < 0) return;
    pull();
    s_.current = i;
    push();
  });
  connect(add, &QPushButton::clicked, this, [this] {
    bool ok = false;
    const QString n = QInputDialog::getText(this, windowTitle(), QString::fromUtf8("Название профиля"), QLineEdit::Normal,
                                            QString::fromUtf8("Новый профиль"), &ok);
    if (!ok || n.trimmed().isEmpty()) return;
    pull();
    QuickProfile p = s_.active();  // start from the current one
    p.name = n.trimmed();
    s_.profiles.push_back(p);
    s_.current = static_cast<int>(s_.profiles.size()) - 1;
    fillCombo();
    push();
  });
  connect(ren, &QPushButton::clicked, this, [this] {
    bool ok = false;
    const QString n = QInputDialog::getText(this, windowTitle(), QString::fromUtf8("Название профиля"), QLineEdit::Normal,
                                            s_.active().name, &ok);
    if (!ok || n.trimmed().isEmpty()) return;
    pull();
    s_.active().name = n.trimmed();
    fillCombo();
  });
  connect(del, &QPushButton::clicked, this, [this] {
    if (s_.profiles.size() < 2) {
      QMessageBox::information(this, windowTitle(), QString::fromUtf8("Должен остаться хотя бы один профиль."));
      return;
    }
    s_.profiles.erase(s_.profiles.begin() + s_.current);
    s_.current = std::min(s_.current, static_cast<int>(s_.profiles.size()) - 1);
    fillCombo();
    push();
  });
  connect(save, &QPushButton::clicked, this, [this] {
    pull();
    done(Saved);
  });
  connect(run, &QPushButton::clicked, this, [this] {
    pull();
    done(RunRequested);
  });
  connect(cancel, &QPushButton::clicked, this, [this] { done(Cancelled); });
}

void QuickActionsDialog::fillCombo() {
  loading_ = true;
  profile_->clear();
  for (const QuickProfile& p : s_.profiles) profile_->addItem(p.name);
  profile_->setCurrentIndex(s_.current);
  loading_ = false;
}

void QuickActionsDialog::push() {
  loading_ = true;
  const QuickProfile& p = s_.active();
  scaleOn_->setChecked(p.scale);
  scaleMode_->setCurrentIndex(p.scaleMode);
  scalePercent_->setValue(p.scalePercent);
  scaleAxis_->setCurrentIndex(p.scaleAxis);
  scaleSize_->setValue(p.scaleSize);
  orientOn_->setChecked(p.orient);
  rotX_->setValue(p.rotX);
  rotY_->setValue(p.rotY);
  rotZ_->setValue(p.rotZ);
  layoutOn_->setChecked(p.layout);
  exportOn_->setChecked(p.exportModel);
  exportAsk_->setChecked(p.exportAsk);
  exportDir_->setText(p.exportDir);
  saveOn_->setChecked(p.saveSlice);
  saveAsk_->setChecked(p.saveAsk);
  saveDir_->setText(p.saveDir);
  managerOn_->setChecked(p.openManager);
  loading_ = false;
}

void QuickActionsDialog::pull() {
  QuickProfile& p = s_.active();
  p.scale = scaleOn_->isChecked();
  p.scaleMode = scaleMode_->currentIndex();
  p.scalePercent = scalePercent_->value();
  p.scaleAxis = scaleAxis_->currentIndex();
  p.scaleSize = scaleSize_->value();
  p.orient = orientOn_->isChecked();
  p.rotX = rotX_->value();
  p.rotY = rotY_->value();
  p.rotZ = rotZ_->value();
  p.layout = layoutOn_->isChecked();
  p.exportModel = exportOn_->isChecked();
  p.exportAsk = exportAsk_->isChecked();
  p.exportDir = exportDir_->text();
  p.saveSlice = saveOn_->isChecked();
  p.saveAsk = saveAsk_->isChecked();
  p.saveDir = saveDir_->text();
  p.openManager = managerOn_->isChecked();
}
