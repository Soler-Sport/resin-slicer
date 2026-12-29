// "Quick actions" (ChituAction in the reference): a one-key pipeline that takes the selected models through
// repair, scale, orientation, platform fill, layout, hollowing, supports, braces, a raft, model and project export and
// slicing, in an order the user chooses, with named profiles stored in a JSON file.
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
  QString name = lang::tr("common.standard");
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
  // send through the print manager (its window opens) after the slice is saved
  bool openManager = false;
  // repair: the basic one (holes, faces, repeated triangles, extra shells)
  bool repair = false;
  // hollowing with this wall (mm) and detail (2 rough, 3 usual, 5 high), as in the hollowing panel
  bool hollow = false;
  double hollowWall = 2, hollowDetail = 3;
  // the lattice inside: its kind (as rs::InfillKind: 0 none, 1 posts with braces, 2 cubic, 3 posts only) and its
  // density (as rs::InfillPreset: 0 light, 1 medium, 2 strong); none by default, as older profiles had none
  int hollowInfill = 0, hollowInfillPreset = 1;
  // automatic supports, braces and a raft: with the settings of the supports tab
  bool supports = false, braces = false, raft = false;
  // save the scene as a project (.rsproj)
  bool saveProject = false;
  bool projectAsk = false;
  QString projectDir;

  // The steps in their natural order: repair first, the editing of the models, then what is added under them, then
  // what is written out.
  static QStringList allSteps() {
    return {"repair", "scale", "orient", "fill", "layout", "hollow", "supports", "braces", "raft", "export", "project", "save"};
  }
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
  QDoubleSpinBox *scalePercent_, *scaleSize_, *rotX_, *rotY_, *rotZ_, *fillGap_, *fillMargin_, *hollowWall_;
  QComboBox *hollowDetail_, *hollowInfill_, *hollowInfillPreset_;
  QCheckBox *exportAsk_, *saveAsk_, *managerOn_, *projectAsk_;
  QLineEdit *exportDir_, *saveDir_, *projectDir_;
};
