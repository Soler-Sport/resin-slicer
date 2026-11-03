// "Quick actions" (ChituAction in the reference): a one-key pipeline that takes the selected models through
// scale, orientation, platform fill, layout, model export and slicing, in an order the user chooses, with named
// profiles stored in a JSON file.
#pragma once

#include <QCheckBox>
#include "Lang.h"
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <vector>

struct QuickProfile {
  QString name = lang::tr("Стандартный");
  // The steps in execution order (ids, see QuickProfile::allSteps); every step has its own on/off flag below.
  QStringList order = defaultOrder();
  // scale
  bool scale = false;
  int scaleMode = 0;  // 0 by percent, 1 to a given size along `scaleAxis`
  double scalePercent = 100;
  int scaleAxis = 2;  // 0 X, 1 Y, 2 Z
  double scaleSize = 50;
  // orientation by fixed angles (degrees)
  bool orient = false;
  double rotX = 0, rotY = 0, rotZ = 0;
  // fill the platform with copies of the model
  bool fill = false;
  double fillGap = 2, fillMargin = 5;
  // layout
  bool layout = true;
  // export the models as one STL (never asks for a path unless told to)
  bool exportModel = false;
  bool exportAsk = false;
  QString exportDir;
  // save the slice
  bool saveSlice = true;
  bool saveAsk = false;
  QString saveDir;
  // open the "Отправка в ScaleX" window after the slice is saved
  bool openManager = false;

  static QStringList allSteps() { return {"scale", "orient", "fill", "layout", "export", "save"}; }
  static QStringList defaultOrder() { return allSteps(); }
  static QString stepTitle(const QString& id);
  bool enabled(const QString& id) const;
  void normalizeOrder();  // drop unknown / repeated ids, append the missing ones
};

struct QuickSettings {
  std::vector<QuickProfile> profiles{QuickProfile()};
  int current = 0;

  QuickProfile& active() { return profiles[static_cast<size_t>(current)]; }
  const QuickProfile& active() const { return profiles[static_cast<size_t>(current)]; }
  static QString filePath();
  // On a read error the defaults stay in place and `err` says why.
  bool load(QString* err);
  bool save(QString* err) const;
};

class QuickActionsDialog : public QDialog {
  Q_OBJECT
 public:
  enum Result { Cancelled = 0, Saved = 1, RunRequested = 2 };

  QuickActionsDialog(QuickSettings settings, QWidget* parent = nullptr);
  const QuickSettings& settings() const { return s_; }

 private:
  void pull();  // widgets -> current profile
  void push();  // current profile -> widgets
  void fillCombo();
  void moveStep(int delta);
  QLineEdit* dirRow(QFormLayout* form, const QString& label);
  QWidget* page(const QString& id);

  QuickSettings s_;
  bool loading_ = false;
  QComboBox* profile_;
  QListWidget* steps_;
  QStackedWidget* pages_;
  QComboBox *scaleMode_, *scaleAxis_;
  QDoubleSpinBox *scalePercent_, *scaleSize_, *rotX_, *rotY_, *rotZ_, *fillGap_, *fillMargin_;
  QCheckBox *exportAsk_, *saveAsk_, *managerOn_;
  QLineEdit *exportDir_, *saveDir_;
};
