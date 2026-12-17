// Hands a slice file to ChituManager, CHITUBOX's printer manager, the way CHITUBOX Pro itself does (from a recorded
// exchange with ChituManager 1.3.3). ChituManager listens on a TCP port of this computer and publishes its number as
// text in the shared memory "ServerPort". The slicer connects and says "Init" once, then "LoadWindow" for every file:
// ChituManager opens its window, and when the user sends from it asks with "SaveFile" to put the file at a path of its
// own. The messages are JSON objects one after another, with no framing. Nothing here blocks the window.
#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <functional>

class ChituLink : public QObject {
 public:
  struct Job {
    QString file;     // on disk, kept there until the next send(): ChituManager asks for it later
    QString name;     // shown by ChituManager, without extension
    QString machine;  // as CHITUBOX names it
    int xres = 0, yres = 0;
  };
  explicit ChituLink(QObject* parent = nullptr, const QString& portKey = QStringLiteral("ServerPort"));
  void send(const Job& job);  // starts ChituManager when it does not run
  static QString program();   // the installed ChituManager.exe, empty without one
  // Where CHITUBOX Pro itself gets ChituManager: the answer of kInfoUrl holds the address of the current installer.
  static constexpr const char* kInfoUrl =
      "https://sac.chitubox.com/PCVersionUpdate/getInfo.do6?softwareType=17947&platform=1&majorVersion=0.0.1"
      "&silentVersion=0.0.0&login=0&customerMail=0";
  static QUrl installerUrl(const QByteArray& answer);  // empty unless it is an https address of chitubox.com

  std::function<void(const QString& text)> status;
  std::function<void(const QString& reason)> failed;

 private:
  void tick();
  int readPort() const;
  void hello();
  void showWindow(bool first);
  void received();
  void saveTo(const QString& target);
  void saved(const QString& target, bool ok);
  void write(QJsonObject message);
  QJsonObject printerInfo() const;

  QString portKey_;
  Job job_;
  QTcpSocket socket_;
  QByteArray buffer_;
  QTimer timer_;  // runs while there is no connection yet
  QElapsedTimer since_;
  bool started_ = false;  // ChituManager was started for this file
  bool refused_ = false;  // the published port did not answer
};
