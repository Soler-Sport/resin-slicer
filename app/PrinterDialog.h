// "Параметры принтера и печати": one window for the printer (shared by all its print profiles), the resin, the
// print parameters of the selected print profile, the container details and the ScaleX address. The printers
// and the print profiles are picked and managed at the top.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTcpSocket>
#include <vector>

#include "AppState.h"
#include "ScaleXCore.h"

// "Add printer": on the left the printers already added (click one to switch to it), on the right the supported
// printers read from the catalog files as cards under their manufacturers, with a search field. "Next" adds the picked
// printer to the user's list and makes it the active one; the "+" card makes a custom printer from a picked one.
#include <QSet>

class AddPrinterDialog : public QDialog {
  Q_OBJECT
 public:
  AddPrinterDialog(AppState& state, QWidget* parent = nullptr);
  const std::string& chosenId() const { return chosen_; }
  void pick(const QString& id);                    // as after a click on that printer on the right
  bool createdCustom() const { return created_; }  // a new custom printer was made: its parameters need editing

 private:
  void buildCards();
  void refreshAll();
  void showVendor(const QString& vendor, bool open);
  std::string pickedId() const;  // the catalog printer selected on the right, or the card selected on the left
  void updateNext();

  AppState& state_;
  QLineEdit* search_;
  QListWidget* cards_;
  QListWidget* all_;
  QPushButton* next_;
  QSet<QString> open_;  // manufacturers whose printers are shown; a search shows all it finds
  std::string chosen_;
  bool created_ = false;
};

// The ScaleX LAN Manager address with its connection check (the check never blocks the window): the
// "Отправка (ScaleX)" tab and the setup wizard.
class ScaleXAddressBox : public QWidget {
 public:
  explicit ScaleXAddressBox(QWidget* parent = nullptr);
  bool save();  // stores a valid address; a wrong one is reported in a message box and nothing is stored

 private:
  void test();
  QLineEdit* host_;
  QSpinBox* port_;
  QLabel* result_;
  QPointer<QTcpSocket> probe_;
};

class PrinterDialog : public QDialog {
  Q_OBJECT
 public:
  // `startTab`: 0 printer, 1 resin, 2 print (default), 3 advanced, 4 ScaleX.
  PrinterDialog(AppState& state, QWidget* parent = nullptr, int startTab = 2);

 private slots:
  void apply();
  void updatePixelSize();

 private:
  struct PrintRow {
    const char* label;
    double rs::PrintProfile::*normal;
    double rs::PrintProfile::*bottom;
    double lo, hi, step;
    int decimals;
    QDoubleSpinBox* nw = nullptr;
    QDoubleSpinBox* bw = nullptr;
    QLabel* lw = nullptr;
  };

  QWidget* buildPrinterTab();
  QWidget* buildResinTab();
  QWidget* buildPrintTab();
  QWidget* buildAdvancedTab();
  QWidget* buildSendTab();
  void push();  // state -> widgets
  void pull();  // widgets -> state (printer, resin, active print profile)
  void fillPrinterCombo();
  void fillProfileCombo();
  void switchPrinter(const std::string& id);
  void addPrinter();
  void removePrinter();
  void profileAdd();
  void profileRename();
  void profileDelete();
  void profileReset();
  void profileImport();
  void profileExport(bool all);

  AppState& state_;
  bool loading_ = false;
  QComboBox *printerBox_, *profileBox_;

  // printer
  QLabel* formatInfo_;
  QLineEdit *name_;
  QSpinBox *xres_, *yres_;
  QDoubleSpinBox *sizeX_, *sizeY_, *sizeZ_;
  QCheckBox *mirrorX_, *mirrorY_, *flipX_, *flipY_;
  // the projector type (Normal / LCD_mirror / DLP_normal, or the flips set by hand) and the CTB value it writes
  QComboBox* projector_;
  uint32_t projectorType_ = 1;
  void syncProjector();
  // the usable part of the plate
  QCheckBox* areaOn_;
  QDoubleSpinBox *areaLeft_, *areaRight_, *areaBack_, *areaFront_;
  QWidget* areaBox_;
  QLabel* pixelInfo_;
  QComboBox* film_;              // NFEP or ACF
  QDoubleSpinBox* filmLimit_;    // kgf the film is trusted with
  // resin
  QLineEdit *resinName_, *resinType_;
  QDoubleSpinBox *density_, *price_;
  // print
  QDoubleSpinBox* layerH_;
  QSpinBox *bottomLayers_, *transition_, *pwm_, *bottomPwm_;
  QCheckBox* transitionExclusive_;
  // how the printer waits between layers: rest times (0) or the light-off delay (1); only its fields are shown
  QComboBox* waitMode_;
  void syncWaitMode();
  QComboBox* aa_;
  class GrayScaleBar* grayBar_;  // the gray scale range, shown while Gray Scale is chosen
  std::vector<PrintRow> rows_;
  // advanced
  QComboBox* format_;
  QLineEdit *machineType_, *vendor_, *protocol_;
  QDoubleSpinBox *originX_, *originY_, *layerOverhead_;
  QCheckBox* ignoreMotion_;
  QSpinBox *partitions_, *bits_, *previewW_, *previewH_;
  QDoubleSpinBox *restAfterRetract_, *restAfterRetract2_, *restBeforeLift_;
  QSpinBox* aaLevel_;
  QWidget* ctbGroup_;
  ScaleXAddressBox* scalex_;
};
