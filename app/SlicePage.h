// "Нарезка" mode: print profile, layer preview, export to a .goo file.
#pragma once

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QWidget>
#include <memory>
#include <thread>

#include "AppState.h"
#include "LayerView.h"
#include "ScaleXBridge.h"
#include "Scene.h"
#include "rs/job.h"
#include "rs/slicer.h"

class SlicePage : public QWidget {
  Q_OBJECT
 public:
  SlicePage(Scene* scene, AppState* state, QWidget* parent = nullptr);
  ~SlicePage() override;

  // Rebuilds the preview from the current scene and profile.
  void refresh();
  void setOutputPath(const QString& p) { fileEdit_->setText(p); }
  bool running() const { return running_; }
  // Used by the command-line smoke test to run a job without user interaction.
  void startSlice();
  // Used by the quick-actions pipeline.
  void cancelRunning() { cancelSlice(); }
  void sendNow() { sendToScaleX(); }
  QString outputPathNow() const { return outputFile(); }

 signals:
  void finished(bool ok, const QString& message);
  void profileChanged();

 protected:
  // Up / Down step the previewed layer by one, PageUp / PageDown by ten.
  void keyPressEvent(QKeyEvent* e) override;

 private slots:
  void renderLayer(int layerOneBased);
  void browse();
  void cancelSlice();
  void onDone(bool ok, double secs, int layers, double grams, const QStringList& warnings, const QString& err);

 private:
  void buildUi();
  QString outputFile() const;
  bool canSend() const;
  void sendToScaleX();
  void writeSidecar(const QString& slicePath) const;
  void pullProfile();
  void updateNumbers();

  Scene* scene_;
  AppState* state_;

  QDoubleSpinBox *layerH_, *exposure_, *bottomExposure_, *lift1_, *lift1Speed_, *lift2_, *lift2Speed_;
  QSpinBox *bottomLayers_, *transition_;
  QComboBox* aa_;
  LayerView* view_;
  QSlider* slider_;
  QLabel *fmtLabel_, *layerInfo_, *areaInfo_, *timeCard_, *resinCard_, *volumeCard_, *layersCard_, *warn_, *progressLabel_;
  QLineEdit* fileEdit_;
  QProgressBar* progress_;
  QPushButton *goBtn_, *cancelBtn_, *sendBtn_;

  rs::Mesh mesh_;
  std::unique_ptr<rs::MeshSlicer> slicer_;
  int layerCount_ = 0;
  bool updating_ = false;

  ScaleXBridge* bridge_ = nullptr;
  QStringList sliceModels_;  // original file names of the models in the job being sliced (composition sidecar)

  bool running_ = false;
  std::thread worker_;
  std::unique_ptr<rs::JobControl> ctl_;
};
