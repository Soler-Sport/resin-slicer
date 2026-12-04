// First-run setup: the printer, the ScaleX LAN Manager address and this device's access to ScaleX. Shown once
// when the program has no settings yet, and again from the menu. Each step applies when it is passed. The main
// window shows it as a card over its 3D view (--dialog setup: as a window of its own, for pictures).
// Also the "Общие настройки" window: the slice file name and folder, this PC's name in ScaleX and its access.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <vector>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QWizard>

#include "AppState.h"

class ScaleXClient;

// This PC's name in ScaleX ("scalex/deviceName", the computer's name by default), the "request access" button and
// the access state, asked again every few seconds between start() and stop().
class ScaleXAccessBox : public QWidget {
 public:
  explicit ScaleXAccessBox(QWidget* parent = nullptr);
  void start();     // with the saved ScaleX address
  void stop() { poll_.stop(); }
  void saveName();  // the name for the next request

 private:
  void refresh();
  void ask();
  void show(const QJsonObject& me, const QString& error);

  QLineEdit* name_;
  QPushButton* ask_;
  QLabel* state_;
  QTimer poll_;
  ScaleXClient* client_ = nullptr;
  bool seenPending_ = false;
};

class SetupWizard : public QWizard {
 public:
  enum Page { PrinterPage, AddressPage, AccessPage };
  SetupWizard(AppState& state, QWidget* parent = nullptr);
  static bool firstRun();  // nothing saved yet: no printer list in the settings

  void accept() override;

 private:
  AppState& state_;
};

class GeneralSettingsDialog : public QDialog {
 public:
  GeneralSettingsDialog(const AppState& state, QWidget* parent = nullptr);

 private:
  void apply();
  QString nameTemplate() const;  // from the ticked parts

  std::vector<QCheckBox*> parts_;
  QLabel* preview_;
  QLineEdit* dir_;
  ScaleXAccessBox* access_;
  QSpinBox* tempHours_;
  QComboBox* channel_;  // updates: release or nightly
  QCheckBox* updateOnStart_;
};
