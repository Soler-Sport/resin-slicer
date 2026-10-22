// Network driver for printers speaking the EL3D-5 protocol (e.g. ELEGOO Jupiter 2):
// HTTP REST on port 8080 with an exclusive controller lock (/login ... /logout).
// All calls are blocking; use them from a worker thread.
#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>
#include <functional>
#include <map>

struct PrinterStatus {
  bool reachable = false;
  QString error;
  int machine = -1;  // CurrentStatus
  int print = -1;    // PrintInfo.Status
  int layer = -1, totalLayers = -1;
  int errorReason = 0;
  QString file;

  // True while a job is running or being prepared. A new print/start in that state aborts it.
  bool busy() const { return machine == 1 || (print > 0 && print != 8 && print != 9); }
};

class El3d5Client {
 public:
  struct Options {
    bool startPrint = false;
    bool abortRunningPrint = false;  // only ever set after an explicit user confirmation
  };
  using Progress = std::function<void(qint64 done, qint64 total, const QString& stage)>;

  explicit El3d5Client(const QString& host, int port = 8080);

  PrinterStatus status(int timeoutMs = 2500);
  // Short description from /info (name or serial), empty when the host does not answer like a printer.
  QString infoSummary(int timeoutMs = 2000);

  // Uploads `file` and optionally starts printing. Returns false and fills `message` on failure
  // (a failure that left the printer untouched, a cancellation, or a refusal to abort a running print).
  bool send(const QString& file, const Options& opt, const Progress& progress, std::atomic<bool>* cancel,
            QString& message);

  static QString describe(const PrinterStatus& s);

  static constexpr qint64 kChunkSize = 4 * 1024 * 1024;

 private:
  using Headers = std::map<QByteArray, QByteArray>;
  struct Reply {
    int http = 0;
    QByteArray body;
    QString error;
  };
  Reply request(const QByteArray& method, const QString& path, const Headers& headers, const QByteArray& body,
                int timeoutMs, std::atomic<bool>* cancel = nullptr);
  bool login(QString& key, QString& err, bool& heldByOther, std::atomic<bool>* cancel);
  void logout(const QString& key);
  bool postJson(const QString& path, const QString& key, const QByteArray& json, Reply& out, int timeoutMs = 15000);
  QString localAddressFor() const;

  QString host_;
  int port_;
};
