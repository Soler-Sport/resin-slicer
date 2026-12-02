// Helpers of the main window shared by its translation units (MainWindow.cpp, MainWindowSupports.cpp);
// each gets its own copy.
#pragma once

#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QSettings>
#include <QToolButton>
#include <cmath>
#include <functional>

#include "Lang.h"
#include "Settings.h"
#include "rs/supports.h"

namespace {

// The tabs at the top.
constexpr int kModePrepare = 0, kModeSupports = 1, kModeRepair = 2, kModeSlice = 3;
// The pages of the floating tool window after the move, turn and scale ones.
constexpr int kPageHollow = 3, kPageHole = 4, kPageCopy = 5, kPageCut = 6, kPageArrange = 7;

// The dimensions of a support size that can be edited: the key is the one of the catalog file and of the saved settings.
struct SizeField {
  const char* key;
  const char* label;
  double* value;
  double lo, hi, step;
  int decimals;
};
std::vector<SizeField> sizeFields(rs::SupportSize& z) {
  return {{"penetration", "Вдавливание в модель", &z.penetration, 0, 2, 0.01, 2},
          {"contactD", "Диаметр контакта", &z.contactD, 0.05, 5, 0.05, 2},
          {"tipLength", "Длина кончика", &z.tipLength, 0.3, 10, 0.1, 2},
          {"breakD", "Шарик слома", &z.breakD, 0, 3, 0.05, 2},
          {"columnD", "Диаметр колонны", &z.columnD, 0.2, 5, 0.1, 2},
          {"baseD", "Диаметр основания", &z.baseD, 1, 20, 0.1, 2},
          {"baseH", "Высота основания", &z.baseH, 0.05, 2, 0.025, 3},
          {"coneH", "Высота конуса", &z.coneH, 0.1, 10, 0.1, 2},
          {"coneStart", "Низ конуса (доля)", &z.coneStart, 0.05, 1, 0.05, 2},
          {"baseTipContactD", "Контакт", &z.baseTipContactD, 0.05, 5, 0.05, 2},
          {"baseTipLength", "Длина", &z.baseTipLength, 0.3, 10, 0.1, 2}};
}

// Keeps the fields of `now` that differ from the catalog's size; the ones that are the same again are forgotten.
void storeSizeOverrides(QSettings& st, const rs::SupportSize& now, const rs::SupportCatalog& defaults) {
  rs::SupportSize base = now;
  for (const rs::SupportSize& e : defaults.sizes)
    if (e.id == now.id) base = e;
  rs::SupportSize a = now, b = base;
  const std::vector<SizeField> fa = sizeFields(a), fb = sizeFields(b);
  for (size_t k = 0; k < fa.size(); ++k) {
    const QString key = QString("supports/size/%1/%2").arg(QString::fromStdString(now.id), fa[k].key);
    if (std::fabs(*fa[k].value - *fb[k].value) < 1e-9) st.remove(key);
    else st.setValue(key, *fa[k].value);
  }
}

// The numbers of an auto-support preset the supports page shows (the user's values: supports/preset/<id>/<key>).
struct PresetField {
  const char *key, *label;
  double& (*value)(rs::AutoSupportPreset&);
  double lo, hi, step;
  int decimals;
  const char* suffix;
};
const std::vector<PresetField>& presetFields() {
#define PF(m) [](rs::AutoSupportPreset& p) -> double& { return p.m; }
  static const std::vector<PresetField> f = {
      {"searchGround", "Длина наклона", PF(searchGround), 0, 100, 1, 1, " мм"},
      {"ignoreOverhangUnder", "Самонесущий угол", PF(ignoreOverhangUnder), 0, 89, 1, 0, "°"},
      {"overhangMinArea", "Мин. площадь", PF(overhangMinArea), 0, 50, 0.1, 1, " мм²"},
      {"stabilizationDensity", "Плотность", PF(stabilizationDensity), 0.5, 50, 0.1, 1, ""},
      {"stabilizationMinArea", "Мин. площадь", PF(stabilizationMinArea), 0, 50, 0.1, 1, " мм²"},
      {"stabilizationAngle", "Угол", PF(stabilizationAngle), 0, 89, 1, 0, "°"},
      // the size classes: the smallest starts at 0, the next ones from an island area / a supported volume
      {"island0Spacing", "Шаг: мелкие", PF(islandClasses[0].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"island1From", "Средние от", PF(islandClasses[1].from), 0, 10000, 0.1, 1, " мм²"},
      {"island1Spacing", "Шаг: средние", PF(islandClasses[1].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"island2From", "Крупные от", PF(islandClasses[2].from), 0, 10000, 0.1, 1, " мм²"},
      {"island2Spacing", "Шаг: крупные", PF(islandClasses[2].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang0Spacing", "Шаг: мелкие", PF(overhangClasses[0].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang1From", "Средние от", PF(overhangClasses[1].from), 0, 1e6, 100, 0, " мм³"},
      {"overhang1Spacing", "Шаг: средние", PF(overhangClasses[1].spacing), 0.3, 30, 0.1, 2, " мм"},
      {"overhang2From", "Крупные от", PF(overhangClasses[2].from), 0, 1e6, 100, 0, " мм³"},
      {"overhang2Spacing", "Шаг: крупные", PF(overhangClasses[2].spacing), 0.3, 30, 0.1, 2, " мм"}};
#undef PF
  return f;
}

QDoubleSpinBox* dspin(double lo, double hi, double step, int dec = 2, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  s->setMinimumWidth(64);  // narrower than its text would need: two of them must fit a row of the side panel
  return s;
}

QString dims(const rs::Box& b) {
  const rs::Vec3 s = b.size();
  return lang::tr("%1 × %2 × %3 мм").arg(s.x, 0, 'f', 1).arg(s.y, 0, 'f', 1).arg(s.z, 0, 'f', 1);
}

QFrame* separator(bool vertical) {
  auto* f = new QFrame;
  f->setObjectName(vertical ? "vsep" : "hsep");
  f->setFrameShape(vertical ? QFrame::VLine : QFrame::HLine);
  return f;
}

QString u8(const char* s) { return lang::tr(s); }

// Calls `f` when the mouse comes over a widget or it takes the focus (the support diagram follows the fields).
class HoverCall : public QObject {
 public:
  HoverCall(QObject* parent, std::function<void()> f) : QObject(parent), f_(std::move(f)) {}
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() == QEvent::Enter || e->type() == QEvent::FocusIn) f_();
    return false;
  }

 private:
  std::function<void()> f_;
};

// Tabs that wrap onto a second row in a narrow panel (a tab bar would scroll): `cols` per row, one checked.
QWidget* wrappingTabs(const QStringList& titles, const QStringList& tips, int cols, QWidget* owner,
                      const std::function<void(int)>& picked) {
  auto* w = new QWidget;
  auto* g = new QGridLayout(w);
  g->setContentsMargins(0, 0, 0, 0);
  g->setHorizontalSpacing(0);
  g->setVerticalSpacing(2);
  auto* group = new QButtonGroup(w);
  // the tabs of a shorter last row share its whole width: the grid has a column for every share a row can need
  int units = 1;
  for (int k = 2; k <= cols; ++k) units = std::lcm(units, k);
  for (int i = 0; i < titles.size(); ++i) {
    auto* b = new QToolButton;
    b->setObjectName("segtab");
    b->setText(titles[i]);
    if (i < tips.size() && !tips[i].isEmpty()) b->setToolTip(tips[i]);
    b->setCheckable(true);
    b->setChecked(i == 0);
    b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    group->addButton(b, i);
    const int row = i / cols, inRow = std::min<int>(cols, static_cast<int>(titles.size()) - row * cols), span = units / inRow;
    g->addWidget(b, row, (i % cols) * span, 1, span);
  }
  for (int c = 0; c < units; ++c) g->setColumnStretch(c, 1);
  QObject::connect(group, &QButtonGroup::idClicked, owner, picked);
  return w;
}

// The favourite entries of a list as buttons under it, and a star that adds the current one or takes it off.
// Kept in supports/favorites/<key> (ids); at first the first three entries.
QWidget* favoriteChips(QComboBox* combo, const QString& key, QToolButton*& star) {
  auto* chips = new QWidget;
  auto* g = new QGridLayout(chips);
  g->setContentsMargins(0, 0, 0, 0);
  g->setSpacing(3);
  for (int c = 0; c < 3; ++c) g->setColumnStretch(c, 1);
  star = new QToolButton;
  star->setObjectName("star");
  QToolButton* st = star;
  const QString settingsKey = "supports/favorites/" + key;
  auto ids = [combo, settingsKey] {
    QStringList first;
    for (int i = 0; i < std::min(3, combo->count()); ++i) first << combo->itemData(i).toString();
    return appSettings().value(settingsKey, first).toStringList();
  };
  auto sync = [combo, chips, st, ids] {  // which one is chosen, and the star of the current entry
    const QString cur = combo->currentData().toString();
    for (QToolButton* b : chips->findChildren<QToolButton*>()) b->setChecked(b->property("id").toString() == cur);
    const bool fav = ids().contains(cur);
    st->setText(fav ? QString::fromUtf8("★") : QString::fromUtf8("☆"));
    st->setToolTip(fav ? u8("Убрать из избранного") : u8("В избранное: кнопкой под списком"));
  };
  auto rebuild = [combo, chips, g, ids, sync] {
    for (QToolButton* b : chips->findChildren<QToolButton*>()) {
      b->hide();
      b->deleteLater();  // it may be the one whose click got us here
    }
    int n = 0;
    for (const QString& id : ids()) {
      const int i = combo->findData(id);
      if (i < 0) continue;
      auto* b = new QToolButton;
      b->setObjectName("chip");
      b->setText(combo->itemText(i));
      b->setToolTip(combo->itemText(i));
      b->setProperty("id", id);
      b->setCheckable(true);
      b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
      QObject::connect(b, &QToolButton::clicked, combo, [combo, id] {
        combo->setCurrentIndex(std::max(0, combo->findData(id)));
      });
      g->addWidget(b, n / 3, n % 3);
      ++n;
    }
    chips->setVisible(n > 0);
    sync();
  };
  QObject::connect(star, &QToolButton::clicked, combo, [combo, ids, settingsKey, rebuild] {
    QStringList l = ids();
    const QString cur = combo->currentData().toString();
    if (l.contains(cur)) l.removeAll(cur);
    else l << cur;
    appSettings().setValue(settingsKey, l);
    rebuild();
  });
  QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), chips, sync);
  QObject::connect(combo->model(), &QAbstractItemModel::dataChanged, chips, rebuild);  // a renamed entry
  rebuild();
  return chips;
}

}  // namespace
