// "Нарезка" mode: print profile, layer preview, export to a .goo file.
#pragma once

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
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
#include "Scene.h"
#include "rs/islands.h"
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
  void sendNow() { sendToManager(); }
  void showManager();  // the send button for the print manager chosen in the settings
  // The scene or the profile changed outside this page: the saved file (if any) is out of date.
  void markStale() {
    stale_ = true;
    dropIslands();
    updateButtons();
  }
  QString outputPathNow() const { return outputFile(); }
  // Slices into a temporary folder when the scene or the profile changed since the last slice and nothing runs.
  void sliceIfStale() {
    if (stale_ && !running_ && !allActive_ && layerCount_ > 0) sliceWithoutSaving();
  }
  // The film load of the last slice, or null when there is none or the scene changed since.
  const rs::SliceReport* filmLoad() const { return running_ || stale_ || load_.peakLayer < 0 ? nullptr : &load_; }
  // The main window's estimate from the contours (kgf < 0: none), shown until a slice gives the exact load.
  void setLoadEstimate(double kgf, int layer) {
    estKgf_ = kgf;
    estLayer_ = layer;
    showLoad();
  }

 signals:
  void finished(bool ok, const QString& message);
  void profileChanged();
  // Live progress of a slicing job (also shown in the main window's status bar); elapsed in seconds.
  void progressChanged(int done, int total, double elapsed);
  void busyChanged(bool busy);
  void openInManager(const QString& file, const QString& name, const QStringList& models);  // through the site of the own print manager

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
  // The send button: the last sliced file when it is up to date, otherwise a new slice into the temporary folder
  // (never next to the models or into the last save folder), then the window of the print manager for it.
  void sendToManager();
  void keepHandedFile();
  void sendToChitu();
  void sliceWithoutSaving();
  void openSendWindow();
  // Runs a slicing job to `out`; `forSending` jobs go to the temporary folder and leave the save settings alone.
  void runJob(const QString& out, bool forSending);
  // A temporary send folder goes away once no send window uses it and it no longer holds the current slice.
  void releaseTempFolder(const QString& dir);
  QString autoOutputPath() const;
  void updateButtons();
  void showLoad();  // the film load label: exact from the slice, else the estimate
  void writeSidecar(const QString& slicePath) const;
  void pullProfile();
  void updateNumbers();
  void fillProfileBox();
  void fillPlateBox();
  void sliceAllPlates();
  void nextPlateJob();
  // The island search over the plate as it will be exposed: started and stopped by its button, in the background.
  void findIslands();
  void stopIslands();
  // The plate or the profile changed: the islands found are no longer those of the file (`stale`: say so).
  void dropIslands(bool stale = true);
  void islandsDone(int run, std::vector<rs::LayerIsland> found, bool cancelled);
  void showIslands();  // the summary and the list of the last search

  Scene* scene_;
  AppState* state_;

  QDoubleSpinBox *layerH_, *exposure_, *bottomExposure_, *lift1_, *lift1Speed_, *lift2_, *lift2Speed_;
  QSpinBox *bottomLayers_, *transition_, *footFade_;
  class GrayScaleBar* grayBar_;  // the gray scale range, of 255
  QSpinBox *pwm_, *bottomPwm_;          // light power of the normal and the bottom layers, 1..255
  QDoubleSpinBox *contourOffset_, *footShrink_;
  QComboBox* aa_;
  LayerView* view_;
  QSlider* slider_;
  QLabel *layerInfo_, *areaInfo_, *timeCard_, *resinCard_, *volumeCard_, *layersCard_, *warn_, *warnCap_, *progressLabel_;
  QLabel *modelsCap_, *models_;  // names and number of the models being sliced
  QScrollArea* modelsBox_;
  QString outPath_;  // the slice file of the last or the next job
  QProgressBar* progress_;
  QPushButton *goBtn_, *cancelBtn_, *sendBtn_, *allBtn_;
  QPushButton* previewBtn_;  // slice without saving: in the place of the stop button while no job runs
  QComboBox *profileBox_, *plateBox_;
  std::vector<int> allQueue_;  // plates still to slice by "slice all plates"
  QString allBase_;            // their file name without the "_N" and extension
  QStringList allDone_;        // one line per plate sliced so far
  int allOk_ = 0;
  bool allActive_ = false;     // "slice all plates" is running
  QElapsedTimer sliceTimer_;
  bool pendingSend_ = false;  // send the slice as soon as the running job has saved it
  bool stale_ = true;         // the scene or the profile changed since the file was written
  rs::SliceReport load_;      // the report of the last finished job: its film load
  QLabel* loadInfo_ = nullptr;
  double estKgf_ = -1;  // setLoadEstimate
  int estLayer_ = -1;
  class FilmLoadChart* loadChart_ = nullptr;

  rs::Mesh mesh_, cuts_;
  bool meshDirty_ = true;     // the scene changed since mesh_ and the slicers were made
  double builtLayerH_ = -1;   // the layer height they were made for
  std::unique_ptr<rs::MeshSlicer> slicer_, cutSlicer_;
  int layerCount_ = 0;
  bool updating_ = false;

  QStringList sliceModels_;  // original file names of the models in the job being sliced (composition sidecar)
  QString jobOut_;           // file of the running job
  bool jobForSending_ = false;
  QString lastFile_;          // file of the last finished job; `stale_` tells whether it still matches the scene
  QStringList lastModels_;    // its models, for the warehouse composition
  QString lastMachine_;       // the printer it was sliced for
  QString tempFolder_;        // the temporary folder of the last slice made for sending
  QHash<QString, int> tempUsers_;  // temporary folder -> open send windows using it
  class ChituLink* chitu_ = nullptr;
  QString handedFolder_;  // the temporary folder of the file ChituManager or the site of the manager may still ask for

  bool running_ = false;
  std::thread worker_;
  std::unique_ptr<rs::JobControl> ctl_;

  QPushButton* islandsBtn_ = nullptr;
  QLabel* islandsInfo_ = nullptr;
  QListWidget* islandsList_ = nullptr;
  std::vector<rs::LayerIsland> islands_;  // of the last search, by layer
  bool islandsSearched_ = false;
  int pickedIsland_ = -1;  // the one picked in the list
  std::thread islandWorker_;
  std::unique_ptr<rs::IslandControl> islandCtl_;
  int islandRun_ = 0;  // what a search stopped or overtaken still posts carries an older number and is dropped
};
