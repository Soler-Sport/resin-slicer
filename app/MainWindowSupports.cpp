#include "MainWindow.h"
#include "MainWindowUi.h"
#include "Profile.h"

#include "DialogUi.h"
#include "ParamHint.h"
#include "SupportDiagram.h"
#include "Lang.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QCoreApplication>
#include <QDialog>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QStackedWidget>
#include <QButtonGroup>
#include <QTimer>
#include <QGroupBox>
#include <QScrollArea>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QScreen>
#include <QWindow>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#endif
#include <QFile>
#include <QFileDialog>
#include <QFontComboBox>
#include <QLineEdit>
#include <QPainterPath>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QMenu>
#include <QWidgetAction>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QThread>
#include <QVBoxLayout>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <cstring>
#include <memory>
#include <numeric>
#include <thread>

#include "PrinterDialog.h"
#include "SetupWizard.h"
#include "Settings.h"
#include "ShortcutsDialog.h"
#include "rs/calibration.h"
#include "rs/chitubox_project.h"
#include "rs/lychee_project.h"
#include "rs/mesh_io.h"

// --- supports

struct MainWindow::SupportJob {
  struct Task {
    std::uint64_t id;  // ModelItem::id: rows shift when a model above is removed
    std::shared_ptr<rs::Mesh> base;
    rs::Mesh world;
    std::shared_ptr<SupportSet> set;
  };
  std::vector<Task> tasks;
  rs::AutoSupportPreset preset;
  rs::SupportCatalog cat;
  double layerHeight = 0.05;
  rs::SupportControl ctl;
  std::atomic<int> model{0}, layer{0}, layers{0};
  std::future<void> fut;
  QTimer tick;
  QElapsedTimer timer;
  ~SupportJob() {
    ctl.cancel = true;
    if (fut.valid()) fut.wait();
  }
};

void MainWindow::cancelSupportJob() {
  if (supportJob_) supportJob_->ctl.cancel = true;
}

void mergeLycheeSupports(rs::SupportCatalog& cat, const rs::LycheeSupportSettings& l);

// The support profiles as the list shows them (name, id): the user's own first, then the built-in ones.
std::vector<std::pair<QString, QString>> sizeItems(const rs::SupportCatalog& cat) {
  std::vector<std::pair<QString, QString>> own, builtIn;
  for (const rs::SupportSize& z : cat.sizes)
    (z.id.rfind("lyx-", 0) == 0 ? own : builtIn).push_back({QString::fromStdString(z.name), QString::fromStdString(z.id)});
  own.insert(own.end(), builtIn.begin(), builtIn.end());
  return own;
}

// What an auto-support preset does, for the tooltip of its row.
static QString presetSummary(const rs::AutoSupportPreset& p) {
  auto yes = [](bool b) { return b ? u8("да") : u8("нет"); };
  auto steps = [](const std::array<rs::SupportClass, 3>& c) {
    return QString("%1 / %2 / %3").arg(c[0].spacing).arg(c[1].spacing).arg(c[2].spacing);
  };
  QString t = u8("<b>%1</b><br>Острова: %2, шаг %3 мм").arg(QString::fromStdString(p.name).toHtmlEscaped(), yes(p.islands),
                                                          steps(p.islandClasses));
  if (p.learned.empty())
    t += u8("<br>Нависания: %1, круче %2° от вертикали, шаг %3 мм").arg(yes(p.overhangs)).arg(p.ignoreOverhangUnder).arg(steps(p.overhangClasses));
  else
    t += u8("<br>Точки: обученная расстановка (%1), порог %2").arg(QString::fromStdString(p.learned)).arg(p.learnedThreshold);
  t += u8("<br>Стабилизация: %1, плотность %2, угол %3°").arg(yes(p.stabilization)).arg(p.stabilizationDensity).arg(p.stabilizationAngle);
  t += u8("<br>Наклон колонны до %1 мм · только от платформы: %2").arg(p.searchGround).arg(yes(p.onlyOnGround));
  t += p.autolift ? u8("<br>Поднять модель на %1 мм").arg(p.liftHeight) : u8("<br>Модель не поднимается");
  if (p.joinTips > 0) t += u8("<br>Сводит близкие поддержки (до %1 мм)").arg(p.joinTips);
  if (p.braces) t += u8("<br>Распорки: шаг %1 мм, до %2 мм между колоннами").arg(p.brace.stepZ).arg(p.brace.maxDistance);
  return t;
}

QWidget* MainWindow::buildSupportPage(QWidget* header) {
  supportCat_ = rs::defaultSupportCatalog();
  const QString file = QDir(QCoreApplication::applicationDirPath()).filePath("supports/supports.json");
  if (QFileInfo::exists(file)) {
    std::string err;
    if (!rs::loadSupportCatalog(file.toStdString(), supportCat_, err))
      qWarning("supports file %s: %s", qPrintable(file), err.c_str());
  }

  {  // support profiles imported from Lychee
    rs::LycheeSupportSettings l;
    std::string err;
    const QString lyx = QDir(userDataDir()).filePath("supports/lychee.lyx");
    if (QFileInfo::exists(lyx)) {
      if (rs::loadLycheeSettings(lyx.toStdString(), l, err)) mergeLycheeSupports(supportCat_, l);
      else qWarning("%s: %s", qPrintable(lyx), err.c_str());
    }
  }
  supportCatDefault_ = supportCat_;
  {  // what the user changed in the sizes stays changed
    const QSettings st = appSettings();
    for (rs::AutoSupportPreset& p : supportCat_.presets)
      for (const PresetField& fld : presetFields()) {
        const QString key = QString("supports/preset/%1/%2").arg(QString::fromStdString(p.id), fld.key);
        const double x = st.value(key, fld.value(p)).toDouble();
        if (std::isfinite(x) && x >= fld.lo && x <= fld.hi) fld.value(p) = x;
      }
    for (rs::SupportSize& z : supportCat_.sizes) {
      const QString name = st.value(QString("supports/size/%1/name").arg(QString::fromStdString(z.id))).toString();
      if (!name.isEmpty()) z.name = name.toStdString();
    }
    for (rs::SupportSize& z : supportCat_.sizes)
      for (const SizeField& f : sizeFields(z)) {
        const QString key = QString("supports/size/%1/%2").arg(QString::fromStdString(z.id), f.key);
        if (!st.contains(key)) continue;
        const double x = st.value(key).toDouble();
        if (std::isfinite(x) && x >= f.lo && x <= f.hi) *f.value = x;
      }
  }

  auto* page = new QWidget;
  auto* v = new QVBoxLayout(page);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(0);
  v->addWidget(header);
  auto* body = new QWidget;
  auto* f = new QVBoxLayout(body);
  f->setContentsMargins(14, 2, 12, 8);
  f->setSpacing(6);

  // the automatic supports: their presets listed as the print profiles are (pick one, the cursor over a row shows
  // what it does and its operations); the switches and numbers of a preset are in a window of their own
  supPreset_ = new QComboBox(page);  // not shown: what the list picks, for the code that runs the supports
  supPreset_->hide();
  for (const rs::AutoSupportPreset& p : supportCat_.presets)
    supPreset_->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
  presetList_ = new QListWidget;
  followPickedRow(presetList_);
  presetList_->setObjectName("presetList");
  presetDlg_ = new QDialog(this);
  presetDlg_->resize(640, 420);

  supIslands_ = new QCheckBox(u8("Острова"));
  supOverhangs_ = new QCheckBox(u8("Нависания"));
  supStab_ = new QCheckBox(u8("Стабилизация"));
  supGround_ = new QCheckBox(u8("Только от платформы"));
  auto* liftRow = new QWidget;
  auto* lr = new QHBoxLayout(liftRow);
  lr->setContentsMargins(0, 0, 0, 0);
  supLift_ = new QCheckBox(u8("Поднять на"));
  supLiftH_ = dspin(0, 50, 0.5, 1, u8(" мм"));
  for (const auto& [key, w] : {std::pair<const char*, QWidget*>{"islands", supIslands_}, {"overhangs", supOverhangs_},
                               {"stabilization", supStab_}, {"onlyOnGround", supGround_}, {"lift", supLift_}, {"lift", supLiftH_}})
    paramhint::attach(key, {w});
  lr->addWidget(supLift_);
  lr->addWidget(supLiftH_, 1);
  {  // the window of a preset, as the print profile's: its sections (as Lychee has them) on the left
    std::vector<std::pair<QWidget*, QString>> sections;
    auto tab = [&](const char* title, const std::vector<QWidget*>& first, const std::vector<const char*>& keys) {
      auto* w = new QWidget;
      FieldGrid g(w);
      for (QWidget* c : first) g.wide(c);
      for (const char* key : keys)
        for (const PresetField& fld : presetFields()) {
          if (std::string(fld.key) != key) continue;
          auto* b = dspin(fld.lo, fld.hi, fld.step, fld.decimals, u8(fld.suffix));
          paramhint::attach(key, {b, g.add(u8(fld.label), b)});
          presetBoxes_.push_back({key, b});
          connect(b, &QDoubleSpinBox::valueChanged, this, [this, &fld](double x) {  // the preset keeps it, here and next time
            const std::string id = supPreset_->currentData().toString().toStdString();
            for (rs::AutoSupportPreset& p : supportCat_.presets)
              if (p.id == id) fld.value(p) = x;
            appSettings().setValue(QString("supports/preset/%1/%2").arg(QString::fromStdString(id), fld.key), x);
          });
        }
      g.stretch();
      sections.push_back({w, u8(title)});
    };
    tab("Авто", {supIslands_, supOverhangs_, supStab_, liftRow}, {});
    tab("Структура", {supGround_}, {"searchGround"});
    tab("Острова", {}, {"island0Spacing", "island1From", "island1Spacing", "island2From", "island2Spacing"});
    tab("Нависания", {}, {"ignoreOverhangUnder", "overhangMinArea", "overhang0Spacing", "overhang1From",
                          "overhang1Spacing", "overhang2From", "overhang2Spacing"});
    tab("Стабилизация", {}, {"stabilizationDensity", "stabilizationMinArea", "stabilizationAngle"});
    auto* done = new QPushButton(u8("Готово"));
    done->setObjectName("primary");
    done->setDefault(true);
    connect(done, &QPushButton::clicked, presetDlg_, &QDialog::accept);
    auto* dv = new QVBoxLayout(presetDlg_);
    dv->setContentsMargins(0, 0, 0, 0);
    dv->setSpacing(0);
    dv->addWidget(sideNavPages(sections), 1);
    dv->addWidget(dialogFoot({done}));
  }

  // supports by hand
  auto* manual = new QLabel(u8("Клик по модели ставит поддержку, клик по поддержке выделяет её"));
  manual->setToolTip(u8("Shift+клик добавляет поддержку к выделенным или снимает её. Перетаскивание выделенной "
                        "переносит точку касания по модели. Delete удаляет выделенные (с их распорками и слитыми с ними), "
                        "Ctrl+A выделяет все, Esc снимает выделение. Пробел включает продвинутое редактирование: у выбранной поддержки "
                        "появляются точки и гизмо, чтобы двигать их по осям. Alt+перетаскивание точки двигает её сразу, "
                        "без выделения. Рамка по пустому месту выбирает поддержки внутри неё (Shift добавляет). "
                        "Кнопки распорок действуют только на выбранные поддержки, если они выбраны. Ctrl делает "
                        "поддержку тонкой. Alt+клик ставит кончик на любую поверхность, второй Alt+клик — основание: по "
                        "столу — там, по поддержке — сливает с ней (с поддержки на поддержку — распорка); ПКМ, Esc или "
                        "отпущенный Alt отменяют. Alt+перетаскивание поддержки переносит её основание, распорки — её "
                        "конец по колонне. Alt+B ставит распорки, "
                        "Alt+V ставит основания выбранных ровно под кончики, Alt+N сводит выбранные на одно основание."));
  manual->setObjectName("muted");
  manual->setWordWrap(true);
  // the support sizes, listed as the print profiles are; the numbers of one are in a window of their own
  auto* sr = new QHBoxLayout;
  auto* sizesTitle = new QLabel(u8("Профили поддержек"));
  sizesTitle->setObjectName("muted");
  sr->addWidget(sizesTitle, 1);
  supSize_ = new QComboBox(page);  // not shown: what the list picks, for the code that builds supports
  supSize_->hide();
  for (const auto& [name, id] : sizeItems(supportCat_)) supSize_->addItem(name, id);
  supSize_->setCurrentIndex(std::max(0, supSize_->findData(QString("spl1"))));
  auto* sizeImport = new QToolButton;
  sizeImport->setObjectName("iconBtn");
  sizeImport->setIcon(makeIcon(Ico::Import, 16));
  sizeImport->setToolTip(u8("Импорт профилей поддержек из Lychee (.lyx)"));
  sr->addWidget(sizeImport);
  connect(sizeImport, &QToolButton::clicked, this, [this] { runCommand("support.importLychee"); });
  // ⚙ next to a row: its numbers in a small window under the button, the row itself stays short
  auto gear = [this](const QString& tip, const std::vector<std::pair<QString, QWidget*>>& fields) {
    auto* b = new QToolButton;
    b->setObjectName("iconBtn");
    b->setIcon(makeIcon(Ico::Gear, 16));
    b->setToolTip(tip);
    b->setPopupMode(QToolButton::InstantPopup);
    auto* box = new QWidget;
    box->setMinimumWidth(240);
    FieldGrid g(box);
    for (const auto& [label, w] : fields) {
      if (label.isEmpty()) g.wide(w);
      else g.add(label, w);
    }
    auto* menu = new QMenu(b);
    auto* act = new QWidgetAction(menu);
    act->setDefaultWidget(box);
    menu->addAction(act);
    b->setMenu(menu);
    return b;
  };
  sizeList_ = new QListWidget;
  followPickedRow(sizeList_);
  f->addWidget(manual);
  f->addLayout(sr);
  f->addWidget(sizeList_, 100);  // takes the free height of the page before the empty end of it does
  supRowStep_ = dspin(0.5, 50, 0.5, 1, u8(" мм"));
  paramhint::attach("rowStep", {supRowStep_});
  supRowStep_->setValue(appSettings().value("supports/rowStep", 3.0).toDouble());
  connect(supRowStep_, &QDoubleSpinBox::valueChanged, this, [](double v) { appSettings().setValue("supports/rowStep", v); });
  sr->addWidget(gear(u8("Ручная расстановка"), {{u8("Шаг ряда (Alt и два клика)"), supRowStep_}}));

  {  // mirrored placing by hand
    auto* row = new QHBoxLayout;
    auto* title = new QLabel(u8("Зеркально"));
    title->setMinimumWidth(70);
    row->addWidget(title);
    const std::pair<const char*, const char*> sides[] = {{"Лево/право", "support.mirrorX"}, {"Перед/зад", "support.mirrorY"}};
    for (int k = 0; k < 2; ++k) {
      auto* b = supMirror_[k] = new QToolButton;
      b->setText(u8(sides[k].first));
      b->setCheckable(true);
      b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      tips_.push_back({b, sides[k].second});
      row->addWidget(b, 1);
    }
    f->addLayout(row);
  }

  // the dimensions of the support, as Lychee has them: tabs for its parts, of the picked supports or of the chosen size
  sizeApply_ = new QTimer(this);
  sizeApply_->setSingleShot(true);
  sizeApply_->setInterval(350);
  connect(sizeApply_, &QTimer::timeout, this, &MainWindow::sizeEdited);
  supParams_ = new QGroupBox(u8("Параметры профиля"));
  supParams_->setCheckable(true);
  supParams_->setChecked(appSettings().value("supports/paramsOpen", true).toBool());
  auto* pv = new QVBoxLayout(supParams_);
  pv->setContentsMargins(4, 18, 4, 6);  // the title of the box stands in the top margin
  auto* pbody = new QWidget;
  auto* pbl = new QVBoxLayout(pbody);
  pbl->setContentsMargins(0, 0, 0, 0);
  pbl->setSpacing(4);
  pv->addWidget(pbody);
  {
    rs::SupportSize tmp;
    const std::vector<SizeField> all = sizeFields(tmp);
    struct Tab {
      const char* title;
      std::vector<const char*> keys;
    };
    // a field may stand on two tabs (as in Lychee): both show the same value
    const std::vector<Tab> tabs = {{"Общее", {"contactD", "tipLength", "columnD"}},
                                   {"Кончик", {"penetration", "contactD", "tipLength", "breakD"}},
                                   {"Колонна", {"columnD"}},
                                   {"Основание", {"baseD", "baseH", "coneH", "coneStart"}},
                                   {"Низ", {"baseTipContactD", "baseTipLength"}}};
    // a field of a size: the edit goes to the picked supports or the chosen size (sizeEdited), the diagram follows,
    // and the cursor over the field lights up on it what the field changes
    // the numbers of the size being edited (the picked support's or the chosen size's), for the hints
    auto sizeValues = [this] {
      rs::SupportSize z;
      sizeSource(z);
      paramhint::Values m;
      for (const SizeField& f : sizeFields(z)) m[f.key] = *f.value;
      return m;
    };
    auto field = [this, sizeValues](const SizeField& fld, SupportDiagram* diagram) {
      const std::string key = fld.key;
      auto* b = dspin(fld.lo, fld.hi, fld.step, fld.decimals, key == "coneStart" ? QString() : u8(" мм"));
      b->setButtonSymbols(QAbstractSpinBox::PlusMinus);
      sizeBoxes_.push_back({key, b});
      connect(b, &QDoubleSpinBox::valueChanged, this, [this, key](double v) {
        if (sizeBusy_) return;
        sizePending_.push_back({key, v});
        sizeApply_->start();
      });
      connect(b, &QDoubleSpinBox::valueChanged, diagram, [diagram, key](double v) { diagram->setValue(key, v); });
      auto* hover = new HoverCall(b, [diagram, key] { diagram->setFocusKey(key); });
      paramhint::attach(key, {b}, sizeValues);
      b->installEventFilter(hover);
      if (QWidget* edit = b->findChild<QLineEdit*>()) edit->installEventFilter(hover);  // it takes the focus, not the box
      return std::make_pair(b, hover);
    };
    // the support drawn with these numbers: what the field under the cursor changes is lit up and measured
    auto* diagram = new SupportDiagram;
    auto* stack = new QStackedWidget;
    QStringList titles;
    for (const Tab& tab : tabs) {
      titles << u8(tab.title);
      auto* pageW = new QWidget;
      auto* pg = new QGridLayout(pageW);
      pg->setContentsMargins(0, 2, 0, 0);
      pg->setVerticalSpacing(2);
      pg->setHorizontalSpacing(2);
      pg->setColumnStretch(0, 1);
      int row = 0;
      for (const char* key : tab.keys)
        for (const SizeField& fld : all) {
          if (std::string(fld.key) != key) continue;
          auto [b, hover] = field(fld, diagram);
          auto* lab = new QLabel(u8(fld.label));
          lab->installEventFilter(hover);
          paramhint::attach(fld.key, {lab}, sizeValues);
          b->setFixedWidth(80);  // with the longest label it is as wide as the panel lets it be
          pg->addWidget(lab, row, 0);
          pg->addWidget(b, row++, 1);
        }
      pg->setRowStretch(row, 1);
      stack->addWidget(pageW);
    }
    {  // the window of a size, as the print profile's: its parts on the left, the fields, the support drawn
      auto* dlgDiagram = new SupportDiagram;
      std::vector<std::pair<QWidget*, QString>> sections;
      for (const Tab& tab : tabs) {
        auto* pageW = new QWidget;
        FieldGrid g(pageW);
        for (const char* key : tab.keys)
          for (const SizeField& fld : all) {
            if (std::string(fld.key) != key) continue;
            auto [b, hover] = field(fld, dlgDiagram);
            QLabel* lab = g.add(u8(fld.label), b);
            lab->installEventFilter(hover);
            paramhint::attach(fld.key, {lab}, sizeValues);
          }
        g.stretch();
        sections.push_back({pageW, u8(tab.title)});
      }
      sizeDlg_ = new QDialog(this);
      sizeDlg_->resize(760, 460);
      auto* done = new QPushButton(u8("Готово"));
      done->setObjectName("primary");
      done->setDefault(true);
      connect(done, &QPushButton::clicked, sizeDlg_, &QDialog::accept);
      auto* mid = new QHBoxLayout;
      mid->setContentsMargins(0, 0, 16, 0);
      mid->addWidget(sideNavPages(sections, 0,
                                  [dlgDiagram, tabs](int i) {
                                    if (i >= 0 && i < static_cast<int>(tabs.size()) && !tabs[static_cast<size_t>(i)].keys.empty())
                                      dlgDiagram->setFocusKey(tabs[static_cast<size_t>(i)].keys.front());
                                  }),
                     1);
      dlgDiagram->setFixedWidth(220);
      mid->addWidget(dlgDiagram);
      auto* dv = new QVBoxLayout(sizeDlg_);
      dv->setContentsMargins(0, 0, 0, 0);
      dv->setSpacing(0);
      dv->addLayout(mid, 1);
      dv->addWidget(dialogFoot({done}));
    }
    auto pickPart = [stack, diagram, tabs](int i) {  // a part chosen: its first number is shown at once
      stack->setCurrentIndex(i);
      if (i >= 0 && i < static_cast<int>(tabs.size()) && !tabs[static_cast<size_t>(i)].keys.empty())
        diagram->setFocusKey(tabs[static_cast<size_t>(i)].keys.front());
    };
    pbl->addWidget(wrappingTabs(titles, {{}, {}, {}, {}, u8("Нижний кончик: у поддержки, что стоит на модели")}, 3, stack, pickPart));
    pbl->addWidget(diagram);
    pbl->addWidget(stack);
    pickPart(0);
    auto* sizeReset = new QPushButton(u8("Как в каталоге"));
    sizeReset->setObjectName("sizeReset");  // the ↺ of a row in the list of sizes presses it
    sizeReset->setObjectName("sizeReset");  // the ↺ of a row in the list of sizes presses it
    sizeReset->setToolTip(u8("Вернуть размеру значения из файла каталога (выбранным поддержкам: перестроить с ними)"));
    pbl->addWidget(sizeReset);
    connect(sizeReset, &QPushButton::clicked, this, [this] {
      const std::string id = supSize_->currentData().toString().toStdString();
      for (const rs::SupportSize& e : supportCatDefault_.sizes) {
        if (e.id != id) continue;
        for (rs::SupportSize& z : supportCat_.sizes)
          if (z.id == id) z = e;
        QSettings st = appSettings();
        storeSizeOverrides(st, e, supportCatDefault_);
        st.remove(QString("supports/size/%1/name").arg(QString::fromStdString(id)));
        supSize_->setItemText(supSize_->currentIndex(), QString::fromStdString(e.name));
        if (!view_->selectedSupports().empty()) applySizeToPicked(e);
      }
      refreshSizeEditor();
    });
  }
  pbody->setVisible(supParams_->isChecked());
  connect(supParams_, &QGroupBox::toggled, pbody, [pbody](bool on) {
    pbody->setVisible(on);
    appSettings().setValue("supports/paramsOpen", on);
  });
  f->addWidget(supParams_);
  auto* pickBox = new QWidget;  // shown while supports are picked
  auto* pickRow = new QHBoxLayout(pickBox);
  pickRow->setContentsMargins(0, 0, 0, 0);
  supResize_ = new QPushButton(u8("Сменить размер"));
  supResize_->setToolTip(u8("Перестроить выделенные поддержки с размером из списка выше"));
  supDelete_ = new QPushButton(u8("Удалить"));
  supDelete_->setToolTip(u8("Удалить выделенные поддержки (Delete)"));
  pickRow->addWidget(supResize_, 1);
  pickRow->addWidget(supDelete_, 1);
  f->addWidget(pickBox);
  supPicked_ = new QLabel;
  supPicked_->setObjectName("muted");
  f->addWidget(supPicked_);

  // braces between the columns, a raft under them
  f->addSpacing(2);
  {
    const QSettings st = appSettings();
    supBraceStep_ = dspin(2, 30, 1, 1, u8(" мм"));
    supBraceStep_->setValue(st.value("supports/braceStep", 6.0).toDouble());
    supBraceCross_ = new QCheckBox(u8("Крест"));
    supBraceCross_->setChecked(st.value("supports/braceCross", true).toBool());
    paramhint::attach("braceStep", {supBraceStep_});
    paramhint::attach("braceCross", {supBraceCross_});
    auto* br2 = new QHBoxLayout;
    auto* braceTitle = new QLabel(u8("Распорки"));
    braceTitle->setMinimumWidth(70);
    auto* braceOn = new QPushButton(u8("Поставить"));
    auto* braceOff = new QPushButton(u8("Убрать"));
    tips_.push_back({braceOn, "support.braces"});
    tips_.push_back({braceOff, "support.bracesOff"});
    br2->addWidget(braceTitle);
    br2->addWidget(braceOn, 1);
    br2->addWidget(braceOff, 1);
    br2->addWidget(gear(u8("Настройки распорок"), {{u8("Шаг по высоте"), supBraceStep_}, {QString(), supBraceCross_}}));
    f->addLayout(br2);
    connect(braceOn, &QPushButton::clicked, this, [this] { bracesCommand(true); });
    connect(braceOff, &QPushButton::clicked, this, [this] { bracesCommand(false); });
    supRaftT_ = dspin(0.3, 5, 0.1, 1, u8(" мм"));
    supRaftT_->setValue(st.value("supports/raftThickness", 1.0).toDouble());
    supRaftM_ = dspin(0, 20, 0.5, 1, u8(" мм"));
    supRaftM_->setValue(st.value("supports/raftMargin", 3.0).toDouble());
    paramhint::attach("raftThickness", {supRaftT_});
    paramhint::attach("raftMargin", {supRaftM_});
    auto* rf2 = new QHBoxLayout;
    auto* raftTitle = new QLabel(u8("Подложка"));
    raftTitle->setMinimumWidth(70);
    auto* raftOn = new QPushButton(u8("Сделать"));
    auto* raftOff = new QPushButton(u8("Убрать"));
    tips_.push_back({raftOn, "support.raft"});
    tips_.push_back({raftOff, "support.raftOff"});
    rf2->addWidget(raftTitle);
    rf2->addWidget(raftOn, 1);
    rf2->addWidget(raftOff, 1);
    rf2->addWidget(gear(u8("Настройки подложки"), {{u8("Толщина"), supRaftT_}, {u8("Запас за контуром"), supRaftM_}}));
    f->addLayout(rf2);
    connect(raftOn, &QPushButton::clicked, this, [this] { raftCommand(true); });
    connect(raftOff, &QPushButton::clicked, this, [this] { raftCommand(false); });
  }

  supRun_ = new QPushButton(u8("Авто-поддержки"));
  supRun_->setObjectName("primary");
  supRun_->setMinimumHeight(34);
  auto* clear = new QPushButton(u8("Удалить поддержки"));
  clear->setObjectName("danger");
  tips_.push_back({supRun_, "support.auto"});
  tips_.push_back({clear, "support.clear"});
  f->addSpacing(4);
  auto* presetsTitle = new QLabel(u8("Наборы автоподдержек"));
  presetsTitle->setObjectName("muted");
  f->addWidget(presetsTitle);
  f->addWidget(presetList_);
  auto* oleg = new QPushButton(u8("Олежка"));
  oleg->setMinimumHeight(34);
  auto* runRow = new QHBoxLayout;
  runRow->addWidget(supRun_, 1);
  runRow->addWidget(oleg);
  f->addLayout(runRow);
  f->addWidget(clear);
  tips_.push_back({oleg, "support.oleg"});
  connect(oleg, &QPushButton::clicked, this, [this] { runCommand("support.oleg"); });
  supInfo_ = new QLabel;
  supInfo_->setObjectName("muted");
  supInfo_->setWordWrap(true);
  supInfo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  f->addSpacing(4);
  f->addWidget(supInfo_);
  f->addStretch(1);
  auto* scroll = new QScrollArea;  // the page is taller than a small window: it scrolls instead of stretching the window
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // the body is always as wide as the panel shows, whatever its texts would like (another language, a larger
  // font): its rows give way instead of going out of sight on the right
  f->setSizeConstraint(QLayout::SetNoConstraint);
  body->setMinimumWidth(1);
  scroll->setWidget(body);
  v->addWidget(scroll, 1);

  connect(supPreset_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
    appSettings().setValue("supports/preset", supPreset_->currentData());
    supportPresetChanged();
  });
  // the list follows the presets (a Lychee import refills them) and the one picked, and picks in turn
  for (auto sig : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
    connect(supPreset_->model(), sig, this, [this] { QTimer::singleShot(0, this, &MainWindow::refreshPresetList); });
  connect(presetList_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row >= 0 && row != supPreset_->currentIndex()) supPreset_->setCurrentIndex(row);
  });
  connect(presetList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int row = presetList_->row(it);
    QTimer::singleShot(0, this, [this, row] { presetSettings(row); });
  });
  // the same for the sizes
  for (auto sig : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
    connect(supSize_->model(), sig, this, [this] { QTimer::singleShot(0, this, &MainWindow::refreshSizeList); });
  connect(sizeList_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row >= 0 && row != supSize_->currentIndex()) supSize_->setCurrentIndex(row);
  });
  connect(supSize_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    const QSignalBlocker block(sizeList_);
    sizeList_->setCurrentRow(i);
  });
  connect(sizeList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int row = sizeList_->row(it);
    QTimer::singleShot(0, this, [this, row] { sizeSettings(row); });
  });
  refreshSizeList();
  connect(supRun_, &QPushButton::clicked, this, [this] { runCommand("support.auto"); });
  connect(clear, &QPushButton::clicked, this, [this] { runCommand("support.clear"); });
  connect(&scene_, &Scene::changed, this, &MainWindow::refreshSupportInfo);
  connect(&scene_, &Scene::selectionChanged, this, &MainWindow::refreshSupportInfo);
  connect(view_, &Viewport::supportAddRequested, this, &MainWindow::addManualSupport);
  connect(view_, &Viewport::supportFootRequested, this, &MainWindow::placeFoot);
  connect(view_, &Viewport::supportFootGhostRequested, this, &MainWindow::footGhost);
  connect(view_, &Viewport::supportPendingCancelled, this, &MainWindow::cancelRow);
  connect(view_, &Viewport::supportBaseRequested, this, &MainWindow::moveSupportBase);
  connect(view_, &Viewport::supportAltClicked, this, &MainWindow::altOnSupport);
  connect(view_, &Viewport::supportGhostRequested, this, &MainWindow::ghostSupport);
  connect(view_, &Viewport::supportMoveRequested, this, &MainWindow::moveSupport);
  connect(view_, &Viewport::supportPreviewRequested, this, &MainWindow::previewSupport);
  connect(view_, &Viewport::supportTipRequested, this, &MainWindow::moveSupportTip);
  connect(view_, &Viewport::supportDeleteRequested, this, &MainWindow::deletePickedSupports);
  connect(supResize_, &QPushButton::clicked, this, &MainWindow::resizePickedSupports);
  connect(supDelete_, &QPushButton::clicked, this, &MainWindow::deletePickedSupports);
  auto pickedChanged = [this] {
    const int n = static_cast<int>(view_->selectedSupports().size());
    supResize_->parentWidget()->setVisible(n > 0);
    supPicked_->setText(n > 0 ? u8("Выделено поддержек: %1").arg(n) : QString());
    supPicked_->setVisible(n > 0);  // no empty line while nothing is picked
  };
  connect(view_, &Viewport::supportSelectionChanged, this, pickedChanged);
  pickedChanged();
  // another size chosen while supports are picked: they take it at once, no button needed
  connect(supSize_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::resizePickedSupports);
  connect(supSize_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::refreshSizeEditor);
  connect(view_, &Viewport::supportSelectionChanged, this, &MainWindow::refreshSizeEditor);
  refreshSizeEditor();
  const int saved = supPreset_->findData(appSettings().value("supports/preset").toString());
  {
    const QSignalBlocker block(supPreset_);
    supPreset_->setCurrentIndex(std::max(0, saved));
  }
  refreshPresetList();
  supportPresetChanged();
  return page;
}

// One row per preset, in the order of supPreset_; the cursor over a row shows what the preset does and its
// operations: its settings, and its numbers back as the catalog has them.
void MainWindow::refreshPresetList() {
  const QSignalBlocker block(presetList_);
  presetList_->clear();
  for (int i = 0; i < supPreset_->count(); ++i) {
    const std::string id = supPreset_->itemData(i).toString().toStdString();
    const rs::AutoSupportPreset* p = supportCat_.preset(id);
    auto* item = new QListWidgetItem;
    item->setSizeHint(QSize(0, 30));
    presetList_->addItem(item);
    auto reset = [this, id] {
      const rs::AutoSupportPreset* def = supportCatDefault_.preset(id);
      if (!def) return;
      for (rs::AutoSupportPreset& q : supportCat_.presets) {
        if (q.id != id) continue;
        rs::AutoSupportPreset d = *def;
        for (const PresetField& fld : presetFields()) fld.value(q) = fld.value(d);
      }
      appSettings().remove(QString("supports/preset/%1").arg(QString::fromStdString(id)));
      supportPresetChanged();
      refreshPresetList();
    };
    QWidget* row = hoverRow(supPreset_->itemText(i), {{Ico::Gear, u8("Настройки набора"), [this, i] { presetSettings(i); }},
                                                      {Ico::Reset, u8("Вернуть числа набора как в каталоге"), reset}});
    if (p) row->setToolTip(presetSummary(*p));
    presetList_->setItemWidget(item, row);
  }
  presetList_->setCurrentRow(supPreset_->currentIndex());
  // as tall as its rows: the panel scrolls, not the list
  presetList_->setFixedHeight(30 * presetList_->count() + 2 * presetList_->frameWidth());
}

// One row per support size, in the order of supSize_; the cursor over a row shows its numbers and operations.
void MainWindow::refreshSizeList() {
  const QSignalBlocker block(sizeList_);
  sizeList_->clear();
  for (int i = 0; i < supSize_->count(); ++i) {
    auto* item = new QListWidgetItem;
    item->setSizeHint(QSize(0, 30));
    sizeList_->addItem(item);
    QWidget* row = hoverRow(supSize_->itemText(i),
                            {{Ico::Gear, u8("Параметры профиля"), [this, i] { sizeSettings(i); }},
                             {Ico::Edit, u8("Переименовать"), [this, i] { sizeRename(i); }},
                             {Ico::Reset, u8("Как в каталоге"), [this, i] {
                                supSize_->setCurrentIndex(i);
                                view_->clearSupportSelection();  // the size itself, not the picked supports
                                if (auto* b = supParams_->findChild<QPushButton*>("sizeReset")) b->click();
                                refreshSizeList();
                              }}});
    if (const rs::SupportSize* z = supportCat_.size(supSize_->itemData(i).toString().toStdString())) {
      rs::SupportSize copy = *z;  // sizeFields hands out pointers into the size it is given
      QString tip = QString("<b>%1</b>").arg(supSize_->itemText(i).toHtmlEscaped());
      for (const SizeField& f : sizeFields(copy)) tip += QString("<br>%1: %2").arg(u8(f.label)).arg(*f.value, 0, 'f', f.decimals);
      row->setToolTip(tip);
    }
    sizeList_->setItemWidget(item, row);
  }
  sizeList_->setCurrentRow(supSize_->currentIndex());
  // seven rows at least, and as many more as a tall window has room for; the rest scroll in the list
  const int frame = 2 * sizeList_->frameWidth();
  sizeList_->setMinimumHeight(30 * std::min(7, sizeList_->count()) + frame);
  sizeList_->setMaximumHeight(30 * sizeList_->count() + frame);
}

void MainWindow::sizeSettings(int i) {
  if (i < 0 || i >= supSize_->count()) return;
  supSize_->setCurrentIndex(i);
  view_->clearSupportSelection();  // the window edits the size: an edit must not go to picked supports
  refreshSizeEditor();
  sizeDlg_->setWindowTitle(u8("Профиль поддержки: %1").arg(supSize_->itemText(i)));
  sizeDlg_->exec();
  sizeEdited();  // an edit still waiting for its timer
  refreshSizeList();
}

void MainWindow::sizeRename(int i) {
  if (i < 0 || i >= supSize_->count()) return;
  const QString id = supSize_->itemData(i).toString();
  bool ok = false;
  const QString name = QInputDialog::getText(this, u8("Переименовать размер"), u8("Название"), QLineEdit::Normal,
                                             supSize_->itemText(i), &ok).trimmed();
  if (!ok || name.isEmpty()) return;
  for (rs::SupportSize& z : supportCat_.sizes)
    if (z.id == id.toStdString()) z.name = name.toStdString();
  supSize_->setItemText(i, name);
  appSettings().setValue(QString("supports/size/%1/name").arg(id), name);
  refreshSizeList();
}

void MainWindow::presetSettings(int i) {
  if (i < 0 || i >= supPreset_->count()) return;
  supPreset_->setCurrentIndex(i);
  presetDlg_->setWindowTitle(u8("Набор автоподдержек: %1").arg(supPreset_->itemText(i)));
  presetDlg_->exec();
  refreshPresetList();  // the tooltips show the numbers as they are now
}

void MainWindow::supportPresetChanged() {
  if (presetList_) {
    const QSignalBlocker block(presetList_);
    presetList_->setCurrentRow(supPreset_->currentIndex());
  }
  const rs::AutoSupportPreset* p = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!p) return;
  supIslands_->setChecked(p->islands);
  supOverhangs_->setChecked(p->overhangs);
  supStab_->setChecked(p->stabilization);
  supGround_->setChecked(p->onlyOnGround);
  supLift_->setChecked(p->autolift);
  supLiftH_->setValue(p->liftHeight);
  rs::AutoSupportPreset q = *p;
  for (const PresetField& fld : presetFields())
    for (const auto& [key, box] : presetBoxes_)
      if (key == fld.key) {
        const QSignalBlocker block(box);
        box->setValue(fld.value(q));
      }
  refreshSupportInfo();
}

std::vector<int> MainWindow::supportTargets() const {
  std::vector<int> rows;
  for (int i = 0; i < scene_.count(); ++i)
    if (scene_.at(i).visible && scene_.at(i).selected) rows.push_back(i);
  if (rows.empty())
    for (int i = 0; i < scene_.count(); ++i)
      if (scene_.at(i).visible) rows.push_back(i);
  return rows;
}

void MainWindow::refreshSupportInfo() {
  if (!supInfo_) return;
  rs::SupportReport sum;
  int models = 0;
  const std::vector<int> rows = supportTargets();
  for (int i : rows)
    if (const SupportSet* s = scene_.at(i).supports.get()) {
      ++models;
      for (size_t k = 0; k < rs::kSupportKinds; ++k) {
        sum.made[k] += s->report.made[k];
        sum.cancelled[k] += s->report.cancelled[k];
      }
      sum.pillars += s->report.pillars;
      sum.tilted += s->report.tilted;
      sum.onModel += s->report.onModel;
    }
  // a label that wraps lines reports too small a height to the layout, which then squeezes it: say how high it is
  auto fit = [this] { supInfo_->setMinimumHeight(supInfo_->heightForWidth(222)); };
  if (models == 0) {
    supInfo_->setText(rows.empty() ? u8("Нет моделей")
                                   : u8("У моделей нет поддержек. «Авто-поддержки» ставит их на выбранные модели, "
                                        "а если ничего не выбрано, то на все."));
    fit();
    return;
  }
  int cancelled = 0;
  for (int c : sum.cancelled) cancelled += c;
  auto made = [&](rs::SupportKind k) { return sum.made[static_cast<size_t>(k)]; };
  QString t = u8("Поддержек: %1 (моделей: %2)\nострова %3 · нависания %4 · стабилизация %5 · ручные %6\n"
                 "столбы %7 · с наклоном %8 · на модели %9")
                  .arg(sum.total())
                  .arg(models)
                  .arg(made(rs::SupportKind::Island))
                  .arg(made(rs::SupportKind::Overhang))
                  .arg(made(rs::SupportKind::Stabilization))
                  .arg(made(rs::SupportKind::Manual))
                  .arg(sum.pillars)
                  .arg(sum.tilted)
                  .arg(sum.onModel);
  if (cancelled) t += u8("\nне поставлено (некуда опереть): %1").arg(cancelled);
  supInfo_->setText(t);
  fit();
}

// What renumbers or swaps the models waits for the auto-support job (its results find their model by id anyway).
bool MainWindow::supportBusy() {
  if (!supportJob_) return false;
  statusBar()->showMessage(u8("Дождитесь окончания текущей операции"), 4000);
  return true;
}

void MainWindow::runAutoSupports() {
  if (supportJob_) {
    statusBar()->showMessage(u8("Поддержки уже считаются"), 3000);
    return;
  }
  const std::vector<int> rows = supportTargets();
  if (rows.empty()) {
    statusBar()->showMessage(u8("Нет моделей"), 4000);
    return;
  }
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!base) return;
  auto job = std::make_shared<SupportJob>();
  job->preset = *base;
  job->preset.islands = supIslands_->isChecked();
  job->preset.overhangs = supOverhangs_->isChecked();
  job->preset.stabilization = supStab_->isChecked();
  job->preset.onlyOnGround = supGround_->isChecked();
  job->preset.autolift = supLift_->isChecked();
  job->preset.liftHeight = supLiftH_->value();
  job->cat = supportCat_;
  job->layerHeight = std::max(0.02, state_.print.layerHeight);

  // one undo step takes back the lift and the supports
  scene_.pushUndo();
  for (int i : rows) {
    ModelItem& m = scene_.at(i);
    if (job->preset.autolift && std::fabs(m.lift - job->preset.liftHeight) > 1e-9) {
      m.lift = job->preset.liftHeight;
      scene_.touch(i);
    }
    auto set = std::make_shared<SupportSet>();
    set->rotationDeg = m.pl.rotationDeg;
    set->scale = m.pl.scale;
    set->lift = m.lift;
    set->x = m.pl.position.x;
    set->y = m.pl.position.y;
    job->tasks.push_back({m.id, m.base, placedCopy(m), set});
  }
  SupportJob* j = job.get();
  job->ctl.progress = [j](int done, int total) {
    j->layer = done;
    j->layers = total;
  };
  job->timer.start();
  job->fut = std::async(std::launch::async, [j] {
    for (size_t k = 0; k < j->tasks.size() && !j->ctl.cancel; ++k) {
      j->model = static_cast<int>(k);
      j->layer = 0;
      j->layers = 0;
      SupportJob::Task& t = j->tasks[k];
      t.set->supports = rs::autoSupport(t.world, j->preset, j->cat, j->layerHeight, &t.set->report, &j->ctl);
      t.set->mesh = std::make_shared<rs::Mesh>(rs::supportMesh(t.set->supports));
    }
  });
  supportJob_ = job;
  supRun_->setEnabled(false);
  connect(&job->tick, &QTimer::timeout, this, &MainWindow::supportTick);
  job->tick.start(100);
  supportTick();
}

void MainWindow::supportTick() {
  const std::shared_ptr<SupportJob> job = supportJob_;
  if (!job) return;
  if (job->fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    const int n = static_cast<int>(job->tasks.size()), k = job->model + 1, layers = job->layers;
    QString text = u8("Поддержки: модель %1 из %2").arg(k).arg(n);
    if (layers > 0) text += u8(" · слой %1 из %2").arg(job->layer.load()).arg(layers);
    showProgress(text, (k - 1) * 100 + (layers > 0 ? job->layer * 100 / layers : 0), n * 100,
                 [job] { job->ctl.cancel = true; });
    return;
  }
  job->tick.stop();
  job->fut.get();
  supportJob_.reset();
  hideProgress();
  supRun_->setEnabled(true);
  if (job->ctl.cancel) {
    statusBar()->showMessage(u8("Поддержки: отменено"), 4000);
    jobEnded(false);
    return;
  }
  int total = 0, cancelled = 0, models = 0;
  for (SupportJob::Task& t : job->tasks) {
    // the model may have been removed, turned or rescaled meanwhile: then its supports are dropped
    const int row = scene_.rowOf(t.id);
    if (row < 0) continue;
    const ModelItem& m = scene_.at(row);
    const SupportSet& s = *t.set;
    if (m.base != t.base || m.pl.rotationDeg.x != s.rotationDeg.x || m.pl.rotationDeg.y != s.rotationDeg.y ||
        m.pl.rotationDeg.z != s.rotationDeg.z || m.pl.scale.x != s.scale.x || m.pl.scale.y != s.scale.y ||
        m.pl.scale.z != s.scale.z || m.lift != s.lift)
      continue;
    total += s.report.total();
    for (int c : s.report.cancelled) cancelled += c;
    ++models;
    scene_.setSupports(row, t.set);
  }
  QString line = u8("Поддержки: %1 на моделях: %2").arg(total).arg(models);
  if (cancelled) line += u8(", не поставлено %1").arg(cancelled);
  line += u8(" · %1 с").arg(job->timer.elapsed() / 1000.0, 0, 'f', 1);
  showToast({line}, total > 0);
  statusBar()->showMessage(line, 6000);
  jobEnded(total > 0);
}

bool MainWindow::makeSupport(int i, const rs::Vec3& point, const rs::Vec3& normal, const rs::SupportSize& size,
                             rs::SupportKind kind, rs::Support& out, bool quiet, std::vector<size_t> leaveOut) {
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  if (!base) return false;
  rs::AutoSupportPreset preset = *base;
  preset.onlyOnGround = supGround_->isChecked();
  rs::SupportPoint pt;
  pt.p = point;
  pt.n = normal;
  pt.kind = kind;
  pt.size = size;
  // the other supports of the model are in the way like the model itself: a new column goes round them, and its tip
  // may rest on one of them
  if (supportTarget(i, true, std::move(leaveOut), true)->build(pt, preset, out)) return true;
  if (!quiet) statusBar()->showMessage(u8("Сюда поддержку не поставить: до платформы не дойти, а опереть на модель нельзя"), 5000);
  return false;
}

const rs::SupportBuilder* MainWindow::supportTarget(int i, bool withSupports, std::vector<size_t> leaveOut, bool wait) {
  const ModelItem& it = scene_.at(i);
  std::sort(leaveOut.begin(), leaveOut.end());
  const SupportTarget& k = supTarget_;
  if (!k.builder.valid() || k.model != i || k.base != it.base || std::memcmp(&k.pl, &it.pl, sizeof(rs::Placement)) != 0 ||
      k.set != it.supports || k.withSupports != withSupports || k.leaveOut != leaveOut) {
    std::vector<rs::Support> list;  // the supports in the way; their mesh is made in the background below
    if (withSupports) {
      const std::vector<rs::Support> all = scene_.supportsWorld(i);
      for (size_t s = 0; s < all.size(); ++s)
        if (!std::binary_search(leaveOut.begin(), leaveOut.end(), s)) list.push_back(all[s]);
    }
    // a builder still being made is kept until it is done: letting it go would wait for it here
    if (k.builder.valid() && k.builder.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      supTargetsLeft_.push_back(k.builder);
    supTargetsLeft_.erase(std::remove_if(supTargetsLeft_.begin(), supTargetsLeft_.end(),
                                         [](const auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }),
                          supTargetsLeft_.end());
    // the model placed as Scene::recompute places it (the same numbers as its `world`), with the other supports
    // the model's own builder (its big lookup grid) is made only when the model or its placement changed; the supports
    // in the way get a small grid of their own on top of it, which is all a new support asks for
    const SupportTarget& m = supModel_;
    if (!m.builder.valid() || m.model != i || m.base != it.base || std::memcmp(&m.pl, &it.pl, sizeof(rs::Placement)) != 0) {
      if (m.builder.valid() && m.builder.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        supTargetsLeft_.push_back(m.builder);  // dropping it unfinished would wait for it here
      auto model = [base = it.base, pl = it.pl] {  // placed as Scene::recompute places it (the numbers of its world)
        return std::make_shared<const rs::SupportBuilder>(base->placed(pl));
      };
      supModel_ = {i, it.base, it.pl, nullptr, false, {}, std::async(std::launch::async, std::move(model)).share()};
    }
    auto make = [model = supModel_.builder, list = std::move(list)] {
      const std::shared_ptr<const rs::SupportBuilder> b = model.get();
      return list.empty() ? b : std::make_shared<const rs::SupportBuilder>(b->withObstacles(rs::supportMesh(list)));
    };
    supTarget_ = {i, it.base, it.pl, it.supports, withSupports, std::move(leaveOut),
                  std::async(std::launch::async, std::move(make)).share()};
  }
  return wait ? supTarget_.builder.get().get() : nullptr;
}

void MainWindow::prepareSupportTarget() {
  if (!modes_ || modes_->currentIndex() != kModeSupports) return;
  const int i = scene_.selected() >= 0 ? scene_.selected() : (scene_.count() > 0 ? 0 : -1);
  if (i < 0 || !scene_.at(i).visible) return;
  supportTarget(i, true, {}, false);
}

// The direction a support's tip comes from: from the contact point towards its joint (outwards from the model).
static rs::Vec3 tipNormal(const rs::Support& s) {
  const rs::Vec3 d = s.tipJoin - s.tip;
  const double l = rs::length(d);
  return l > 1e-9 ? d * (1.0 / l) : rs::Vec3{0, 0, -1};
}

void MainWindow::moveSupport(int i, int k, const QVector3D& point, const QVector3D& normal) {
  if (i < 0 || i >= scene_.count()) return;
  std::vector<rs::Support> list = scene_.supportsWorld(i);
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  if (normal.z() > 0.2f) {
    statusBar()->showMessage(u8("Поддержку ставят на поверхность, обращённую вниз или вбок"), 4000);
    return;
  }
  // only the tip goes: the foot stays where it stands (Alt+V puts it under the tip again, round the model)
  list[static_cast<size_t>(k)] = rs::moveSupportTip(list[static_cast<size_t>(k)], {point.x(), point.y(), point.z()},
                                                    {normal.x(), normal.y(), normal.z()});
  scene_.setSupportList(i, list);  // the same place in the list: the support stays picked
  statusBar()->showMessage(u8("Кончик перенесён, основание на месте (Alt+V — поставить основание под кончик)"), 4000);
}

// A brace has no tie to its columns, only its two ends: a brace with an end that sat on the column of a support that
// moved (`moved`: its place in `list` and how it was) and is not on that column now would hang in the air. Such braces
// go from `list`; how many.
static int dropLooseBraces(std::vector<rs::Support>& list, const std::vector<std::pair<size_t, rs::Support>>& moved) {
  using rs::onColumn;
  std::vector<char> loose(list.size(), 0);
  for (const auto& [k, before] : moved)
    for (size_t b = 0; b < list.size(); ++b)
      if (list[b].brace)
        for (const rs::Vec3& end : {list[b].tip, list[b].base})
          if (onColumn(end, before) && !onColumn(end, list[k])) loose[b] = 1;
  int dropped = 0;
  for (size_t k = list.size(); k-- > 0;)
    if (loose[k]) {
      list.erase(list.begin() + static_cast<std::ptrdiff_t>(k));
      ++dropped;
    }
  return dropped;
}

// The picked supports of each model, as places in its list: (model, places), in the order of the models.
static std::vector<std::pair<int, std::vector<size_t>>> pickedByModel(const std::vector<std::pair<int, int>>& picked) {
  std::vector<std::pair<int, std::vector<size_t>>> out;
  for (const auto& [m, k] : picked) {
    if (out.empty() || out.back().first != m) out.push_back({m, {}});
    out.back().second.push_back(static_cast<size_t>(k));
  }
  return out;
}

// Alt+click on the plate right after an Alt+click on the model: the support that click put stands there. Its tip
// stays; the column rises from the new foot and turns to the tip at a knee above it.
// The support of the first Alt click with the second click at `at`: its foot there on the plate, or (`onSupport`)
// a slanted part from the end of its tip into the column of the support clicked, with no foot of its own.
// The point on the axis of a column (of any support but `skip`) nearest to `p`, no further out than its radius plus
// `slack`, and in `dir` the way that column runs up there, `fillet` long or as far as it goes down (past the end of a
// leaning part a fillet along it would stick out). False when none is that near.
bool MainWindow::columnAxis(const rs::Vec3& p, double slack, std::pair<int, int> skip, double fillet, rs::Vec3& at,
                            rs::Vec3* dir) const {
  double best = 1e300;
  for (int mi = 0; mi < scene_.count(); ++mi) {
    const std::vector<rs::Support> list = scene_.supportsWorld(mi);
    for (size_t k = 0; k < list.size(); ++k) {
      const rs::Support& o = list[k];
      if (o.brace || std::make_pair(mi, static_cast<int>(k)) == skip) continue;
      for (const auto& [a, b] : {std::make_pair(o.tipJoin, o.knee), std::make_pair(o.knee, o.base)}) {
        const rs::Vec3 ab = b - a, q = rs::nearestOnSegment(p, a, b);
        const double l2 = rs::dot(ab, ab), d = rs::length(p - q);
        if (d < best && d < o.size.columnD / 2 + slack) {
          best = d;
          at = q;
          if (dir && l2 > 0) {
            const rs::Vec3 up = ab.z >= 0 ? ab * (1.0 / std::sqrt(l2)) : ab * (-1.0 / std::sqrt(l2));
            const rs::Vec3 lower = a.z <= b.z ? a : b;
            *dir = up * std::min(fillet, rs::length(q - lower));
          }
        }
      }
    }
  }
  return best < 1e300;
}

bool MainWindow::footed(const QVector3D& at, bool onSupport, rs::Support& out) const {
  if (rowModel_ < 0 || rowModel_ >= scene_.count()) return false;
  const bool thin = QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier;  // as held now
  out = rowPending_[thin];
  out.onModel = false;
  out.footDir = {0, 0, 1};
  // a click is on the surface of a column: the point on its axis
  auto axis = [&](const QVector3D& c, rs::Vec3* dir) {
    rs::Vec3 got{c.x(), c.y(), c.z()};
    columnAxis(got, 0.5, {-1, -1}, 2.5 * out.size.columnD / 2, got, dir);
    return got;
  };
  if (onSupport && rowOnSupport_) {  // from a support to a support: a brace between their axes, as Alt+B makes
    out = {};
    out.kind = rs::SupportKind::Reinforcement;
    out.size = rowPending_[thin].size;
    // thin (Ctrl): as thick as the column of a mini support
    out.size.columnD = thin ? rowPending_[1].size.columnD : rs::BraceOptions{}.diameter;
    out.brace = out.onModel = true;
    out.tip = out.tipJoin = out.knee = axis(rowFrom_, nullptr);
    out.base = axis(at, nullptr);
    return rs::length(out.base - out.tip) > out.size.columnD;
  }
  if (onSupport) {
    out.joined = true;
    out.knee = out.tipJoin;
    out.base = axis(at, &out.footDir);
    return true;
  }
  out.joined = false;
  out.base = {at.x(), at.y(), 0};
  out = rs::moveSupportTip(out, out.tip, tipNormal(out));  // the tip as it was, the knee over the new foot
  return true;
}

void MainWindow::endRow() {
  rowModel_ = -1;
  view_->setSupportPending(false);
}

// Right click, Esc or Alt let go between the two clicks: the support waiting is not put.
void MainWindow::cancelRow() {
  if (rowModel_ < 0) return;
  endRow();
  view_->setSupportPreview({});
  statusBar()->showMessage(u8("Установка поддержки отменена"), 3000);
}

void MainWindow::footGhost(const QVector3D& at, bool onSupport) {
  rs::Support s;
  if (!footed(at, onSupport, s)) {
    view_->setSupportPreview({});
    return;
  }
  std::vector<rs::Support> all = mirrorFooted(rowModel_, s);
  all.push_back(s);
  view_->setSupportPreview(rs::supportMesh(all, rs::kSupportViewSegments), true);
}

void MainWindow::placeFoot(const QVector3D& at, bool onSupport) {
  rs::Support s;
  if (!footed(at, onSupport, s)) {
    endRow();
    statusBar()->showMessage(u8("Alt+клик по модели ставит кончик, второй Alt+клик — основание на столе или слияние с поддержкой"), 5000);
    return;
  }
  const std::vector<rs::Support> others = mirrorFooted(rowModel_, s);
  scene_.beginBatch();
  scene_.addSupport(rowModel_, s);
  for (const rs::Support& o : others) scene_.addSupport(rowModel_, o);
  scene_.endBatch();
  endRow();  // the pair of clicks is used up
  view_->setSupportPreview({});
  statusBar()->showMessage(s.brace ? u8("Распорка поставлена") : onSupport ? u8("Поддержка слита с другой")
                                                                      : u8("Поддержка поставлена с основанием в точке клика"),
                           3000);
}

// Alt+V: the picked supports made straight, the column straight down under the tip (on the model, if it is there).
void MainWindow::realignPickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (picked.empty()) {
    statusBar()->showMessage(u8("Выберите поддержки: Alt+V ставит их основания ровно под кончики"), 4000);
    return;
  }
  int done = 0, bracesDropped = 0;
  scene_.beginBatch();  // one undo step for all of them
  for (const auto& [model, places] : pickedByModel(picked)) {
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<char> moving(list.size(), 0);
    for (size_t k : places)
      if (k < list.size()) moving[k] = 1;
    // what is in the way: the model and the supports that stay (one lookup grid for all of them)
    const rs::SupportBuilder* target = supportTarget(model, true, std::vector<size_t>(places.begin(), places.end()), true);
    std::vector<std::pair<size_t, rs::Support>> moved;
    for (size_t k = 0; k < list.size(); ++k) {
      if (!moving[k] || list[k].brace) continue;
      moved.push_back({k, list[k]});
      list[k] = target->straighten(list[k]);
      ++done;
    }
    bracesDropped += dropLooseBraces(list, moved);
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  if (bracesDropped > 0) view_->clearSupportSelection();  // the places in the lists moved up: the picks would be others
  QString msg = u8("Основания под кончиками: поддержек %1").arg(done);
  if (bracesDropped > 0) msg += u8(", убрано повисших распорок %1").arg(bracesDropped);
  statusBar()->showMessage(msg, 5000);
}

// Alt+N: the picked supports of a model joined into one: their slanted parts meet above the middle of them and one
// trunk goes down from there to one foot.
void MainWindow::mergePickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  int merged = 0, bracesDropped = 0;
  QString refused;
  scene_.beginBatch();  // one undo step for all of them
  for (const auto& [model, places] : pickedByModel(picked)) {
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<rs::Support> group;
    std::vector<size_t> where;
    for (size_t k : places)
      if (k < list.size() && !list[k].brace) {
        group.push_back(list[k]);
        where.push_back(k);
      }
    if (group.size() < 2) continue;
    // only the model is in the way (the supports joined are what is built)
    std::string why;
    if (!supportTarget(model, false, {}, true)->merge(group, why)) {
      // the reasons of the core, in the words of the program
      refused = why.find("too far") != std::string::npos ? u8("поддержки слишком далеко друг от друга или слишком низко")
                : why.find("under the place") != std::string::npos ? u8("под местом схода модель")
                : why.find("slanted") != std::string::npos ? u8("наклонная часть прошла бы сквозь модель")
                                                           : QString::fromStdString(why);
      continue;
    }
    std::vector<std::pair<size_t, rs::Support>> moved;
    for (size_t g = 0; g < where.size(); ++g) {
      moved.push_back({where[g], list[where[g]]});
      list[where[g]] = group[g];
    }
    bracesDropped += dropLooseBraces(list, moved);
    merged += static_cast<int>(group.size());
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  if (bracesDropped > 0) view_->clearSupportSelection();  // the places in the lists moved up: the picks would be others
  if (merged == 0) {
    statusBar()->showMessage(refused.isEmpty() ? u8("Выберите две поддержки или больше на одной модели: Alt+N сводит их на одно основание")
                                               : u8("Не объединено: ") + refused,
                             6000);
    return;
  }
  QString msg = u8("Объединено поддержек: %1").arg(merged);
  if (bracesDropped > 0) msg += u8(", убрано повисших распорок %1").arg(bracesDropped);
  if (!refused.isEmpty()) msg += u8(" · не все: ") + refused;
  statusBar()->showMessage(msg, 6000);
}

// While a picked support is dragged: the support that would stand at the cursor, or nothing where it cannot.
void MainWindow::previewSupport(int i, int k, const QVector3D& point, const QVector3D& normal) {
  const std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size()) || normal.z() > 0.2f) {
    view_->setSupportPreview({});
    return;
  }
  const rs::Support s = rs::moveSupportTip(list[static_cast<size_t>(k)], {point.x(), point.y(), point.z()},
                                           {normal.x(), normal.y(), normal.z()});
  view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
}

// A point of a support dragged by its gizmo to `pos` (world). The tip (0) lands on the nearest surface a support may
// touch, and the support is built again for it; the other points (the end of the tip cone, the knee, the foot on the
// model) move freely and the support follows them.
void MainWindow::moveSupportTip(int i, int k, int point, const QVector3D& pos, int handle, bool commit) {
  (void)handle;
  std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  if (point != 0) {
    rs::Support s = list[static_cast<size_t>(k)];
    rs::Vec3 p{pos.x(), pos.y(), pos.z()};
    if (!s.onModel && point != 3) p.z = std::max(p.z, s.size.baseH + 0.3);  // not into the plate
    if (s.joined) {  // one slanted part from the end of the tip into another column: the joint slides along columns
      if (point == 1) s.tipJoin = s.knee = p;
      else if (!columnAxis(p, 1e9, {i, k}, 2.5 * s.size.columnD / 2, s.base, &s.footDir)) return;
    } else {
      if (point == 1) s.tipJoin = p;
      else if (point == 2) s.knee = p;
      else if (s.onModel) s.base = p;
      else s.knee = {p.x, p.y, s.knee.z};  // the foot of a column on the plate is under the knee: they go together
      if (!s.onModel) s.base = {s.knee.x, s.knee.y, 0};  // the foot of a column on the plate is under the knee
    }
    if (rs::length(s.tipJoin - s.tip) < 0.3) {
      view_->setSupportPreview({});
      return;
    }
    if (!commit) {
      view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
      return;
    }
    list[static_cast<size_t>(k)] = s;
    scene_.setSupportList(i, list);
    statusBar()->showMessage(u8("Точка опоры перенесена"), 3000);
    return;
  }
  rs::Vec3 hit, n;
  if (!rs::nearestSurface(scene_.at(i).world(), {pos.x(), pos.y(), pos.z()}, 8.0, 0.2, hit, n)) {
    view_->setSupportPreview({});
    if (commit) statusBar()->showMessage(u8("Здесь нет поверхности, на которую можно опереть поддержку"), 4000);
    return;
  }
  const QVector3D h(static_cast<float>(hit.x), static_cast<float>(hit.y), static_cast<float>(hit.z));
  const QVector3D nn(static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z));
  if (commit) moveSupport(i, k, h, nn);
  else previewSupport(i, k, h, nn);
}

// Alt+drag of a support: the tip stays, the foot goes to the plate at `at` (the knee over it), or the support joins
// the one under the cursor. Braces left without their column go.
void MainWindow::moveSupportBase(int i, int k, const QVector3D& from, const QVector3D& at, bool onSupport, bool commit) {
  std::vector<rs::Support> list = i >= 0 && i < scene_.count() ? scene_.supportsWorld(i) : std::vector<rs::Support>();
  if (k < 0 || k >= static_cast<int>(list.size())) return;
  const rs::Support old = list[static_cast<size_t>(k)];
  rs::Support s = old;
  if (s.brace) {  // the end grabbed slides along a column (its own or another), the other one stays
    rs::Vec3 p;
    if (!onSupport || !columnAxis({at.x(), at.y(), at.z()}, 0.5, {i, k}, 0, p, nullptr)) {
      view_->setSupportPreview({});
      return;
    }
    p.z = std::max(p.z, s.size.baseH + s.size.coneH);  // not into the base cone
    const rs::Vec3 f{from.x(), from.y(), from.z()};
    if (rs::length(f - s.tip) <= rs::length(f - s.base)) s.tip = s.tipJoin = s.knee = p;
    else s.base = p;
    if (rs::length(s.base - s.tip) < s.size.columnD) {
      view_->setSupportPreview({});
      return;
    }
    view_->setSupportPreview(commit ? rs::Mesh() : rs::supportMesh({s}, rs::kSupportViewSegments));
    if (!commit) return;
    list[static_cast<size_t>(k)] = s;
    scene_.setSupportList(i, list);
    statusBar()->showMessage(u8("Распорка перенесена"), 3000);
    return;
  }
  s.onModel = false;
  s.footDir = {0, 0, 1};
  if (onSupport) {
    s.joined = true;
    s.knee = s.tipJoin;
    if (!columnAxis({at.x(), at.y(), at.z()}, 0.5, {i, k}, 2.5 * s.size.columnD / 2, s.base, &s.footDir)) {
      view_->setSupportPreview({});
      return;
    }
  } else {
    s.joined = false;
    s.base = {at.x(), at.y(), 0};
    s = rs::moveSupportTip(s, s.tip, tipNormal(s));  // the tip as it was, the knee over the new foot
  }
  if (!commit) {
    view_->setSupportPreview(rs::supportMesh({s}, rs::kSupportViewSegments));
    return;
  }
  view_->setSupportPreview({});
  list[static_cast<size_t>(k)] = s;
  const int dropped = dropLooseBraces(list, {{static_cast<size_t>(k), old}});
  scene_.setSupportList(i, list);
  QString line = onSupport ? u8("Поддержка слита с другой") : u8("Основание перенесено, кончик на месте");
  if (dropped) line += u8(", убрано повисших распорок %1").arg(dropped);
  statusBar()->showMessage(line, 4000);
}

void MainWindow::resizePickedSupports() {
  if (const rs::SupportSize* size = supportCat_.size(supSize_->currentData().toString().toStdString()))
    applySizeToPicked(*size);
}

void MainWindow::applySizeToPicked(const rs::SupportSize& size) {
  applySizeEdit([&](rs::SupportSize& z) { z = size; });
}

void MainWindow::applySizeEdit(const std::function<void(rs::SupportSize&)>& edit, std::vector<std::pair<int, int>> which) {
  std::vector<std::pair<int, int>> picked = which.empty() ? view_->selectedSupports() : std::move(which);
  if (picked.empty()) return;
  std::sort(picked.begin(), picked.end());  // picked with Shift may come in any order: one pass per model
  int done = 0, failed = 0;
  scene_.beginBatch();  // one undo step for all of them
  for (size_t a = 0; a < picked.size();) {
    const int model = picked[a].first;
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    // all the picked of this model are left out of the obstacles: one builder for them (not one each), and they do
    // not stand in each other's way with their old size
    std::vector<size_t> leaveOut;
    for (size_t b = a; b < picked.size() && picked[b].first == model; ++b) leaveOut.push_back(static_cast<size_t>(picked[b].second));
    for (; a < picked.size() && picked[a].first == model; ++a) {
      const int k = picked[a].second;
      if (k >= static_cast<int>(list.size())) continue;
      const rs::Support old = list[static_cast<size_t>(k)];
      rs::SupportSize size = old.size;
      edit(size);
      rs::Support s;
      if (makeSupport(model, old.tip, tipNormal(old), size, old.kind, s, false, leaveOut)) {
        list[static_cast<size_t>(k)] = s;
        ++done;
      } else {
        ++failed;
      }
    }
    scene_.setSupportList(model, list);
  }
  scene_.endBatch();
  QString msg = u8("Параметры применены: поддержек %1").arg(done);
  if (failed) msg += u8(", не перестроено %1 (остались прежними)").arg(failed);
  statusBar()->showMessage(msg, 5000);
}

void MainWindow::bracesCommand(bool on) {
  // with supports picked the bars are for them alone: the buttons work on the picked ones, if there are any
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  std::vector<int> rows;
  for (const auto& [m, k] : picked)
    if (rows.empty() || rows.back() != m) rows.push_back(m);
  if (rows.empty()) rows = supportTargets();
  if (!on) {
    const int n = scene_.removeBraces(rows, picked);
    statusBar()->showMessage(n ? u8("Распорок убрано: %1").arg(n) : u8("Распорок нет"), 4000);
    return;
  }
  rs::BraceOptions o;
  o.stepZ = supBraceStep_->value();
  o.cross = supBraceCross_->isChecked();
  QSettings s = appSettings();
  s.setValue("supports/braceStep", o.stepZ);
  s.setValue("supports/braceCross", o.cross);
  const int n = scene_.addBraces(rows, o, picked);
  const QString line = n ? u8("Распорок: %1").arg(n)
                   : !picked.empty() ? u8("Между выбранными поддержками распорки не поставить: нужны две колонны на столе рядом, но не вплотную, и не за моделью")
                         : u8("Распорки некуда поставить: нужны две колонны на столе рядом, но не вплотную, и не за моделью");
  showToast({line}, n > 0);
  statusBar()->showMessage(line, 5000);
}

// Alt+click on a support: the second click of a pair, the support waiting stands on this one; else the first, a tip
// on it (braces: Alt+B).
void MainWindow::altOnSupport(int m, int, const QVector3D& at, const QVector3D& normal) {
  if (rowModel_ >= 0) {
    placeFoot(at, true);
  } else {
    addManualSupport(m, at, normal, QGuiApplication::keyboardModifiers() & Qt::ControlModifier, true);
    rowOnSupport_ = rowModel_ >= 0;  // the second click on a support then makes a brace
  }
}

void MainWindow::raftCommand(bool on) {
  const std::vector<int> rows = supportTargets();
  const double t = supRaftT_->value(), margin = supRaftM_->value();
  if (on) {
    QSettings s = appSettings();
    s.setValue("supports/raftThickness", t);
    s.setValue("supports/raftMargin", margin);
  }
  int done = 0;
  QString why;
  for (int i : rows) {
    QString one;
    if (scene_.setRaft(i, on, t, margin, &one)) ++done;
    else if (why.isEmpty()) why = one;
  }
  QString line = on ? u8("Подложка: моделей %1").arg(done) : u8("Подложка убрана: моделей %1").arg(done);
  if (!why.isEmpty()) line += " · " + why;
  showToast({line}, done > 0);
  statusBar()->showMessage(line, 7000);
}

void MainWindow::deletePickedSupports() {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (picked.empty()) return;
  view_->clearSupportSelection();
  scene_.beginBatch();
  int supports = 0, braces = 0;
  for (size_t a = 0; a < picked.size();) {
    const int model = picked[a].first;
    std::vector<rs::Support> list = scene_.supportsWorld(model);
    std::vector<char> drop(list.size(), 0);
    for (; a < picked.size() && picked[a].first == model; ++a)
      if (picked[a].second < static_cast<int>(list.size())) drop[static_cast<size_t>(picked[a].second)] = 1;
    rs::dropDependents(list, drop);  // with them: their braces and the supports joined into them
    std::vector<rs::Support> kept;
    for (size_t k = 0; k < list.size(); ++k) {
      if (!drop[k]) kept.push_back(list[k]);
      else ++(list[k].brace ? braces : supports);
    }
    scene_.setSupportList(model, kept);
  }
  scene_.endBatch();
  QString line = u8("Удалено поддержек: %1").arg(supports);
  if (braces > 0) line += u8(", убрано повисших распорок %1").arg(braces);
  statusBar()->showMessage(line, 3000);
}

// The size the fields show: that of the first picked support (true), or the chosen one of the catalog.
bool MainWindow::sizeSource(rs::SupportSize& out) const {
  const std::vector<std::pair<int, int>> picked = view_->selectedSupports();
  if (!picked.empty() && picked[0].first < scene_.count()) {
    const std::vector<rs::Support> list = scene_.supportsWorld(picked[0].first);
    if (picked[0].second < static_cast<int>(list.size())) {
      out = list[static_cast<size_t>(picked[0].second)].size;
      return true;
    }
  }
  if (const rs::SupportSize* z = supportCat_.size(supSize_->currentData().toString().toStdString())) out = *z;
  return false;
}

void MainWindow::refreshSizeEditor() {
  if (sizeBoxes_.empty()) return;
  rs::SupportSize z;
  const bool picked = sizeSource(z);
  supParams_->setTitle(picked ? u8("Параметры выбранных поддержек") : u8("Параметры профиля"));
  supParams_->setVisible(picked);  // a size is edited in its window (the list of sizes); the panel edits the picked ones
  sizeBusy_ = true;
  for (const SizeField& f : sizeFields(z))
    for (const auto& [key, box] : sizeBoxes_)
      if (key == f.key) box->setValue(*f.value);
  sizeBusy_ = false;
}

void MainWindow::sizeEdited() {
  if (sizePending_.empty()) return;
  const std::vector<std::pair<std::string, double>> pending = std::move(sizePending_);
  sizePending_.clear();
  auto edit = [&](rs::SupportSize& z) {  // only what was edited
    for (const SizeField& f : sizeFields(z))
      for (const auto& [key, value] : pending)
        if (key == f.key) *f.value = value;
  };
  if (!view_->selectedSupports().empty()) {  // the picked supports are built again; the catalog stays as it is
    applySizeEdit(edit);
    return;
  }
  const std::string id = supSize_->currentData().toString().toStdString();
  for (rs::SupportSize& z : supportCat_.sizes) {
    if (z.id != id) continue;
    edit(z);
    QSettings st = appSettings();
    storeSizeOverrides(st, z, supportCatDefault_);
  }
  // the supports of this size that already stand follow at once, nothing has to be picked
  std::vector<std::pair<int, int>> same;
  for (int m = 0; m < scene_.count(); ++m) {
    const std::vector<rs::Support> list = scene_.supportsWorld(m);
    for (size_t k = 0; k < list.size(); ++k)
      if (!list[k].brace && list[k].size.id == id) same.push_back({m, static_cast<int>(k)});
  }
  if (!same.empty()) {
    applySizeEdit(edit, same);
    return;
  }
  statusBar()->showMessage(u8("Параметры размера сохранены: новые поддержки строятся с ними"), 4000);
}

bool MainWindow::buildManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface,
                                    rs::Support& out, bool quiet) {
  if (i < 0 || i >= scene_.count()) return false;
  QVector3D n = normal;
  if (n.z() > 0.2f) {
    if (!anySurface) {
      if (!quiet) statusBar()->showMessage(u8("Поддержку ставят на поверхность, обращённую вниз или вбок (Alt — на любую)"), 4000);
      return false;
    }
    n = QVector3D(n.x(), n.y(), -0.1f).normalized();  // a surface that looks up: the tip touches it from the side
  }
  const rs::AutoSupportPreset* base = supportCat_.preset(supPreset_->currentData().toString().toStdString());
  const rs::SupportSize* size = supportCat_.size(supSize_->currentData().toString().toStdString());
  rs::SupportSize copy;
  const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
  if (anySurface && (mods & Qt::ShiftModifier) && sizeSource(copy)) {  // Alt+Shift: a copy of the picked support
    size = &copy;
  } else if (thin) {  // Ctrl: the thinnest of the sizes
    size = nullptr;
    for (const rs::SupportSize& z : supportCat_.sizes)
      if (!size || z.columnD < size->columnD || (z.columnD == size->columnD && z.contactD < size->contactD)) size = &z;
  }
  if (!base || !size) return false;
  const rs::Vec3 p{point.x(), point.y(), point.z()}, pn{n.x(), n.y(), n.z()};
  if (makeSupport(i, p, pn, *size, rs::SupportKind::Manual, out, quiet || anySurface)) return true;
  if (!anySurface) return false;
  // Alt: any point takes a support. Where no column finds its way round the model, it goes straight down under
  // the tip and stands on whatever is there (the model, another support or the plate).
  rs::Support s;
  s.kind = rs::SupportKind::Manual;
  s.size = *size;
  s.base = p;
  out = supportTarget(i, true, {}, true)->straighten(rs::moveSupportTip(s, p, pn));
  return true;
}

std::vector<MainWindow::MirrorTip> MainWindow::mirrorTips(int i, const rs::Vec3& p, double apart, bool anySurface) {
  constexpr double kReach = 2;  // mm: how far from the exact image the surface may be
  const std::vector<rs::Vec3> images = scene_.mirrorImages(i, p, supMirror_[0]->isChecked(), supMirror_[1]->isChecked());
  std::vector<MirrorTip> out;
  std::vector<rs::Vec3> taken{p};
  for (size_t k = 0; k < images.size(); ++k) {
    MirrorTip t{k, {}, {}};
    if (!supportTarget(i, true, {}, true)->nearest(images[k], kReach, anySurface ? 1.0 : 0.2, t.p, t.n)) continue;
    if (std::any_of(taken.begin(), taken.end(), [&](const rs::Vec3& q) { return rs::length(q - t.p) < apart; })) continue;
    taken.push_back(t.p);
    out.push_back(t);
  }
  return out;
}

std::vector<rs::Support> MainWindow::mirrorSupports(int i, const rs::Vec3& point, bool thin, bool anySurface) {
  constexpr double kApart = 0.5;  // mm: nearer to the middle of the model the two would be one
  std::vector<rs::Support> out;
  for (const MirrorTip& t : mirrorTips(i, point, kApart, anySurface)) {
    rs::Support s;
    if (buildManualSupport(i, QVector3D(t.p.x, t.p.y, t.p.z), QVector3D(t.n.x, t.n.y, t.n.z), thin, anySurface, s, true))
      out.push_back(s);
  }
  return out;
}

std::vector<rs::Support> MainWindow::mirrorFooted(int i, const rs::Support& s) {
  if (s.brace || s.joined) return {};  // they end on another support, which may have no image
  const std::vector<rs::Vec3> feet = scene_.mirrorImages(i, s.base, supMirror_[0]->isChecked(), supMirror_[1]->isChecked());
  std::vector<rs::Support> out;
  for (const MirrorTip& t : mirrorTips(i, s.tip, s.size.columnD, true)) {
    rs::Support o = s;
    o.base = {feet[t.image].x, feet[t.image].y, 0};
    out.push_back(rs::moveSupportTip(o, t.p, t.n));
  }
  return out;
}

// The grey ghost of the support under the cursor. Made on every move: Qt merges the moves that come while one is
// worked out, so a slow model only makes it come less often, and it always ends where the cursor stopped.
void MainWindow::ghostSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface) {
  const profile::Scope ghostNote("ghost");
  if (i < 0 || i >= scene_.count()) return;
  // a model the cursor has just come onto: its lookup grid is still being made. Waiting for it here froze the mouse
  // (a frame and more on every new model), so the ghost comes when it is ready, if the cursor is still there.
  supportTarget(i, true, {}, false);
  if (supTarget_.builder.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    constexpr int kGhostRetryMs = 4;
    view_->setSupportPreview({});
    QTimer::singleShot(kGhostRetryMs, this, [this, i, point, normal, thin, anySurface] {
      if (view_->ghostAt(i, point)) ghostSupport(i, point, normal, thin, anySurface);
    });
    return;
  }
  rs::Support s;
  if (!buildManualSupport(i, point, normal, thin, anySurface, s, true)) {
    view_->setSupportPreview({});
    return;
  }
  std::vector<rs::Support> all = mirrorSupports(i, s.tip, thin, anySurface);
  all.push_back(s);
  view_->setSupportPreview(rs::supportMesh(all, rs::kSupportViewSegments), true);
}

void MainWindow::addManualSupport(int i, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface) {
  // Alt (Ctrl+Alt: a thin one): two clicks, the tip and then where it stands
  const bool pair = anySurface && !(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
  if (pair && rowModel_ != i) {  // the first one: the tip, the support waits for the second click
    rs::Support s;
    if (!buildManualSupport(i, point, normal, thin, true, s, false)) return;
    rowModel_ = i;
    view_->setSupportPending(true);
    rowOnSupport_ = false;
    rowFrom_ = point;
    rowPending_[thin] = s;
    if (!buildManualSupport(i, point, normal, !thin, true, rowPending_[!thin], true)) rowPending_[!thin] = s;
    rowThin_ = thin;
    std::vector<rs::Support> all = mirrorSupports(i, s.tip, thin, true);
    all.push_back(s);
    view_->setSupportPreview(rs::supportMesh(all, rs::kSupportViewSegments), true);
    statusBar()->showMessage(u8("Alt: второй клик по столу ставит основание, по поддержке сливает с ней, по модели "
                                "ставит ряд (в ту же точку — одну поддержку)"),
                             8000);
    return;
  }
  if (pair) {  // the second one on the same model: a row from the first to here (the same point: that one support)
    const QVector3D d = point - rowFrom_;
    rowThin_ = thin;  // Ctrl as held at the second click
    scene_.beginBatch();
    int put = 0;
    const auto add = [&](const rs::Support& r) {
      scene_.addSupport(i, r);
      ++put;
      for (const rs::Support& o : mirrorSupports(i, r.tip, thin, true)) {
        scene_.addSupport(i, o);
        ++put;
      }
    };
    add(rowPending_[thin]);
    if (d.length() >= 0.5f) {
      const int n = std::max(1, static_cast<int>(std::lround(d.length() / supRowStep_->value())));
      for (int k = 1; k < n; ++k) {
        const QVector3D p = rowFrom_ + d * (static_cast<float>(k) / n);
        rs::Vec3 hit, hn;
        rs::Support r;
        if (!rs::nearestSurface(scene_.at(i).world(), {p.x(), p.y(), p.z()}, 8.0, 1.0, hit, hn)) continue;
        if (!buildManualSupport(i, QVector3D(hit.x, hit.y, hit.z), QVector3D(hn.x, hn.y, hn.z), rowThin_, true, r, true)) continue;
        add(r);
      }
      rs::Support last;
      if (buildManualSupport(i, point, normal, rowThin_, true, last, true)) add(last);
    }
    scene_.endBatch();
    endRow();
    view_->setSupportPreview({});
    statusBar()->showMessage(put > 1 ? u8("Поставлено поддержек: %1").arg(put) : u8("Поддержка поставлена"), 4000);
    return;
  }
  rs::Support s;
  if (!buildManualSupport(i, point, normal, thin, anySurface, s, false)) return;
  const std::vector<rs::Support> others = mirrorSupports(i, s.tip, thin, anySurface);
  scene_.beginBatch();
  scene_.addSupport(i, s);
  for (const rs::Support& o : others) scene_.addSupport(i, o);
  scene_.endBatch();
  endRow();
  if (supMirror_[0]->isChecked() || supMirror_[1]->isChecked()) {
    statusBar()->showMessage(others.empty() ? u8("Поставлена одна поддержка: зеркальной негде встать")
                                            : u8("Поставлено поддержек: %1").arg(others.size() + 1),
                             4000);
    return;
  }
  statusBar()->showMessage(s.onModel ? u8("Поддержка поставлена на модель")
                                     : thin ? u8("Тонкая поддержка поставлена (%1 мм)").arg(s.tip.z, 0, 'f', 1)
                                            : u8("Поддержка поставлена (%1 мм)").arg(s.tip.z, 0, 'f', 1),
                           3000);
}

bool MainWindow::waitForSupports(int timeoutMs) {
  QElapsedTimer t;
  t.start();
  // a quick action pipeline hands over from one job to the next on the event loop: it is waited for as a whole
  while ((supportJob_ || meshJob_ || boolJob_ || quickRunning_) && t.elapsed() < timeoutMs) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    QThread::msleep(5);
  }
  return !supportJob_ && !meshJob_ && !boolJob_ && !quickRunning_;
}

