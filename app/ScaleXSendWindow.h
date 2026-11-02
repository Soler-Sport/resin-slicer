// "Отправить в ScaleX": the window that picks printers of the ScaleX farm and uploads a slice to them, the native
// counterpart of slm_chitu_send's picker (same filters, cards, recommended exposure, composition and retries).
// It talks to ScaleX LAN Manager directly over HTTP (ScaleXClient); nothing else has to run.
#pragma once

#include <QCheckBox>
#include <QFrame>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <memory>

#include "ScaleXClient.h"

class QComboBox;

// One printer of the farm: kept for the window's whole life and refreshed in place, so a selection survives the
// periodic refresh and the filters only hide and show cards.
class ScaleXPrinterCard : public QFrame {
  Q_OBJECT
 public:
  ScaleXPrinterCard(const QJsonObject& printer, qint64 fileSize, bool patchable, QWidget* parent = nullptr);
  void apply(const QJsonObject& printer);
  const QJsonObject& printer() const { return printer_; }
  QString id() const { return sx::printerId(printer_); }
  bool selectable() const { return box_->isEnabled(); }
  bool isChecked() const { return box_->isChecked(); }
  void setChecked(bool on) { box_->setChecked(on); }
  bool applyRecommendations() const { return recRow_->isVisibleTo(this) && rec_->isChecked(); }
  bool showsProgress() const { return progressRow_->isVisibleTo(this); }
  bool matches(bool onlineOnly, bool hideBusy, bool machineOnly, const QString& machine) const;
  // A send to this printer starts: the card is locked and shows its own progress.
  void lockForSend();
  void setProgress(const QString& phase, double percent, const QString& message);

 signals:
  void toggled();
  void retryRequested(const QString& id);

 protected:
  void mousePressEvent(QMouseEvent* e) override;

 private:
  static void restyle(QWidget* w, const char* prop, const QVariant& v);

  QJsonObject printer_;
  qint64 fileSize_;
  bool patchable_;  // recommended exposure can only be patched into a CTB file
  QCheckBox *box_, *rec_;
  QLabel *name_, *meta_, *fit_, *state_, *recText_, *progressText_;
  QWidget *recRow_, *progressRow_;
  QProgressBar* bar_;
  QPushButton* retry_;
};

class ScaleXSendWindow : public QWidget {
  Q_OBJECT
 public:
  struct Input {
    QString file;        // the slice on disk
    QString name;        // file name offered to ScaleX
    QStringList models;  // original file names of the models on the plate (warehouse composition)
    QString machine;     // printer the file was sliced for ("ELEGOO Saturn 4 Ultra 16K")
  };
  explicit ScaleXSendWindow(const Input& in, QWidget* parent = nullptr);
  // An upload is still running (closing the window then only hides it until the uploads end).
  bool sending() const { return active_ > 0; }
  // For scripted checks: ticks the first `n` visible printers (nothing is sent).
  void selectFirst(int n);
  // For scripted checks: ticks the printers with these IPs (comma separated) and presses "Загрузить" (upload
  // only, never a start); false when the list has none of them.
  bool uploadTo(const QString& ips);

 signals:
  // Every upload of this window has ended.
  void allDone();

 protected:
  void closeEvent(QCloseEvent* e) override;

 private:
  void buildUi();
  void fetchPrinters();
  void onPrinters(const QVector<QJsonObject>& printers, const QString& error);
  void onComponents(const QVector<QJsonObject>& components, const QString& error);
  void render();
  void updateCount();
  void send(bool startPrint);
  void startUpload(ScaleXPrinterCard* card);
  void saveComposition(const QString& fileName);
  QString uploadName();

  Input in_;
  qint64 fileSize_ = -1;
  ScaleXClient* client_;
  std::shared_ptr<ScaleXUpload::Draft> draft_;
  QString draftName_;  // the name the draft was stored under; a new name needs a new draft
  QHash<QString, ScaleXPrinterCard*> cards_;
  struct Params {
    QString name;
    bool start = false, test = false;
  };
  QHash<QString, Params> params_;  // the settings each card was last sent with, for its retry
  QStringList compositionSaved_;   // names whose composition was saved from this window (it replaces, once is enough)
  sx::Composition composition_;
  QHash<QString, QComboBox*> choices_;  // ambiguous model name -> the article the operator picks
  int active_ = 0;
  bool loaded_ = false, fetching_ = false, closing_ = false;

  QLabel *loading_, *machine_, *compText_, *count_;
  QWidget *form_, *choicesBox_, *listHost_;
  QVBoxLayout *choicesLay_, *list_;
  QLineEdit* name_;
  QCheckBox *test_, *onlineOnly_, *hideBusy_, *machineOnly_;
  QPushButton *sendBtn_, *startBtn_, *closeBtn_;
  QTimer refresh_;
};
