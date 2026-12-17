#include "PrinterDialog.h"
#include "Lang.h"

#include "GrayLevels.h"
#include "GrayScaleBar.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>
#include <QTcpSocket>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <map>

#include <iterator>

#include "DialogUi.h"
#include "ParamHint.h"
#include "Icons.h"

namespace {

QString u8(const char* s) { return lang::tr(s); }

QDoubleSpinBox* dspin(double lo, double hi, double step, int dec, const QString& suffix = {}) {
  auto* s = new QDoubleSpinBox;
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(dec);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  return s;
}

QSpinBox* ispin(int lo, int hi) {
  auto* s = new QSpinBox;
  s->setRange(lo, hi);
  s->setKeyboardTracking(false);
  return s;
}

QToolButton* iconButton(Ico ic, const QString& tip) {
  auto* b = new QToolButton;
  b->setObjectName("iconBtn");
  b->setIcon(makeIcon(ic, 18));
  b->setIconSize(QSize(18, 18));
  b->setFixedSize(30, 30);
  b->setToolTip(tip);
  return b;
}

// "▾  ELEGOO  ·  3": the arrow shows whether the manufacturer's printers are listed (▾) or folded away (▸).
QString headingText(const QString& vendor, int count, bool folded) {
  return QString("%1  %2   ·   %3").arg(folded ? QString::fromUtf8("▸") : QString::fromUtf8("▾"), vendor.toUpper()).arg(count);
}

constexpr int kPhoto = 84, kCardW = 138, kCardH = 160, kHeadingH = 50;  // a printer's card and a manufacturer's row
enum CardRole { IdRole = Qt::UserRole, VendorRole };  // a card has its printer's id, a heading only the manufacturer

// The photo of a printer, read from an installed CHITUBOX (its photos are not ours to ship); without one, a drawing.
QIcon printerPhoto(const rs::PrinterProfile& p) {
  static QHash<QString, QIcon> cache;
  const QString type = QString::fromStdString(p.machineType);
  if (const auto it = cache.constFind(type); it != cache.constEnd()) return *it;
  static const QHash<QString, QString> files = [] {
    QHash<QString, QString> f;
    for (const char* dir : {"/CHITUBOX Pro/machinecfg", "/CHITUBOX/machinecfg"})
      for (QDirIterator it(qEnvironmentVariable("ProgramFiles") + dir, {"*.png"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString path = it.next(), key = it.fileInfo().completeBaseName().toLower();
        if (!f.contains(key)) f.insert(key, path);
      }
    return f;
  }();
  const QPixmap photo(files.value(QString(type).replace('/', '_').toLower()));
  const qreal dpr = qApp->devicePixelRatio();
  QIcon icon = makeIcon(Ico::ResinPrinter, kPhoto);
  if (!photo.isNull()) {
    QPixmap small = photo.scaled(QSize(kPhoto, kPhoto) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    small.setDevicePixelRatio(dpr);
    icon = QIcon();
    for (QIcon::Mode m : {QIcon::Normal, QIcon::Selected}) icon.addPixmap(small, m);  // no blue tint when picked
  }
  return *cache.insert(type, icon);
}

QListWidgetItem* card(const QIcon& icon, const QString& name, const QString& id) {
  auto* it = new QListWidgetItem(icon, name);
  it->setData(IdRole, id);
  it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
  it->setSizeHint(QSize(kCardW, kCardH));
  return it;
}

// Cards in rows; a manufacturer's heading takes a whole row.
class CardList : public QListWidget {
 public:
  CardList() {
    setObjectName("bigList");
    setViewMode(QListView::IconMode);
    setIconSize(QSize(kPhoto, kPhoto));
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setWordWrap(true);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);  // the rows do not change their width when a list opens
  }
  void fitHeadings() {
    for (int i = 0; i < count(); ++i)
      if (item(i)->data(VendorRole).isValid() && !item(i)->data(IdRole).isValid())
        item(i)->setSizeHint(QSize(viewport()->width() - 1, kHeadingH));
  }

 protected:
  void resizeEvent(QResizeEvent* e) override {
    fitHeadings();
    QListWidget::resizeEvent(e);
  }
};

QWidget* scrollable(QWidget* inner) {
  auto* sa = new QScrollArea;
  sa->setWidgetResizable(true);
  sa->setFrameShape(QFrame::NoFrame);
  sa->setWidget(inner);
  return sa;
}

}  // namespace

// --------------------------------------------------------------------------- add a printer

AddPrinterDialog::AddPrinterDialog(AppState& state, QWidget* parent) : QDialog(parent), state_(state) {
  setWindowTitle(u8("printers.add"));
  resize(1240, 780);
  setMinimumSize(900, 560);
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 18, 20, 18);
  root->setSpacing(14);
  auto* body = new QHBoxLayout;
  body->setSpacing(20);
  root->addLayout(body, 1);

  // left: the printers already added; the last card makes a custom printer
  auto* left = new QVBoxLayout;
  left->setSpacing(10);
  auto* leftTitle = new QLabel(u8("printers.yours"));
  leftTitle->setObjectName("bigTitle");
  cards_ = new CardList;
  cards_->setFixedWidth(2 * kCardW + 28);  // two cards in a row, the frame and the scroll bar
  left->addWidget(leftTitle);
  left->addWidget(cards_, 1);
  body->addLayout(left);

  // right: supported printers by manufacturer
  auto* right = new QVBoxLayout;
  right->setSpacing(10);
  auto* rightTitle = new QLabel(u8("printers.supported"));
  rightTitle->setObjectName("bigTitle");
  search_ = new QLineEdit;
  search_->setObjectName("bigSearch");
  search_->setPlaceholderText(u8("printers.search"));
  search_->setClearButtonEnabled(true);
  all_ = new CardList;
  right->addWidget(rightTitle);
  right->addWidget(search_);
  right->addWidget(all_, 1);
  if (!state_.imported.entries().empty() || state_.importSkipped > 0) {
    auto* note = new QLabel(u8("printers.chituboxCount")
                                .arg(state_.imported.entries().size())
                                .arg(state_.importSkipped));
    note->setObjectName("muted");
    note->setWordWrap(true);
    right->addWidget(note);
  }
  body->addLayout(right, 1);

  auto* b = new QHBoxLayout;
  next_ = new QPushButton(u8("printers.next"));
  next_->setObjectName("primary");
  next_->setMinimumSize(150, 42);
  auto* cancel = new QPushButton(u8("common.cancel"));
  cancel->setMinimumSize(150, 42);
  b->addStretch();
  b->addWidget(next_);
  b->addWidget(cancel);
  root->addLayout(b);

  open_.insert(QString::fromStdString(state_.printer.vendor));
  buildCards();
  refreshAll();
  updateNext();

  connect(search_, &QLineEdit::textChanged, this, &AddPrinterDialog::refreshAll);
  // one pick in both lists; by the selection, not the current card: a list that gets the focus makes one current
  connect(all_, &QListWidget::itemSelectionChanged, this, [this] {
    if (!all_->selectedItems().isEmpty()) cards_->clearSelection();
    updateNext();
  });
  connect(cards_, &QListWidget::itemSelectionChanged, this, [this] {
    const auto picked = cards_->selectedItems();
    if (!picked.isEmpty() && picked.front()->data(IdRole) != "+custom") all_->clearSelection();
    updateNext();
  });
  connect(all_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
    if (it->data(IdRole).isValid()) return;  // not a heading
    const QString vendor = it->data(VendorRole).toString();
    if (!open_.remove(vendor)) open_.insert(vendor);
    showVendor(vendor, open_.contains(vendor));
  });
  connect(all_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    if (it->data(IdRole).isValid()) next_->click();
  });
  connect(cards_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
    if (it->data(Qt::UserRole).toString() != "+custom") return;
    // a custom printer starts as a copy of the picked one (or of the first catalog printer)
    std::string base = pickedId();
    if (base.empty() && !state_.catalog.entries().empty()) base = state_.catalog.entries().front().printer.id;
    const rs::CatalogEntry* e = state_.catalog.find(base);
    if (!e) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, windowTitle(), u8("printers.newName"), QLineEdit::Normal,
                                               QString::fromStdString(e->printer.name) + u8("printers.own.suffix"), &ok)
                             .trimmed();
    if (!ok || name.isEmpty()) return;
    chosen_ = state_.addPrinterFrom(base, name);
    created_ = !chosen_.empty();
    if (created_) accept();
  });
  connect(next_, &QPushButton::clicked, this, [this] {
    chosen_ = pickedId();
    if (chosen_.empty()) return;
    state_.addToMyPrinters(chosen_);
    accept();
  });
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
}

void AddPrinterDialog::buildCards() {
  cards_->clear();
  for (const QString& id : state_.myPrinters)
    if (const rs::CatalogEntry* e = state_.catalog.find(id.toStdString()))
      cards_->addItem(card(printerPhoto(e->printer), QString::fromStdString(e->printer.name), id));
  auto* plus = card(makeIcon(Ico::Plus, kPhoto), u8("printers.own.title"), "+custom");
  plus->setToolTip(u8("printers.own.create"));
  cards_->addItem(plus);
}

std::string AddPrinterDialog::pickedId() const {
  for (const QListWidget* list : {all_, cards_})
    if (const QListWidgetItem* it = list->currentItem(); it && it->isSelected())
      if (const QString id = it->data(IdRole).toString(); id != "+custom") return id.toStdString();
  return {};
}

void AddPrinterDialog::updateNext() { next_->setEnabled(!pickedId().empty()); }

void AddPrinterDialog::pick(const QString& id) {
  for (int i = 0; i < all_->count(); ++i)
    if (QListWidgetItem* it = all_->item(i); it->data(IdRole) == id) {
      const QString vendor = it->data(VendorRole).toString();
      open_.insert(vendor);
      showVendor(vendor, true);
      all_->setCurrentItem(it);
      all_->scrollToItem(it);
    }
}

void AddPrinterDialog::showVendor(const QString& vendor, bool open) {
  QListWidgetItem* heading = nullptr;
  int count = 0;
  for (int i = 0; i < all_->count(); ++i) {
    QListWidgetItem* it = all_->item(i);
    if (it->data(VendorRole).toString() != vendor) continue;
    if (!it->data(IdRole).isValid()) {
      heading = it;
      continue;
    }
    ++count;
    if (open && it->icon().isNull())  // read when first shown: a hundred photos take a while
      it->setIcon(printerPhoto(state_.catalog.find(it->data(IdRole).toString().toStdString())->printer));
    if (!open) it->setSelected(false);  // "Next" does not add a printer that is out of sight
    it->setHidden(!open);
  }
  if (heading) heading->setText(headingText(vendor, count, !open));
}

void AddPrinterDialog::refreshAll() {
  const QString filter = search_->text().trimmed();
  all_->clear();
  std::map<QString, std::vector<const rs::CatalogEntry*>> byVendor;
  for (const rs::CatalogEntry& e : state_.catalog.entries()) {
    const QString name = QString::fromStdString(e.printer.name);
    const QString vendor = e.printer.vendor.empty() ? u8("printers.others") : QString::fromStdString(e.printer.vendor);
    if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive) && !vendor.contains(filter, Qt::CaseInsensitive)) continue;
    byVendor[vendor].push_back(&e);
  }
  QFont bold = all_->font();
  bold.setBold(true);
  for (auto& [vendor, list] : byVendor) {
    auto* heading = new QListWidgetItem(all_);
    heading->setFont(bold);
    heading->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    heading->setData(VendorRole, vendor);  // a click folds or unfolds its cards
    heading->setFlags(Qt::ItemIsEnabled);  // a heading, not a choice
    std::sort(list.begin(), list.end(), [](const rs::CatalogEntry* a, const rs::CatalogEntry* b) { return a->printer.name < b->printer.name; });
    for (const rs::CatalogEntry* e : list) {
      const QString id = QString::fromStdString(e->printer.id);
      auto* it = card({}, QString::fromStdString(e->printer.name), id);
      it->setData(VendorRole, vendor);
      if (state_.imported.find(e->printer.id))
        it->setToolTip(u8("printers.chituboxUnchecked")
                           .arg(e->printer.format == rs::FileFormat::Ctb5 ? "CTB v5" : "Goo v5.1"));
      if (state_.myPrinters.contains(id)) it->setToolTip(u8("printers.alreadyListed"));
      all_->addItem(it);
    }
    showVendor(vendor, !filter.isEmpty() || open_.contains(vendor));
  }
  static_cast<CardList*>(all_)->fitHeadings();
}

// --------------------------------------------------------------------------- the main dialog

PrinterDialog::PrinterDialog(AppState& state, QWidget* parent, int startTab) : QDialog(parent), state_(state) {
  setWindowTitle(u8("printerDialog.title"));
  resize(960, 700);

  // top strip: printer and print profile in one row, the frequent profile operations as words, the rest in "⋯"
  printerBox_ = new QComboBox;
  profileBox_ = new QComboBox;
  printerBox_->setMinimumWidth(200);
  profileBox_->setMinimumWidth(160);
  auto* addF = new QPushButton(u8("printerDialog.create"));
  addF->setToolTip(u8("profile.newCopy"));
  auto* renF = new QPushButton(u8("common.rename"));
  auto* impF = new QPushButton(u8("printerDialog.import"));
  impF->setToolTip(u8("printerDialog.importFromFile"));
  auto* expF = new QPushButton(u8("printerDialog.exportMenu"));
  expF->setObjectName("menuBtn");
  auto* expMenu = new QMenu(expF);
  expMenu->addAction(u8("profile.current"), this, [this] { profileExport(false); });
  expMenu->addAction(u8("profile.all"), this, [this] { profileExport(true); });
  expF->setMenu(expMenu);
  auto* more = iconButton(Ico::Menu, u8("printerDialog.more"));
  auto* moreMenu = new QMenu(more);
  moreMenu->addAction(u8("printerDialog.deleteProfile"), this, &PrinterDialog::profileDelete);
  moreMenu->addAction(u8("printerDialog.resetProfile"), this, &PrinterDialog::profileReset);
  moreMenu->addSeparator();
  moreMenu->addAction(u8("printers.addDots"), this, &PrinterDialog::addPrinter);
  moreMenu->addAction(u8("printerDialog.removePrinter"), this, &PrinterDialog::removePrinter);
  more->setMenu(moreMenu);
  more->setPopupMode(QToolButton::InstantPopup);

  auto* strip = new QWidget;
  strip->setObjectName("dlgStrip");
  strip->setAttribute(Qt::WA_StyledBackground);
  auto* top = new QHBoxLayout(strip);
  top->setContentsMargins(16, 10, 16, 10);
  top->setSpacing(8);
  auto* printerLabel = new QLabel(u8("common.printer"));
  auto* profileLabel = new QLabel(u8("common.profile"));
  for (QLabel* l : {printerLabel, profileLabel}) l->setObjectName("muted");
  top->addWidget(printerLabel);
  top->addWidget(printerBox_);
  top->addSpacing(8);
  top->addWidget(profileLabel);
  top->addWidget(profileBox_);
  for (QWidget* b : {static_cast<QWidget*>(addF), static_cast<QWidget*>(renF), static_cast<QWidget*>(impF),
                     static_cast<QWidget*>(expF), static_cast<QWidget*>(more)})
    top->addWidget(b);
  top->addStretch();

  // sections listed on the left, the chosen one on the right (startTab: the same numbers as before)
  QWidget* body = sideNavPages({{scrollable(buildPrinterTab()), u8("common.printer")},
                                {buildResinTab(), u8("printerDialog.resin")},
                                {scrollable(buildPrintTab()), u8("printerDialog.print")},
                                {scrollable(buildAdvancedTab()), u8("printerDialog.advanced")},
                                {buildSendTab(), u8("printerDialog.send")}},
                               startTab);

  auto* cancel = new QPushButton(u8("common.cancel"));
  auto* ok = new QPushButton(u8("common.apply"));
  ok->setObjectName("primary");
  ok->setDefault(true);
  connect(ok, &QPushButton::clicked, this, &PrinterDialog::apply);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  QWidget* foot = dialogFoot({cancel, ok});

  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);
  lay->addWidget(strip);
  lay->addWidget(body, 1);
  lay->addWidget(foot);

  connect(printerBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (loading_ || i < 0) return;
    switchPrinter(printerBox_->itemData(i).toString().toStdString());
  });
  connect(profileBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (loading_ || i < 0) return;
    pull();
    state_.applyProfile(i);
    push();
  });
  connect(addF, &QPushButton::clicked, this, &PrinterDialog::profileAdd);
  connect(renF, &QPushButton::clicked, this, &PrinterDialog::profileRename);
  connect(impF, &QPushButton::clicked, this, &PrinterDialog::profileImport);
  for (auto* s : {sizeX_, sizeY_}) connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PrinterDialog::updatePixelSize);
  for (auto* s : {xres_, yres_}) connect(s, qOverload<int>(&QSpinBox::valueChanged), this, &PrinterDialog::updatePixelSize);
  connect(format_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
    ctbGroup_->setEnabled(i == 1);
    mirrorX_->setVisible(i != 1);
    mirrorY_->setVisible(i != 1);
  });
  push();
}

QWidget* PrinterDialog::buildPrinterTab() {
  name_ = new QLineEdit;
  xres_ = ispin(64, 100000);
  yres_ = ispin(64, 100000);
  sizeX_ = dspin(1, 5000, 1, 2, u8("unit.mm"));
  sizeY_ = dspin(1, 5000, 1, 2, u8("unit.mm"));
  sizeZ_ = dspin(1, 5000, 1, 2, u8("unit.mm"));
  mirrorX_ = new QCheckBox(u8("printerDialog.mirrorFlagX"));
  mirrorY_ = new QCheckBox(u8("printerDialog.mirrorFlagY"));
  flipX_ = new QCheckBox(u8("printerDialog.mirrorX"));
  flipY_ = new QCheckBox(u8("printerDialog.mirrorY"));
  projector_ = new QComboBox;
  projector_->addItem("Normal");
  projector_->addItem("LCD_mirror");
  projector_->addItem("DLP_normal");
  projector_->addItem(u8("printerDialog.customMirror"));
  projector_->setToolTip(u8("printerDialog.projector.tip"));
  // Normal / LCD_mirror / DLP_normal: the flips of the image and the projector type of the CTB header
  connect(projector_, qOverload<int>(&QComboBox::activated), this, [this](int i) {
    if (i > 2) return;
    const QSignalBlocker bx(flipX_), by(flipY_);
    const bool ctb = state_.printer.format == rs::FileFormat::Ctb5;
    flipX_->setChecked(i == 1 && !ctb);
    flipY_->setChecked(i == 1 && ctb);
    projectorType_ = static_cast<uint32_t>(i);
  });
  for (QCheckBox* c : {flipX_, flipY_}) connect(c, &QCheckBox::toggled, this, &PrinterDialog::syncProjector);

  areaOn_ = new QCheckBox(u8("printerDialog.area.title"));
  areaOn_->setToolTip(u8("printerDialog.area.tip"));
  areaLeft_ = dspin(0, 500, 0.1, 3, u8("unit.mm"));
  areaRight_ = dspin(0, 500, 0.1, 3, u8("unit.mm"));
  areaBack_ = dspin(0, 500, 0.1, 3, u8("unit.mm"));
  areaFront_ = dspin(0, 500, 0.1, 3, u8("unit.mm"));
  areaBox_ = new QWidget;
  {
    // a sketch like the reference's: the plate, the usable area in it and the four offsets a, b, c, d
    QPixmap pm(150, 100);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#8a8f98"), 1));
    p.drawRect(QRectF(0.5, 0.5, 149, 99));
    p.setPen(QPen(QColor("#c9cdd2"), 1, Qt::DashLine));
    p.setBrush(QColor(255, 255, 255, 18));
    p.drawRect(QRectF(26.5, 22.5, 97, 55));
    p.setPen(QColor("#c9cdd2"));
    QFont font = p.font();
    font.setPixelSize(11);
    p.setFont(font);
    p.drawText(QRectF(2, 40, 22, 14), Qt::AlignCenter, "a");
    p.drawText(QRectF(126, 40, 22, 14), Qt::AlignCenter, "b");
    p.drawText(QRectF(64, 4, 22, 14), Qt::AlignCenter, "c");
    p.drawText(QRectF(64, 82, 22, 14), Qt::AlignCenter, "d");
    p.end();
    auto* sketch = new QLabel;
    sketch->setPixmap(pm);
    auto* g = new QGridLayout(areaBox_);
    g->setContentsMargins(0, 4, 0, 4);
    g->addWidget(sketch, 0, 0, 2, 1);
    const struct {
      const char* label;
      QDoubleSpinBox* box;
      int row, col;
      const char* tip;
    } cells[] = {{"a", areaLeft_, 0, 1, "printerDialog.area.left"}, {"b", areaRight_, 0, 3, "printerDialog.area.right"},
                 {"c", areaBack_, 1, 1, "printerDialog.area.back"}, {"d", areaFront_, 1, 3, "printerDialog.area.front"}};
    for (const auto& c : cells) {
      auto* l = new QLabel(QString::fromLatin1(c.label));
      l->setToolTip(u8(c.tip));
      c.box->setToolTip(u8(c.tip));
      g->addWidget(l, c.row, c.col, Qt::AlignRight);
      g->addWidget(c.box, c.row, c.col + 1);
    }
  }
  connect(areaOn_, &QCheckBox::toggled, areaBox_, &QWidget::setEnabled);
  formatInfo_ = new QLabel;
  formatInfo_->setObjectName("muted");
  formatInfo_->setWordWrap(true);
  pixelInfo_ = new QLabel;
  pixelInfo_->setObjectName("infoBox");
  pixelInfo_->setWordWrap(true);
  film_ = new QComboBox;
  film_->addItem("NFEP", static_cast<int>(rs::FilmType::Nfep));
  film_->addItem("ACF", static_cast<int>(rs::FilmType::Acf));
  film_->setToolTip(u8("printerDialog.film.tip"));
  filmLimit_ = dspin(0.5, 200, 0.5, 1, u8("unit.kgf"));
  filmLimit_->setToolTip(u8("printerDialog.filmLoad.tip"));

  auto* w = new QWidget;
  FieldGrid f(w);
  f.wide(formatInfo_);
  f.add(u8("common.name"), name_);
  f.add(u8("printerDialog.projector"), projector_);
  f.add(u8("printerDialog.resolutionX"), xres_);
  f.add(u8("printerDialog.resolutionY"), yres_);
  f.add(u8("printerDialog.areaX"), sizeX_);
  f.add(u8("printerDialog.areaY"), sizeY_);
  f.add(u8("printerDialog.heightZ"), sizeZ_);
  f.add(u8("printerDialog.film"), film_);
  f.add(u8("printerDialog.filmLoad"), filmLimit_);
  f.wide(areaOn_);
  f.wide(areaBox_);
  for (QWidget* c : {mirrorX_, mirrorY_, flipX_, flipY_}) f.wide(c);
  f.wide(pixelInfo_);
  auto* factory = new QPushButton(u8("printerDialog.factoryReset"));
  connect(factory, &QPushButton::clicked, this, [this] {
    if (!state_.isBuiltIn(state_.printerId)) {
      QMessageBox::information(this, windowTitle(), u8("printerDialog.noFactory"));
      return;
    }
    if (QMessageBox::question(this, windowTitle(), u8("printerDialog.factoryResetAsk")) != QMessageBox::Yes) return;
    state_.resetPrinter(state_.printerId);
    push();
  });
  f.wide(factory);
  f.stretch();
  return w;
}

// Shows which projector type the flips (and, for CTB, the header value) amount to; "own" when they match none.
void PrinterDialog::syncProjector() {
  const bool fx = flipX_->isChecked(), fy = flipY_->isChecked();
  const bool ctb = state_.printer.format == rs::FileFormat::Ctb5;
  int i = 3;
  if (ctb ? !fx && fy && projectorType_ == 1 : fx && !fy) i = 1;
  else if (!fx && !fy && ctb && projectorType_ == 2) i = 2;
  else if (!fx && !fy && (!ctb || projectorType_ == 0)) i = 0;
  projector_->setCurrentIndex(i);
}

// Rest times (after cure, after lift, before cure) or the light-off delay: the rows of the other mode are hidden.
void PrinterDialog::syncWaitMode() {
  const bool rest = waitMode_->currentIndex() == 0;
  for (size_t i = 1; i <= 4 && i < rows_.size(); ++i) {
    const bool show = (i == 4) != rest;
    for (QWidget* w : {static_cast<QWidget*>(rows_[i].lw), static_cast<QWidget*>(rows_[i].nw), static_cast<QWidget*>(rows_[i].bw)})
      if (w) w->setVisible(show);
  }
}

QWidget* PrinterDialog::buildResinTab() {
  resinName_ = new QLineEdit;
  resinType_ = new QLineEdit;
  density_ = dspin(0.5, 3, 0.01, 2, u8("unit.gPerMl"));
  price_ = dspin(0, 100000, 1, 2, u8("unit.perLitre"));
  auto* w = new QWidget;
  FieldGrid f(w);
  f.add(u8("common.name"), resinName_);
  f.add(u8("printerDialog.type"), resinType_);
  f.add(u8("support.field.density"), density_);
  f.add(u8("printerDialog.price"), price_);
  f.stretch();
  return w;
}

QWidget* PrinterDialog::buildPrintTab() {
  auto* w = new QWidget;
  auto* v = new QVBoxLayout(w);

  layerH_ = dspin(0.005, 0.5, 0.005, 3, u8("unit.mm"));
  bottomLayers_ = ispin(0, 1000);
  transition_ = ispin(0, 1000);
  transitionExclusive_ = new QCheckBox(u8("printerDialog.transitionExclusive.tip"));
  waitMode_ = new QComboBox;
  waitMode_->addItem(u8("printerDialog.restTime"));
  waitMode_->addItem(u8("param.lightOffDelay.title"));
  connect(waitMode_, qOverload<int>(&QComboBox::currentIndexChanged), this, &PrinterDialog::syncWaitMode);
  aa_ = new QComboBox;
  graylevels::fill(aa_);

  auto* layers = new QGroupBox(u8("printerDialog.layers"));
  auto* lf = new QFormLayout(layers);
  lf->addRow(u8("param.layerH.title"), layerH_);
  lf->addRow(u8("printerDialog.bottomLayers"), bottomLayers_);
  lf->addRow(u8("printerDialog.transitionLayers"), transition_);
  lf->addRow(transitionExclusive_);
  lf->addRow(u8("param.aa.title"), aa_);
  grayBar_ = new GrayScaleBar;
  lf->addRow("Gray Scale Level", grayBar_);
  auto showGray = [this, lf] { lf->setRowVisible(grayBar_, aa_->currentData().toInt() == graylevels::kGrayScale); };
  connect(aa_, qOverload<int>(&QComboBox::currentIndexChanged), this, showGray);
  showGray();
  v->addWidget(layers);

  // by group, in the order of a layer's cycle; the group says what a row is about, so the labels stay short
  rows_ = {
      {"printerDialog.exposureTime", &rs::PrintProfile::exposure, &rs::PrintProfile::bottomExposure, 0.1, 600, 0.1, 2},
      {"printerDialog.waitAfterCure", &rs::PrintProfile::waitAfterCure, &rs::PrintProfile::bottomWaitAfterCure, 0, 600, 0.1, 2},
      {"printerDialog.waitAfterLift", &rs::PrintProfile::waitAfterLift, &rs::PrintProfile::bottomWaitAfterLift, 0, 600, 0.1, 2},
      {"printerDialog.waitBeforeCure", &rs::PrintProfile::waitBeforeCure, &rs::PrintProfile::bottomWaitBeforeCure, 0, 600, 0.1, 2},
      {"printerDialog.lightOffDelay", &rs::PrintProfile::lightOffDelay, &rs::PrintProfile::bottomLightOffDelay, 0, 600, 0.1, 2},
      {"printerDialog.height1", &rs::PrintProfile::liftHeight, &rs::PrintProfile::bottomLiftHeight, 0, 500, 0.5, 3},
      {"printerDialog.speed1", &rs::PrintProfile::liftSpeed, &rs::PrintProfile::bottomLiftSpeed, 0, 5000, 5, 2},
      {"printerDialog.height2", &rs::PrintProfile::liftHeight2, &rs::PrintProfile::bottomLiftHeight2, 0, 500, 0.5, 3},
      {"printerDialog.speed2", &rs::PrintProfile::liftSpeed2, &rs::PrintProfile::bottomLiftSpeed2, 0, 5000, 5, 2},
      {"printerDialog.speed1", &rs::PrintProfile::retractSpeed, &rs::PrintProfile::bottomRetractSpeed, 0, 5000, 5, 2},
      {"printerDialog.speed2", &rs::PrintProfile::retractSpeed2, &rs::PrintProfile::bottomRetractSpeed2, 0, 5000, 5, 2},
  };
  for (PrintRow& row : rows_) {
    row.nw = dspin(row.lo, row.hi, row.step, row.decimals);
    row.bw = dspin(row.lo, row.hi, row.step, row.decimals);
  }
  pwm_ = ispin(0, 255);
  bottomPwm_ = ispin(0, 255);
  // one box per group, each with the two columns; the label column has one width so the fields line up
  auto group = [&](const char* title, int first, int last, const char* leadLabel = nullptr, QWidget* lead = nullptr) {
    auto* box = new QGroupBox(u8(title));
    auto* g = new QGridLayout(box);
    g->setColumnMinimumWidth(0, 200);
    g->setColumnStretch(1, 1);
    g->setColumnStretch(2, 1);
    g->addWidget(new QLabel(u8("printerDialog.normalLayers")), 0, 1, Qt::AlignHCenter);
    g->addWidget(new QLabel(u8("param.bottomLayers.title")), 0, 2, Qt::AlignHCenter);
    int r = 1;
    if (lead) {  // a choice that the rows below depend on, first
      g->addWidget(new QLabel(u8(leadLabel)), r, 0);
      g->addWidget(lead, r, 1, 1, 2);
      ++r;
    }
    for (int i = first; i <= last; ++i, ++r) {
      PrintRow& row = rows_[static_cast<size_t>(i)];
      row.lw = new QLabel(u8(row.label));
      g->addWidget(row.lw, r, 0);
      g->addWidget(row.nw, r, 1);
      g->addWidget(row.bw, r, 2);
    }
    v->addWidget(box);
    return std::make_pair(g, r);
  };
  {
    auto [g, r] = group("printerDialog.exposure", 0, 0);
    auto* pwmLabel = new QLabel(u8("printerDialog.pwm"));
    paramhint::attach("pwm", {pwmLabel, pwm_, bottomPwm_});
    g->addWidget(pwmLabel, r, 0);
    g->addWidget(pwm_, r, 1);
    g->addWidget(bottomPwm_, r, 2);
  }
  group("printerDialog.pauses", 1, 4, "param.waitMode.title", waitMode_);
  group("printerDialog.lifting", 5, 8);
  group("printerDialog.lowering", 9, 10);
  // the cursor over a row shows what it does (the keys in the order of rows_)
  const char* const rowKeys[] = {"exposure",   "waitAfterCure", "waitAfterLift", "waitBeforeCure",
                                 "lightOffDelay", "liftHeight",  "liftSpeed",     "liftHeight2",
                                 "liftSpeed2", "retractSpeed",  "retractSpeed2"};
  for (size_t i = 0; i < rows_.size() && i < std::size(rowKeys); ++i)
    paramhint::attach(rowKeys[i], {rows_[i].lw, rows_[i].nw, rows_[i].bw});
  for (const auto& [key, field] : {std::pair<const char*, QWidget*>{"layerH", layerH_}, {"bottomLayers", bottomLayers_},
                                   {"transition", transition_}, {"aa", aa_}, {"grayLevel", grayBar_}})
    paramhint::attach(key, {field, lf->labelForField(field)});
  paramhint::attach("transitionExclusive", {transitionExclusive_});
  paramhint::attach("waitMode", {waitMode_});
  v->addStretch();
  return w;
}

QWidget* PrinterDialog::buildAdvancedTab() {
  format_ = new QComboBox;
  format_->addItem(QString::fromUtf8("Goo v5.1 (.goo)"));
  format_->addItem(QString::fromUtf8("CTB v5 (.ctb)"));
  machineType_ = new QLineEdit;
  vendor_ = new QLineEdit;
  protocol_ = new QLineEdit;
  originX_ = dspin(-100, 100, 0.5, 2, QString::fromUtf8(" px"));
  originY_ = dspin(-100, 100, 0.5, 2, QString::fromUtf8(" px"));
  layerOverhead_ = dspin(0, 100, 0.01, 2, u8("unit.s"));
  ignoreMotion_ = new QCheckBox(u8("printerDialog.estimate.tip"));
  partitions_ = ispin(1, 8);
  bits_ = ispin(1, 7);

  auto* w = new QWidget;
  auto* v = new QVBoxLayout(w);
  auto* file = new QGroupBox(u8("printerDialog.fileAndProtocol"));
  FieldGrid ff(file);
  ff.add(u8("printerDialog.fileFormat"), format_);
  ff.add(u8("printerDialog.machineType"), machineType_);
  ff.add(u8("printerDialog.vendor"), vendor_);
  ff.add(u8("printerDialog.protocol"), protocol_);
  ff.add(u8("printerDialog.imageSections"), partitions_);
  ff.add(u8("printerDialog.grayDepth"), bits_);
  v->addWidget(file);

  auto* geometry = new QGroupBox(u8("printerDialog.geometry"));
  FieldGrid gf(geometry);
  gf.add(u8("printerDialog.originX"), originX_);
  gf.add(u8("printerDialog.originY"), originY_);
  gf.add(u8("printerDialog.layerOverhead"), layerOverhead_);
  gf.wide(ignoreMotion_);
  v->addWidget(geometry);

  previewW_ = ispin(16, 4000);
  previewH_ = ispin(16, 4000);
  restAfterRetract_ = dspin(0, 100, 0.1, 2, u8("unit.s"));
  restAfterRetract2_ = dspin(0, 100, 0.1, 2, u8("unit.s"));
  restBeforeLift_ = dspin(0, 100, 0.1, 2, u8("unit.s"));
  aaLevel_ = ispin(1, 16);
  auto* ctb = new QGroupBox(u8("printerDialog.ctbNote"));
  ctbGroup_ = ctb;
  FieldGrid cf(ctb);
  cf.add(u8("printerDialog.previewWidth"), previewW_);
  cf.add(u8("printerDialog.previewHeight"), previewH_);
  cf.add(u8("printerDialog.waitAfterRetract1"), restAfterRetract_);
  cf.add(u8("printerDialog.waitAfterRetract2"), restAfterRetract2_);
  cf.add(u8("printerDialog.waitBeforeLift"), restBeforeLift_);
  cf.add(u8("printerDialog.fileAa"), aaLevel_);
  v->addWidget(ctb);
  v->addStretch();
  return w;
}

QWidget* PrinterDialog::buildSendTab() {
  // Sending: the ScaleX LAN Manager the "Отправить в ScaleX" window talks to.
  return scalex_ = new ScaleXAddressBox;
}

ScaleXAddressBox::ScaleXAddressBox(QWidget* parent) : QWidget(parent) {
  const sx::Address a = sx::loadAddress();
  host_ = new QLineEdit(a.host);
  port_ = ispin(1, 65535);
  port_->setValue(a.port);
  auto* testBtn = new QPushButton(u8("connection.check"));
  result_ = new QLabel;
  result_->setObjectName("muted");
  result_->setWordWrap(true);
  auto* sf = new QFormLayout(this);
  sf->addRow(u8("connection.address"), host_);
  sf->addRow(u8("connection.port"), port_);
  sf->addRow(testBtn);
  sf->addRow(result_);
  connect(testBtn, &QPushButton::clicked, this, &ScaleXAddressBox::test);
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

bool ScaleXAddressBox::save() {
  sx::Address a;
  if (!host_->text().trimmed().isEmpty()) a.host = host_->text().trimmed();  // empty: the default farm
  a.port = port_->value();
  const QString bad = sx::validateAddress(a.host, a.port);
  if (!bad.isEmpty()) {
    QMessageBox::warning(this, u8("connection.scalexAddress"), bad);
    return false;
  }
  sx::saveAddress(a);
  return true;
}

// --------------------------------------------------------------------------- state <-> widgets

void PrinterDialog::fillPrinterCombo() {
  printerBox_->clear();
  for (const QString& id : state_.myPrinters)
    if (const rs::CatalogEntry* e = state_.catalog.find(id.toStdString()))
      printerBox_->addItem(QString::fromStdString(e->printer.name), id);
  for (int i = 0; i < printerBox_->count(); ++i)
    if (printerBox_->itemData(i).toString().toStdString() == state_.printerId) printerBox_->setCurrentIndex(i);
}

void PrinterDialog::fillProfileCombo() {
  profileBox_->clear();
  for (const NamedProfile& p : state_.profiles) profileBox_->addItem(p.name);
  profileBox_->setCurrentIndex(state_.profileIndex);
}

void PrinterDialog::push() {
  loading_ = true;
  fillPrinterCombo();
  fillProfileCombo();

  const rs::PrinterProfile& p = state_.printer;
  name_->setText(QString::fromStdString(p.name));
  xres_->setValue(p.xres);
  yres_->setValue(p.yres);
  sizeX_->setValue(p.sizeX);
  sizeY_->setValue(p.sizeY);
  sizeZ_->setValue(p.sizeZ);
  mirrorX_->setChecked(p.mirrorX);
  mirrorY_->setChecked(p.mirrorY);
  {
    const QSignalBlocker bx(flipX_), by(flipY_);
    flipX_->setChecked(p.flipImageX);
    flipY_->setChecked(p.flipImageY);
  }
  projectorType_ = p.ctb.projectorType;
  areaOn_->setChecked(p.area.enabled);
  areaBox_->setEnabled(p.area.enabled);
  areaLeft_->setValue(p.area.left);
  areaRight_->setValue(p.area.right);
  areaBack_->setValue(p.area.back);
  areaFront_->setValue(p.area.front);
  const bool ctb = p.format == rs::FileFormat::Ctb5;
  formatInfo_->setText(u8("printerDialog.formatSummary")
                           .arg(ctb ? "CTB v5 (.ctb)" : "Goo v5.1 (.goo)",
                                p.protocol.empty() ? QString::fromUtf8("—") : QString::fromStdString(p.protocol)));
  mirrorX_->setVisible(!ctb);  // header flags of the Goo format: nothing to set for other formats
  mirrorY_->setVisible(!ctb);
  syncProjector();

  const rs::ResinProfile& r = state_.resin;
  resinName_->setText(QString::fromStdString(r.name));
  resinType_->setText(QString::fromStdString(r.type));
  density_->setValue(r.density);
  price_->setValue(r.pricePerLiter);

  const rs::PrintProfile& q = state_.print;
  layerH_->setValue(q.layerHeight);
  bottomLayers_->setValue(q.bottomLayers);
  transition_->setValue(q.transitionLayers);
  transitionExclusive_->setChecked(q.transitionExclusiveEnd);
  waitMode_->setCurrentIndex(q.delayIsWaitTime ? 0 : 1);
  syncWaitMode();
  graylevels::show(aa_, q);
  grayBar_->setValues(q.grayScaleMin, q.grayScaleMax);
  for (PrintRow& row : rows_) {
    row.nw->setValue(q.*row.normal);
    row.bw->setValue(q.*row.bottom);
  }
  pwm_->setValue(q.pwm);
  bottomPwm_->setValue(q.bottomPwm);

  format_->setCurrentIndex(ctb ? 1 : 0);
  machineType_->setText(QString::fromStdString(p.machineType));
  vendor_->setText(QString::fromStdString(p.vendor));
  protocol_->setText(QString::fromStdString(p.protocol));
  originX_->setValue(p.originShiftX);
  originY_->setValue(p.originShiftY);
  layerOverhead_->setValue(p.layerOverheadSec);
  ignoreMotion_->setChecked(p.estimateIgnoresMotion);
  film_->setCurrentIndex(film_->findData(static_cast<int>(p.film)));
  filmLimit_->setValue(p.filmLimitKgf);
  partitions_->setValue(p.partitions);
  bits_->setValue(p.pixelBitWidth);
  previewW_->setValue(p.ctb.previewWidth);
  previewH_->setValue(p.ctb.previewHeight);
  restAfterRetract_->setValue(p.ctb.restAfterRetract);
  restAfterRetract2_->setValue(p.ctb.restAfterRetract2);
  restBeforeLift_->setValue(p.ctb.restBeforeLift);
  aaLevel_->setValue(static_cast<int>(p.ctb.antiAliasLevel));
  ctbGroup_->setEnabled(ctb);
  updatePixelSize();
  loading_ = false;
}

void PrinterDialog::pull() {
  rs::PrinterProfile& p = state_.printer;
  p.name = name_->text().toStdString();
  p.xres = xres_->value();
  p.yres = yres_->value();
  p.sizeX = sizeX_->value();
  p.sizeY = sizeY_->value();
  p.sizeZ = sizeZ_->value();
  p.mirrorX = mirrorX_->isChecked();
  p.mirrorY = mirrorY_->isChecked();
  p.flipImageX = flipX_->isChecked();
  p.flipImageY = flipY_->isChecked();
  p.ctb.projectorType = projectorType_;
  p.area.enabled = areaOn_->isChecked();
  p.area.left = areaLeft_->value();
  p.area.right = areaRight_->value();
  p.area.back = areaBack_->value();
  p.area.front = areaFront_->value();
  p.format = format_->currentIndex() == 1 ? rs::FileFormat::Ctb5 : rs::FileFormat::Goo51;
  p.machineType = machineType_->text().toStdString();
  p.vendor = vendor_->text().toStdString();
  p.protocol = protocol_->text().toStdString();
  p.originShiftX = originX_->value();
  p.originShiftY = originY_->value();
  p.layerOverheadSec = layerOverhead_->value();
  p.estimateIgnoresMotion = ignoreMotion_->isChecked();
  p.film = static_cast<rs::FilmType>(film_->currentData().toInt());
  p.filmLimitKgf = filmLimit_->value();
  p.partitions = partitions_->value();
  p.pixelBitWidth = bits_->value();
  p.ctb.previewWidth = previewW_->value();
  p.ctb.previewHeight = previewH_->value();
  p.ctb.restAfterRetract = restAfterRetract_->value();
  p.ctb.restAfterRetract2 = restAfterRetract2_->value();
  p.ctb.restBeforeLift = restBeforeLift_->value();
  p.ctb.antiAliasLevel = static_cast<uint32_t>(aaLevel_->value());
  if (p.partitions < 1) p.partitions = 1;
  if (p.xres % p.partitions != 0) p.xres -= p.xres % p.partitions;  // the image splits into whole columns

  rs::ResinProfile& r = state_.resin;
  r.name = resinName_->text().toStdString();
  r.type = resinType_->text().toStdString();
  r.density = density_->value();
  r.pricePerLiter = price_->value();

  rs::PrintProfile& q = state_.print;
  q.layerHeight = layerH_->value();
  q.bottomLayers = bottomLayers_->value();
  q.transitionLayers = transition_->value();
  q.transitionExclusiveEnd = transitionExclusive_->isChecked();
  q.delayIsWaitTime = waitMode_->currentIndex() == 0;
  graylevels::store(aa_, q);
  q.grayScaleMin = grayBar_->from();
  q.grayScaleMax = grayBar_->to();
  for (const PrintRow& row : rows_) {
    q.*row.normal = row.nw->value();
    q.*row.bottom = row.bw->value();
  }
  q.pwm = pwm_->value();
  q.bottomPwm = bottomPwm_->value();
}

void PrinterDialog::updatePixelSize() {
  pixelInfo_->setText(u8("printerDialog.pixelSize")
                          .arg(sizeX_->value() / std::max(1, xres_->value()), 0, 'f', 4)
                          .arg(sizeY_->value() / std::max(1, yres_->value()), 0, 'f', 4));
}

// --------------------------------------------------------------------------- printers

void PrinterDialog::switchPrinter(const std::string& id) {
  if (id == state_.printerId) return;
  pull();
  state_.saveCurrentPrinter();
  state_.save();
  state_.selectPrinter(id);
  push();
}

void PrinterDialog::addPrinter() {
  AddPrinterDialog dlg(state_, this);
  if (dlg.exec() != QDialog::Accepted || dlg.chosenId().empty()) return;
  pull();
  state_.saveCurrentPrinter();
  if (dlg.chosenId() != state_.printerId) {
    state_.save();
    state_.selectPrinter(dlg.chosenId());
  }
  push();
}

void PrinterDialog::removePrinter() {
  const std::string id = state_.printerId;
  const bool custom = AppState::isCustomPrinter(id);
  const QString text = custom ? u8("printerDialog.deleteOwnAsk")
                              : u8("printerDialog.removeAsk");
  if (QMessageBox::question(this, windowTitle(), text.arg(QString::fromStdString(state_.printer.name))) != QMessageBox::Yes) return;
  if (!state_.removePrinter(id)) {
    QMessageBox::information(this, windowTitle(), u8("printerDialog.keepOnePrinter"));
    return;
  }
  state_.profiles.clear();  // do not write the removed printer's profiles back while switching
  state_.selectPrinter(state_.myPrinters.first().toStdString());
  push();
}

// --------------------------------------------------------------------------- print profiles

void PrinterDialog::profileAdd() {
  bool ok = false;
  const QString name = QInputDialog::getText(this, windowTitle(), u8("profile.name"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(state_.profileIndex)].name + u8("common.copySuffix"), &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  pull();
  state_.addProfile(name);
  push();
}

void PrinterDialog::profileRename() {
  bool ok = false;
  const QString name = QInputDialog::getText(this, windowTitle(), u8("profile.name"), QLineEdit::Normal,
                                             state_.profiles[static_cast<size_t>(state_.profileIndex)].name, &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  state_.renameProfile(state_.profileIndex, name);
  loading_ = true;
  fillProfileCombo();
  loading_ = false;
}

void PrinterDialog::profileDelete() {
  if (state_.profiles.size() < 2) {
    QMessageBox::information(this, windowTitle(), u8("printerDialog.keepOneProfile"));
    return;
  }
  if (QMessageBox::question(this, windowTitle(), u8("profile.deleteAsk").arg(state_.profiles[static_cast<size_t>(state_.profileIndex)].name)) !=
      QMessageBox::Yes)
    return;
  state_.removeProfile(state_.profileIndex);
  push();
}

void PrinterDialog::profileReset() {
  if (QMessageBox::question(this, windowTitle(), u8("printerDialog.resetProfileAsk")) !=
      QMessageBox::Yes)
    return;
  state_.resetProfile(state_.profileIndex);
  push();
}

void PrinterDialog::profileImport() {
  const QString path = QFileDialog::getOpenFileName(this, u8("profile.import.tip"), state_.lastDir, "JSON (*.json)");
  if (path.isEmpty()) return;
  pull();
  QString err;
  const int n = state_.importProfiles(path, &err);
  if (n < 0) {
    QMessageBox::warning(this, windowTitle(), err);
    return;
  }
  push();
  QMessageBox::information(this, windowTitle(), u8("profile.added").arg(n));
}

void PrinterDialog::profileExport(bool all) {
  pull();
  const QString base = all ? QString("profiles") : state_.profiles[static_cast<size_t>(state_.profileIndex)].name;
  const QString path = QFileDialog::getSaveFileName(this, u8("profile.export.tip"), QDir(state_.lastDir).filePath(base + ".json"), "JSON (*.json)");
  if (path.isEmpty()) return;
  QString err;
  if (!state_.exportProfiles(path, all ? -1 : state_.profileIndex, &err)) QMessageBox::warning(this, windowTitle(), err);
}

// --------------------------------------------------------------------------- ScaleX and apply

void PrinterDialog::apply() {
  if (!scalex_->save()) return;

  pull();
  state_.saveCurrentPrinter();  // printer edits are shared by all its print profiles and survive a restart
  state_.save();
  accept();
}
