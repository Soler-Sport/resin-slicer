// "Quick actions" (ChituAction in the reference): a one-key pipeline that takes the selected models through
// scale, orientation, layout, model export and slicing, with named profiles stored in a JSON file.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QString>
#include <vector>

struct QuickProfile {
  QString name = QString::fromUtf8("Стандартный");
  // step 2: scale
  bool scale = false;
  int scaleMode = 0;  // 0 by percent, 1 to a given size along `scaleAxis`
  double scalePercent = 100;
  int scaleAxis = 2;  // 0 X, 1 Y, 2 Z
  double scaleSize = 50;
  // step 3: orientation by fixed angles (degrees)
  bool orient = false;
  double rotX = 0, rotY = 0, rotZ = 0;
  // step 7: layout
  bool layout = true;
  // step 8: export the models as one STL
  bool exportModel = false;
  bool exportAsk = true;
  QString exportDir;
  // step 10: save the slice
  bool saveSlice = true;
  bool saveAsk = true;
  QString saveDir;
  // step 11: open the printer picker (slm_chitu_send) after the slice is saved
  bool openManager = false;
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
  QLineEdit* dirRow(QFormLayout* form, const QString& label);

  QuickSettings s_;
  bool loading_ = false;
  QComboBox* profile_;
  QCheckBox *scaleOn_, *orientOn_, *layoutOn_, *exportOn_, *exportAsk_, *saveOn_, *saveAsk_, *managerOn_;
  QComboBox *scaleMode_, *scaleAxis_;
  QDoubleSpinBox *scalePercent_, *scaleSize_, *rotX_, *rotY_, *rotZ_;
  QLineEdit *exportDir_, *saveDir_;
};
