// Hands a finished slice file to the resident slm_chitu_send tray app, which owns everything about
// the ScaleX farm: printer picker, per-printer exposure patching, composition, upload. The bridge
// only opens its picker window for the file (nothing is sent to a printer from here).
//
// Protocol (see slm_chitu_send, chitu_send/ipc.py): one JSON line {"file": "<abs path>"} to the
// per-user local socket, one JSON line back: {"ok": true} or {"ok": false, "error": "..."}.
// If the tray app is not running it is started through its own autostart.vbs and the request retried.
#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QString>
#include <QTimer>

class ScaleXBridge : public QObject {
  Q_OBJECT
 public:
  struct Options {
    QString pipeName = QStringLiteral("slm_chitu_send.open.v1");
    QString installDir;          // folder with slm_chitu_send_autostart.vbs; empty = saved setting
    QString host;                // ScaleX LAN Manager address handed to slm_chitu_send; empty = saved setting
    int port = 0;                // 0 = saved setting; with no address at all slm_chitu_send keeps its own
    bool launchIfDown = true;
    int totalTimeoutMs = 25000;  // covers a cold start of the Python app
  };

  // What the settings dialog edits (QSettings "scalex/*").
  struct Settings {
    QString host;                // empty = do not override slm_chitu_send's own address
    int port = 0;
    QString installDir = QStringLiteral("C:/slm_chitu_send");
  };

  explicit ScaleXBridge(const Options& opt, QObject* parent = nullptr);
  ~ScaleXBridge() override;

  static Settings loadSettings();
  static void saveSettings(const Settings& s);
  // Empty string = fine, otherwise the reason (same rules as slm_chitu_send applies on its side).
  static QString validateAddress(const QString& host, int port);
  static QString defaultInstallDir() { return loadSettings().installDir; }

  void sendFile(const QString& absolutePath);
  bool busy() const { return busy_; }

 signals:
  void progress(const QString& text);
  void finished(bool ok, const QString& message);

 private:
  void attempt();
  void retryLater(const QString& why);
  void finish(bool ok, const QString& message);
  void onReadyRead();
  bool launchApp();

  Options opt_;
  QString path_;
  QLocalSocket* sock_ = nullptr;
  QByteArray reply_;
  QTimer deadline_;
  bool busy_ = false;
  bool launched_ = false;
  bool answered_ = false;
};
