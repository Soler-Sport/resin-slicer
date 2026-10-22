// "Отправка на принтер": printer list with live status, transfer with progress (design board "Send").
#pragma once

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <atomic>
#include <memory>
#include <thread>

#include "El3d5Client.h"

class SendDialog : public QDialog {
  Q_OBJECT
 public:
  SendDialog(const QString& file, QWidget* parent = nullptr);
  ~SendDialog() override;

 private slots:
  void addPrinter();
  void scan();
  void refresh();
  void send();
  void updateButtons();

 private:
  struct Entry {
    QString host;
    int port = 8080;
    QString label;
    PrinterStatus st;
  };
  void loadPrinters();
  void savePrinters() const;
  void rebuildList();
  void joinWorkers();

  QString file_;
  std::vector<Entry> printers_;
  QListWidget* list_;
  QLabel *fileLabel_, *banner_, *stage_;
  QCheckBox* startPrint_;
  QProgressBar* bar_;
  QPushButton *sendBtn_, *cancelBtn_, *scanBtn_;
  std::thread worker_, refresher_;
  std::atomic<bool> cancel_{false};
  std::atomic<bool> sending_{false};
};
