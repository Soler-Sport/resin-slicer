// First-run setup: the printer, the print manager and, for ScaleX, this device's access to it. Shown once
// when the program has no settings yet, and again from the menu. Each step applies when it is passed. The main
// window shows it as a card over its 3D view (--dialog setup: as a window of its own, for pictures).
// Also the "Общие настройки" window: the theme, the slice file name and folder, the print manager (with the
// address and the access of ScaleX), updates.
#pragma once

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QWizard>
#include <functional>
#include <vector>

#include "AppState.h"
#include "ScaleXCore.h"

class QTcpSocket;
class ScaleXClient;

// The ScaleX LAN Manager address with its connection check (the check never blocks the window).
class ScaleXAddressBox : public QWidget {
 public:
  explicit ScaleXAddressBox(QWidget* parent = nullptr);
  sx::Address address() const;  // as in the fields
  bool save();  // stores a valid address; a wrong one is reported in a message box and nothing is stored
  std::function<void()> changed;  // an edit of the fields is finished

 private:
  void test();
  QLineEdit* host_;
  QSpinBox* port_;
  QLabel* result_;
  QPointer<QTcpSocket> probe_;
};

// The choice of what slices are sent through (sx::Manager), with the address of the own one.
class ManagerBox : public QWidget {
 public:
  explicit ManagerBox(QWidget* parent = nullptr);
  sx::Manager manager() const;
  sx::Address address() const { return address_->address(); }
  bool save();  // false: the address is wrong (reported), nothing is stored
  std::function<void()> changed;  // another choice or address

 private:
  void showChoice();
  void download();  // the ChituManager installer, by the browser
  QComboBox* choice_;
  QWidget* windowRow_;  // of the own manager: whose send window
  QComboBox* window_;
  QLabel* note_;
  QPushButton* download_;
  ScaleXAddressBox* address_;
};

// This PC's name in ScaleX ("scalex/deviceName", the computer's name by default), the "request access" button and
// the access state, asked again every few seconds between start() and stop().
class ScaleXAccessBox : public QWidget {
 public:
  explicit ScaleXAccessBox(QWidget* parent = nullptr);
  void start(const sx::Address& address);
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
  enum Page { PrinterPage, ManagerPage, AccessPage };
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
  QWidget* buildThemeBox();
  void showTheme();   // the picked theme and accent, on the whole program at once
  void loadTheme();   // from a file
  void saveTheme();   // into a file: what is shown, as a sample to edit
  void pickAccent();
  QString nameTemplate() const;  // from the ticked parts
  void showAccess();

  QButtonGroup* themes_;   // a card for each of theme::builtins(), by its index, then one for the file (hidden without one)
  QButtonGroup* accents_;  // a dot for the accent of the theme, for each of kAccents, for any other colour
  QString themeFile_, accent_;  // empty: none, the accent of the theme
  int shownTheme_ = 0;          // the card on screen: a file that does not load goes back to it
  std::vector<QCheckBox*> parts_;
  QLabel* preview_;
  QLineEdit* dir_;
  ManagerBox* manager_;
  ScaleXAccessBox* access_;
  QSpinBox* tempHours_;
  QComboBox* channel_;  // updates: release or nightly
  QCheckBox* updateOnStart_;
};
