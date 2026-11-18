#include "QuickActions.h"
#include "Lang.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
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
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>

QString QuickProfile::stepTitle(const QString& id) {
  if (id == "repair") return lang::tr("Ремонт моделей");
  if (id == "hollow") return lang::tr("Полость");
  if (id == "supports") return lang::tr("Авто-поддержки");
  if (id == "braces") return lang::tr("Распорки между поддержками");
  if (id == "raft") return lang::tr("Подложка");
  if (id == "project") return lang::tr("Сохранение проекта");
  if (id == "scale") return lang::tr("Масштаб");
  if (id == "orient") return lang::tr("Ориентация (заданные углы)");
  if (id == "fill") return lang::tr("Заполнение платы копиями");
  if (id == "layout") return lang::tr("Авто-раскладка");
  if (id == "export") return lang::tr("Экспорт модели (STL)");
  if (id == "save") return lang::tr("Сохранение нарезки");
  return id;
}

bool QuickProfile::enabled(const QString& id) const {
  if (id == "repair") return repair;
  if (id == "hollow") return hollow;
  if (id == "supports") return supports;
  if (id == "braces") return braces;
  if (id == "raft") return raft;
  if (id == "project") return saveProject;
  if (id == "scale") return scale;
  if (id == "orient") return orient;
  if (id == "fill") return fill;
  if (id == "layout") return layout;
  if (id == "export") return exportModel;
  if (id == "save") return saveSlice;
  return false;
}

void QuickProfile::normalizeOrder() {
  QStringList clean;
  for (const QString& id : order)
    if (allSteps().contains(id) && !clean.contains(id)) clean << id;
  // a step the profile does not know yet (an older file) goes where it belongs: after the step before it in the
  // natural order, or first
  const QStringList all = allSteps();
  for (int k = 0; k < all.size(); ++k) {
    if (clean.contains(all[k])) continue;
    int at = 0;
    for (int j = k - 1; j >= 0; --j)
      if (clean.contains(all[j])) {
        at = static_cast<int>(clean.indexOf(all[j])) + 1;
        break;
      }
    clean.insert(at, all[k]);
  }
  order = clean;
}

namespace {

QJsonObject toJson(const QuickProfile& p) {
  QJsonObject scale{{"on", p.scale}, {"mode", p.scaleMode == 1 ? "size" : "percent"}, {"percent", p.scalePercent},
                    {"axis", p.scaleAxis}, {"size", p.scaleSize}};
  QJsonObject orient{{"on", p.orient}, {"rot", QJsonArray{p.rotX, p.rotY, p.rotZ}}};
  QJsonObject fill{{"on", p.fill}, {"gap", p.fillGap}, {"margin", p.fillMargin}};
  QJsonObject exp{{"on", p.exportModel}, {"ask", p.exportAsk}, {"dir", p.exportDir}};
  QJsonObject save{{"on", p.saveSlice}, {"ask", p.saveAsk}, {"dir", p.saveDir}};
  QJsonObject hollow{{"on", p.hollow}, {"wall", p.hollowWall}, {"detail", p.hollowDetail}};
  QJsonObject project{{"on", p.saveProject}, {"ask", p.projectAsk}, {"dir", p.projectDir}};
  return QJsonObject{{"name", p.name}, {"order", QJsonArray::fromStringList(p.order)}, {"scale", scale},
                     {"orient", orient}, {"fill", fill}, {"layout", p.layout}, {"exportModel", exp},
                     {"saveSlice", save}, {"openManager", p.openManager}, {"repair", p.repair}, {"hollow", hollow},
                     {"supports", p.supports}, {"braces", p.braces}, {"raft", p.raft}, {"saveProject", project}};
}

QuickProfile fromJson(const QJsonObject& o) {
  QuickProfile p;
  p.name = o.value("name").toString(p.name);
  if (o.contains("order")) {
    p.order.clear();
    for (const QJsonValue& v : o.value("order").toArray()) p.order << v.toString();
  }
  p.normalizeOrder();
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
  const QJsonObject f = o.value("fill").toObject();
  p.fill = f.value("on").toBool(p.fill);
  p.fillGap = f.value("gap").toDouble(p.fillGap);
  p.fillMargin = f.value("margin").toDouble(p.fillMargin);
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
  p.repair = o.value("repair").toBool(p.repair);
  const QJsonObject h = o.value("hollow").toObject();
  p.hollow = h.value("on").toBool(p.hollow);
  p.hollowWall = std::clamp(h.value("wall").toDouble(p.hollowWall), 0.5, 20.0);
  p.hollowDetail = std::clamp(h.value("detail").toDouble(p.hollowDetail), 1.0, 8.0);
  p.supports = o.value("supports").toBool(p.supports);
  p.braces = o.value("braces").toBool(p.braces);
  p.raft = o.value("raft").toBool(p.raft);
  const QJsonObject pj = o.value("saveProject").toObject();
  p.saveProject = pj.value("on").toBool(p.saveProject);
  p.projectAsk = pj.value("ask").toBool(p.projectAsk);
  p.projectDir = pj.value("dir").toString();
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
    if (err) *err = lang::tr("Не удалось открыть %1").arg(f.fileName());
    return false;
  }
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if (doc.isNull() || !doc.isObject()) {
    if (err) *err = lang::tr("Ошибка разбора %1: %2").arg(f.fileName(), pe.errorString());
    return false;
  }
  std::vector<QuickProfile> list;
  for (const QJsonValue& v : doc.object().value("profiles").toArray()) list.push_back(fromJson(v.toObject()));
  if (list.empty()) {
    if (err) *err = lang::tr("В %1 нет профилей").arg(f.fileName());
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
  QJsonObject root{{"version", 2}, {"current", current}, {"profiles", arr}};
  QSaveFile f(filePath());  // the old file stays until the new one is whole
  if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson()) < 0 || !f.commit()) {
    if (err) *err = lang::tr("Не удалось записать %1").arg(f.fileName());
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
  edit->setPlaceholderText(lang::tr("пусто — папка последней загруженной модели"));
  auto* browse = new QPushButton("…");
  browse->setFixedWidth(34);
  h->addWidget(edit, 1);
  h->addWidget(browse);
  form->addRow(label, row);
  connect(browse, &QPushButton::clicked, this, [this, edit] {
    const QString d = QFileDialog::getExistingDirectory(this, lang::tr("Папка"), edit->text());
    if (!d.isEmpty()) edit->setText(d);
  });
  return edit;
}

QWidget* QuickActionsDialog::page(const QString& id) {
  auto* w = new QWidget;
  auto* v = new QVBoxLayout(w);
  auto* form = new QFormLayout;
  auto u8 = [](const char* s) { return lang::tr(s); };
  auto note = [&](const char* text) {
    auto* l = new QLabel(u8(text));
    l->setWordWrap(true);
    l->setObjectName("muted");
    form->addRow(l);
  };
  if (id == "repair") {
    note("Базовый ремонт каждой модели: закрывает дыры, исправляет ориентацию граней, убирает повторные треугольники и "
         "лишние оболочки. Работает в фоне, ход виден в строке состояния.");
  } else if (id == "hollow") {
    hollowWall_ = spin(0.5, 20, 0.5, 1, u8(" мм"));
    hollowDetail_ = new QComboBox;
    hollowDetail_->addItem(u8("Черновая"), 2.0);
    hollowDetail_->addItem(u8("Обычная"), 3.0);
    hollowDetail_->addItem(u8("Высокая"), 5.0);
    form->addRow(u8("Толщина стенки"), hollowWall_);
    form->addRow(u8("Точность"), hollowDetail_);
    note("Модель, у которой стенка заняла бы всё, остаётся сплошной. Дренажные отверстия шаг не ставит.");
  } else if (id == "supports") {
    note("Авто-поддержки на всех моделях шага, с настройками вкладки «Поддержки»: пресет, острова, нависания, "
         "стабилизация и подъём модели над платформой.");
  } else if (id == "braces") {
    note("Распорки между колоннами поддержек с шагом и «Крестом» из вкладки «Поддержки». Нужен шаг «Авто-поддержки» "
         "перед этим (или поддержки, уже стоящие на моделях).");
  } else if (id == "raft") {
    note("Подложка с толщиной и полем из вкладки «Поддержки». Нужны поддержки на столе и подъём модели выше толщины "
         "подложки.");
  } else if (id == "project") {
    projectAsk_ = new QCheckBox(u8("Спрашивать путь (откроется окно сохранения)"));
    form->addRow(projectAsk_);
    projectDir_ = dirRow(form, u8("Папка"));
  } else if (id == "scale") {
    scaleMode_ = new QComboBox;
    scaleMode_->addItem(u8("в процентах"));
    scaleMode_->addItem(u8("до заданного размера"));
    scalePercent_ = spin(1, 5000, 5, 1, " %");
    scaleAxis_ = new QComboBox;
    for (const char* a : {"X", "Y", "Z"}) scaleAxis_->addItem(a);
    scaleSize_ = spin(0.1, 5000, 1, 2, u8(" мм"));
    form->addRow(u8("Режим"), scaleMode_);
    form->addRow(u8("Коэффициент"), scalePercent_);
    form->addRow(u8("Ось размера"), scaleAxis_);
    form->addRow(u8("Размер"), scaleSize_);
  } else if (id == "orient") {
    rotX_ = spin(-360, 360, 5, 1, "°");
    rotY_ = spin(-360, 360, 5, 1, "°");
    rotZ_ = spin(-360, 360, 5, 1, "°");
    form->addRow(u8("Вокруг X"), rotX_);
    form->addRow(u8("Вокруг Y"), rotY_);
    form->addRow(u8("Вокруг Z"), rotZ_);
  } else if (id == "fill") {
    fillGap_ = spin(0, 500, 0.5, 2, u8(" мм"));
    fillMargin_ = spin(0, 500, 0.5, 2, u8(" мм"));
    form->addRow(u8("Зазор между копиями"), fillGap_);
    form->addRow(u8("Отступ от краёв платы"), fillMargin_);
  } else if (id == "layout") {
  } else if (id == "export") {
    exportAsk_ = new QCheckBox(u8("Спрашивать путь (откроется окно сохранения)"));
    form->addRow(exportAsk_);
    exportDir_ = dirRow(form, u8("Папка"));
  } else if (id == "save") {
    saveAsk_ = new QCheckBox(u8("Спрашивать путь (откроется окно сохранения)"));
    form->addRow(saveAsk_);
    saveDir_ = dirRow(form, u8("Папка"));
    managerOn_ = new QCheckBox(u8("После сохранения открыть выбор принтеров (ScaleX)"));
    form->addRow(managerOn_);
  }
  v->insertLayout(0, form);
  v->addStretch();
  return w;
}

QuickActionsDialog::QuickActionsDialog(QuickSettings settings, QWidget* parent) : QDialog(parent), s_(std::move(settings)) {
  setWindowTitle(lang::tr("Быстрые действия"));
  resize(760, 520);
  auto* root = new QVBoxLayout(this);

  auto* top = new QHBoxLayout;
  top->addWidget(new QLabel(lang::tr("Профиль")));
  profile_ = new QComboBox;
  top->addWidget(profile_, 1);
  auto* add = new QPushButton(lang::tr("Новый"));
  auto* ren = new QPushButton(lang::tr("Переименовать"));
  auto* del = new QPushButton(lang::tr("Удалить"));
  for (auto* b : {add, ren, del}) top->addWidget(b);
  root->addLayout(top);

  auto* body = new QHBoxLayout;
  auto* left = new QVBoxLayout;
  steps_ = new QListWidget;
  steps_->setDragDropMode(QAbstractItemView::InternalMove);
  steps_->setDefaultDropAction(Qt::MoveAction);
  steps_->setMinimumWidth(250);
  left->addWidget(steps_, 1);
  auto* mv = new QHBoxLayout;
  auto* up = new QPushButton(lang::tr("▲ Выше"));
  auto* down = new QPushButton(lang::tr("▼ Ниже"));
  mv->addWidget(up);
  mv->addWidget(down);
  left->addLayout(mv);
  body->addLayout(left);

  pages_ = new QStackedWidget;
  for (const QString& id : QuickProfile::allSteps()) {
    auto* box = new QGroupBox(QuickProfile::stepTitle(id));
    auto* bl = new QVBoxLayout(box);
    bl->addWidget(page(id));
    pages_->addWidget(box);
  }
  body->addWidget(pages_, 1);
  root->addLayout(body, 1);

  auto* b = new QHBoxLayout;
  auto* save = new QPushButton(lang::tr("Сохранить"));
  auto* run = new QPushButton(lang::tr("Сохранить и запустить"));
  run->setObjectName("primary");
  auto* cancel = new QPushButton(lang::tr("Отмена"));
  b->addStretch();
  b->addWidget(cancel);
  b->addWidget(save);
  b->addWidget(run);
  root->addLayout(b);

  fillCombo();
  push();

  connect(steps_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row < 0) return;
    const QString id = steps_->item(row)->data(Qt::UserRole).toString();
    pages_->setCurrentIndex(static_cast<int>(QuickProfile::allSteps().indexOf(id)));
  });
  connect(up, &QPushButton::clicked, this, [this] { moveStep(-1); });
  connect(down, &QPushButton::clicked, this, [this] { moveStep(1); });
  connect(profile_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (loading_ || i < 0) return;
    pull();
    s_.current = i;
    push();
  });
  connect(add, &QPushButton::clicked, this, [this] {
    bool ok = false;
    const QString n = QInputDialog::getText(this, windowTitle(), lang::tr("Название профиля"), QLineEdit::Normal,
                                            lang::tr("Новый профиль"), &ok);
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
    const QString n = QInputDialog::getText(this, windowTitle(), lang::tr("Название профиля"), QLineEdit::Normal,
                                            s_.active().name, &ok);
    if (!ok || n.trimmed().isEmpty()) return;
    pull();
    s_.active().name = n.trimmed();
    fillCombo();
  });
  connect(del, &QPushButton::clicked, this, [this] {
    if (s_.profiles.size() < 2) {
      QMessageBox::information(this, windowTitle(), lang::tr("Должен остаться хотя бы один профиль."));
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

void QuickActionsDialog::moveStep(int delta) {
  const int row = steps_->currentRow(), to = row + delta;
  if (row < 0 || to < 0 || to >= steps_->count()) return;
  QListWidgetItem* it = steps_->takeItem(row);
  steps_->insertItem(to, it);
  steps_->setCurrentRow(to);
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
  steps_->clear();
  for (const QString& id : p.order) {
    auto* it = new QListWidgetItem(QuickProfile::stepTitle(id));
    it->setData(Qt::UserRole, id);
    it->setFlags((it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
    it->setCheckState(p.enabled(id) ? Qt::Checked : Qt::Unchecked);
    steps_->addItem(it);
  }
  steps_->setCurrentRow(0);
  scaleMode_->setCurrentIndex(p.scaleMode);
  scalePercent_->setValue(p.scalePercent);
  scaleAxis_->setCurrentIndex(p.scaleAxis);
  scaleSize_->setValue(p.scaleSize);
  rotX_->setValue(p.rotX);
  rotY_->setValue(p.rotY);
  rotZ_->setValue(p.rotZ);
  fillGap_->setValue(p.fillGap);
  fillMargin_->setValue(p.fillMargin);
  hollowWall_->setValue(p.hollowWall);
  hollowDetail_->setCurrentIndex(std::max(0, hollowDetail_->findData(p.hollowDetail)));
  projectAsk_->setChecked(p.projectAsk);
  projectDir_->setText(p.projectDir);
  exportAsk_->setChecked(p.exportAsk);
  exportDir_->setText(p.exportDir);
  saveAsk_->setChecked(p.saveAsk);
  saveDir_->setText(p.saveDir);
  managerOn_->setChecked(p.openManager);
  loading_ = false;
}

void QuickActionsDialog::pull() {
  QuickProfile& p = s_.active();
  p.order.clear();
  for (int i = 0; i < steps_->count(); ++i) {
    const QListWidgetItem* it = steps_->item(i);
    const QString id = it->data(Qt::UserRole).toString();
    const bool on = it->checkState() == Qt::Checked;
    p.order << id;
    if (id == "scale") p.scale = on;
    else if (id == "orient") p.orient = on;
    else if (id == "fill") p.fill = on;
    else if (id == "layout") p.layout = on;
    else if (id == "repair") p.repair = on;
    else if (id == "hollow") p.hollow = on;
    else if (id == "supports") p.supports = on;
    else if (id == "braces") p.braces = on;
    else if (id == "raft") p.raft = on;
    else if (id == "project") p.saveProject = on;
    else if (id == "export") p.exportModel = on;
    else if (id == "save") p.saveSlice = on;
  }
  p.normalizeOrder();
  p.scaleMode = scaleMode_->currentIndex();
  p.scalePercent = scalePercent_->value();
  p.scaleAxis = scaleAxis_->currentIndex();
  p.scaleSize = scaleSize_->value();
  p.rotX = rotX_->value();
  p.rotY = rotY_->value();
  p.rotZ = rotZ_->value();
  p.fillGap = fillGap_->value();
  p.fillMargin = fillMargin_->value();
  p.hollowWall = hollowWall_->value();
  p.hollowDetail = hollowDetail_->currentData().toDouble();
  p.projectAsk = projectAsk_->isChecked();
  p.projectDir = projectDir_->text();
  p.exportAsk = exportAsk_->isChecked();
  p.exportDir = exportDir_->text();
  p.saveAsk = saveAsk_->isChecked();
  p.saveDir = saveDir_->text();
  p.openManager = managerOn_->isChecked();
}
