// "Нарезка" mode: print profile, layer preview, export to a .goo file.
#pragma once

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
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
  // Where the next job saves; without it the job asks first.
  void setOutputPath(const QString& p) {
    outPath_ = p;
    stale_ = true;
  }
  bool running() const { return running_; }
  // Used by the command-line smoke test to run a job without user interaction.
  void startSlice();
  // Used by the quick-actions pipeline.
  void cancelRunning() { cancelSlice(); }
  // Slices every plate with models into "<path without extension>_N<ext>", one after another.
  void sliceAllPlatesTo(const QString& path);
  bool slicingAll() const { return allActive_; }
  void sendNow() { sendToScaleX(); }
  // The scene or the profile changed outside this page: the saved file (if any) is out of date.
  void markStale() {
    stale_ = true;
    updateButtons();
  }
  QString outputPathNow() const { return outputFile(); }

 signals:
  void finished(bool ok, const QString& message);
  void profileChanged();
  // Live progress of a slicing job (also shown in the main window's status bar); elapsed in seconds.
  void progressChanged(int done, int total, double elapsed);
  void busyChanged(bool busy);

 protected:
  // Up / Down step the previewed layer by one, PageUp / PageDown by ten.
  void keyPressEvent(QKeyEvent* e) override;

 private slots:
  void renderLayer(int layerOneBased);
  void cancelSlice();
  void onDone(bool ok, double secs, int layers, double grams, const QStringList& warnings, const QString& err);

 private:
  void buildUi();
  QString outputFile() const;
  bool chooseOutput();  // the save dialog; false when cancelled
  bool canSend() const;
  // The send button: slices and saves first when there is no up-to-date file yet, then hands the file over.
  void sendToScaleX();
  void doSend();  // hands an existing slice file to slm_chitu_send
  QString autoOutputPath() const;
  void updateButtons();
  void writeSidecar(const QString& slicePath) const;
  void pullProfile();
  void updateNumbers();
  void fillProfileBox();
  void fillPlateBox();
  void sliceAllPlates();
  void nextPlateJob();

  Scene* scene_;
  AppState* state_;

  QDoubleSpinBox *layerH_, *exposure_, *bottomExposure_, *lift1_, *lift1Speed_, *lift2_, *lift2Speed_;
  QSpinBox *bottomLayers_, *transition_;
  QComboBox* aa_;
  LayerView* view_;
  QSlider* slider_;
  QLabel *layerInfo_, *areaInfo_, *timeCard_, *resinCard_, *volumeCard_, *layersCard_, *warn_, *warnCap_, *progressLabel_;
  QLabel *modelsCap_, *models_;  // names and number of the models being sliced
  QScrollArea* modelsBox_;
  QString outPath_;  // the slice file of the last or the next job
  QProgressBar* progress_;
  QPushButton *goBtn_, *cancelBtn_, *sendBtn_, *allBtn_;
  QComboBox *profileBox_, *plateBox_;
  std::vector<int> allQueue_;  // plates still to slice by "slice all plates"
  QString allBase_;            // their file name without the "_N" and extension
  QStringList allDone_;        // one line per plate sliced so far
  int allOk_ = 0;
  bool allActive_ = false;     // "slice all plates" is running
  QElapsedTimer sliceTimer_;
  bool pendingSend_ = false;  // send the slice as soon as the running job has saved it
  bool stale_ = true;         // the scene or the profile changed since the file was written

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
