#include "SendDialog.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QInputDialog>
#include <QNetworkInterface>
#include <QSettings>
#include <QVBoxLayout>
#include <algorithm>
#include <mutex>

namespace {

QStringList localSubnetPrefixes() {
  QStringList out;
  for (const QNetworkInterface& ni : QNetworkInterface::allInterfaces()) {
    if (!(ni.flags() & QNetworkInterface::IsUp) || (ni.flags() & QNetworkInterface::IsLoopBack)) continue;
    for (const QNetworkAddressEntry& e : ni.addressEntries()) {
      if (e.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
      const QStringList p = e.ip().toString().split('.');
      if (p.size() == 4) out << p[0] + "." + p[1] + "." + p[2] + ".";
    }
  }
  out.removeDuplicates();
  return out;
}

}  // namespace

SendDialog::SendDialog(const QString& file, QWidget* parent) : QDialog(parent), file_(file) {
  setWindowTitle(QString::fromUtf8("Отправка на принтер"));
  setMinimumSize(620, 620);

  auto* lay = new QVBoxLayout(this);
  auto* cap = new QLabel(QString::fromUtf8("ФАЙЛ"));
  cap->setObjectName("caption");
  lay->addWidget(cap);
  fileLabel_ = new QLabel(QFileInfo(file).fileName() + QString::fromUtf8("  ·  %1 МБ").arg(QFileInfo(file).size() / 1048576.0, 0, 'f', 0));
  fileLabel_->setObjectName("value");
  lay->addWidget(fileLabel_);

  auto* hdr = new QHBoxLayout;
  auto* cap2 = new QLabel(QString::fromUtf8("ПРИНТЕРЫ В СЕТИ"));
  cap2->setObjectName("caption");
  hdr->addWidget(cap2);
  hdr->addStretch();
  scanBtn_ = new QPushButton(QString::fromUtf8("Найти в сети"));
  auto* addBtn = new QPushButton(QString::fromUtf8("Добавить IP…"));
  auto* refreshBtn = new QPushButton(QString::fromUtf8("Обновить"));
  for (auto* b : {scanBtn_, addBtn, refreshBtn}) hdr->addWidget(b);
  lay->addLayout(hdr);

  list_ = new QListWidget;
  list_->setSelectionMode(QAbstractItemView::SingleSelection);
  lay->addWidget(list_, 1);

  banner_ = new QLabel;
  banner_->setObjectName("warn");
  banner_->setWordWrap(true);
  banner_->hide();
  lay->addWidget(banner_);

  startPrint_ = new QCheckBox(QString::fromUtf8("Начать печать после передачи"));
  lay->addWidget(startPrint_);

  stage_ = new QLabel;
  stage_->setObjectName("muted");
  bar_ = new QProgressBar;
  bar_->setRange(0, 100);
  bar_->setTextVisible(false);
  bar_->setFixedHeight(6);
  lay->addWidget(stage_);
  lay->addWidget(bar_);

  auto* row = new QHBoxLayout;
  row->addStretch();
  cancelBtn_ = new QPushButton(QString::fromUtf8("Закрыть"));
  sendBtn_ = new QPushButton(QString::fromUtf8("Отправить"));
  sendBtn_->setObjectName("primary");
  row->addWidget(cancelBtn_);
  row->addWidget(sendBtn_);
  lay->addLayout(row);

  connect(addBtn, &QPushButton::clicked, this, &SendDialog::addPrinter);
  connect(scanBtn_, &QPushButton::clicked, this, &SendDialog::scan);
  connect(refreshBtn, &QPushButton::clicked, this, &SendDialog::refresh);
  connect(sendBtn_, &QPushButton::clicked, this, &SendDialog::send);
  connect(cancelBtn_, &QPushButton::clicked, this, [this] {
    if (sending_) cancel_ = true;
    else accept();
  });
  connect(list_, &QListWidget::currentRowChanged, this, &SendDialog::updateButtons);
  connect(startPrint_, &QCheckBox::toggled, this, &SendDialog::updateButtons);

  loadPrinters();
  rebuildList();
  refresh();
}

SendDialog::~SendDialog() {
  cancel_ = true;
  joinWorkers();
}

void SendDialog::joinWorkers() {
  if (worker_.joinable()) worker_.join();
  if (refresher_.joinable()) refresher_.join();
}

void SendDialog::loadPrinters() {
  QSettings s("ResinSlicer", "ResinSlicer");
  for (const QString& h : s.value("network/printers").toStringList()) {
    Entry e;
    const QStringList p = h.split(':');
    e.host = p[0];
    if (p.size() > 1) e.port = p[1].toInt();
    e.label = s.value("network/label/" + h).toString();
    printers_.push_back(e);
  }
}

void SendDialog::savePrinters() const {
  QSettings s("ResinSlicer", "ResinSlicer");
  QStringList l;
  for (const Entry& e : printers_) {
    const QString key = e.port == 8080 ? e.host : QString("%1:%2").arg(e.host).arg(e.port);
    l << key;
    s.setValue("network/label/" + key, e.label);
  }
  s.setValue("network/printers", l);
}

void SendDialog::rebuildList() {
  const int keep = list_->currentRow();
  list_->blockSignals(true);
  list_->clear();
  for (const Entry& e : printers_) {
    const QString name = e.label.isEmpty() ? QString::fromUtf8("Принтер") : e.label;
    auto* it = new QListWidgetItem(QString("%1\n%2:%3 · %4").arg(name, e.host).arg(e.port).arg(El3d5Client::describe(e.st)));
    list_->addItem(it);
  }
  list_->setCurrentRow(std::min(keep, list_->count() - 1) >= 0 ? std::min(keep, list_->count() - 1) : (list_->count() ? 0 : -1));
  list_->blockSignals(false);
  updateButtons();
}

void SendDialog::updateButtons() {
  const int i = list_->currentRow();
  bool canSend = i >= 0 && i < static_cast<int>(printers_.size()) && printers_[static_cast<size_t>(i)].st.reachable && !sending_;
  banner_->hide();
  if (canSend && startPrint_->isChecked() && printers_[static_cast<size_t>(i)].st.busy()) {
    banner_->setText(QString::fromUtf8("Этот принтер сейчас печатает. Запуск новой печати оборвал бы текущую, поэтому отправка с запуском заблокирована. "
                                       "Снимите галочку, чтобы только передать файл, или выберите свободный принтер."));
    banner_->show();
    canSend = false;
  }
  sendBtn_->setEnabled(canSend);
  cancelBtn_->setText(sending_ ? QString::fromUtf8("Прервать") : QString::fromUtf8("Закрыть"));
}

void SendDialog::addPrinter() {
  bool ok = false;
  const QString ip = QInputDialog::getText(this, QString::fromUtf8("Добавить принтер"), QString::fromUtf8("IP-адрес (можно host:порт)"), QLineEdit::Normal, {}, &ok).trimmed();
  if (!ok || ip.isEmpty()) return;
  Entry e;
  const QStringList p = ip.split(':');
  e.host = p[0];
  if (p.size() > 1) e.port = p[1].toInt();
  printers_.push_back(e);
  savePrinters();
  rebuildList();
  refresh();
}

void SendDialog::refresh() {
  if (refresher_.joinable()) refresher_.join();
  std::vector<std::pair<QString, int>> targets;
  for (const Entry& e : printers_) targets.emplace_back(e.host, e.port);
  refresher_ = std::thread([this, targets] {
    for (size_t i = 0; i < targets.size(); ++i) {
      El3d5Client c(targets[i].first, targets[i].second);
      const PrinterStatus st = c.status(1500);
      const QString info = st.reachable ? c.infoSummary(1500) : QString();
      QMetaObject::invokeMethod(
          this,
          [this, i, st, info] {
            if (i >= printers_.size()) return;
            printers_[i].st = st;
            if (!info.isEmpty() && printers_[i].label.isEmpty()) printers_[i].label = info;
            rebuildList();
          },
          Qt::QueuedConnection);
    }
  });
}

void SendDialog::scan() {
  if (refresher_.joinable()) refresher_.join();
  scanBtn_->setEnabled(false);
  scanBtn_->setText(QString::fromUtf8("Поиск…"));
  const QStringList prefixes = localSubnetPrefixes();
  refresher_ = std::thread([this, prefixes] {
    std::vector<std::pair<QString, QString>> found;
    std::mutex mu;
    std::vector<std::thread> pool;
    std::atomic<int> next{1};
    for (const QString& prefix : prefixes) {
      next = 1;
      for (int t = 0; t < 24; ++t)
        pool.emplace_back([&, prefix] {
          for (int i = next++; i < 255; i = next++) {
            const QString host = prefix + QString::number(i);
            El3d5Client c(host);
            const QString info = c.infoSummary(500);
            if (!info.isEmpty()) {
              std::lock_guard<std::mutex> lk(mu);
              found.emplace_back(host, info);
            }
          }
        });
      for (auto& th : pool) th.join();
      pool.clear();
    }
    QMetaObject::invokeMethod(
        this,
        [this, found] {
          for (const auto& f : found) {
            const bool known = std::any_of(printers_.begin(), printers_.end(), [&](const Entry& e) { return e.host == f.first && e.port == 8080; });
            if (!known) {
              Entry e;
              e.host = f.first;
              e.label = f.second;
              printers_.push_back(e);
            }
          }
          savePrinters();
          scanBtn_->setEnabled(true);
          scanBtn_->setText(QString::fromUtf8("Найти в сети"));
          rebuildList();
          refresh();
        },
        Qt::QueuedConnection);
  });
}

void SendDialog::send() {
  const int i = list_->currentRow();
  if (i < 0 || sending_) return;
  const Entry e = printers_[static_cast<size_t>(i)];
  El3d5Client::Options opt;
  opt.startPrint = startPrint_->isChecked();
  cancel_ = false;
  sending_ = true;
  bar_->setValue(0);
  updateButtons();
  if (worker_.joinable()) worker_.join();
  worker_ = std::thread([this, e, opt] {
    El3d5Client c(e.host, e.port);
    QString msg;
    const bool ok = c.send(
        file_, opt,
        [this](qint64 done, qint64 total, const QString& stage) {
          QMetaObject::invokeMethod(
              this,
              [this, done, total, stage] {
                stage_->setText(stage);
                if (total > 0) bar_->setValue(static_cast<int>(100 * done / total));
              },
              Qt::QueuedConnection);
        },
        &cancel_, msg);
    QMetaObject::invokeMethod(
        this,
        [this, ok, msg] {
          sending_ = false;
          stage_->setText((ok ? QString::fromUtf8("✔ ") : QString::fromUtf8("✖ ")) + msg);
          if (ok) bar_->setValue(100);
          updateButtons();
          refresh();
        },
        Qt::QueuedConnection);
  });
}
