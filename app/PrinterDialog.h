// Printer selection from the catalog plus manual edits of the printer and resin parameters
// (design board "Параметры принтера и печати").
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>

#include "AppState.h"
#include "ScaleXBridge.h"

class PrinterDialog : public QDialog {
  Q_OBJECT
 public:
  PrinterDialog(AppState& state, QWidget* parent = nullptr);

 private slots:
  void apply();
  void updatePixelSize();
  void catalogChanged(int index);
  void testScaleX();
  void browseInstallDir();

 private:
  void fillFields(const rs::PrinterProfile& p);

  AppState& state_;
  std::string selectedId_;
  QComboBox* catalog_;
  QLabel* formatInfo_;
  QLineEdit *name_, *resinName_;
  QSpinBox *xres_, *yres_, *partitions_, *bits_;
  QDoubleSpinBox *sizeX_, *sizeY_, *sizeZ_, *density_, *price_;
  QCheckBox *mirrorX_, *mirrorY_, *flipX_, *flipY_;
  QLabel* pixelInfo_;
  // "Отправка (ScaleX)" tab
  QLineEdit *scaleHost_, *installDir_;
  QSpinBox* scalePort_;
  QLabel* scaleResult_;
};
