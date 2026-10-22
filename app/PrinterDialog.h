// Printer and resin parameters (design board "Параметры принтера и печати").
#pragma once

#include <QCheckBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>

#include "AppState.h"

class PrinterDialog : public QDialog {
  Q_OBJECT
 public:
  PrinterDialog(AppState& state, QWidget* parent = nullptr);

 private slots:
  void apply();
  void updatePixelSize();

 private:
  AppState& state_;
  QLineEdit *name_, *resinName_;
  QSpinBox *xres_, *yres_, *partitions_, *bits_;
  QDoubleSpinBox *sizeX_, *sizeY_, *sizeZ_, *density_, *price_;
  QCheckBox *mirrorX_, *mirrorY_, *flipX_, *flipY_;
  QLabel* pixelInfo_;
};
