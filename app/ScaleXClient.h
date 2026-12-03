// HTTP client of ScaleX LAN Manager (the endpoints slm_chitu_send uses, reverse-engineered from ScaleX's app.js):
//   GET  /api/printers                          the farm, with status, free memory and recommended exposure
//   GET  /api/warehouse                         warehouse components (X-Warehouse-Context: orders for the second one)
//   PUT  /api/warehouse/ctb-mappings            the composition of a file name (replaces what ScaleX has)
//   POST /api/printers/{id}/files               upload as is; X-Start-Print / X-Test-Print headers
//   POST /api/ctb/params                        stores the file once on the server (draftId) for patching
//   POST /api/ctb/patch-and-upload              upload with the printer's recommended exposure patched in
//   GET  /api/uploads/{uploadId}                progress of the transfer from ScaleX to the printer
//   POST /api/printers/{id}/stored-files/start  start an uploaded file once the operator marks the printer prepared
// Bulk / from-draft endpoints are deliberately not used: ScaleX marks them experimental and one once started a print
// nobody asked for (see slm_chitu_send's notes). Everything is asynchronous, no threads.
#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <functional>
#include <memory>

#include "ScaleXCore.h"

class ScaleXClient : public QObject {
  Q_OBJECT
 public:
  explicit ScaleXClient(const sx::Address& address, QObject* parent = nullptr);
  const sx::Address& address() const { return address_; }
  QNetworkAccessManager* network() { return &nam_; }
  QNetworkRequest request(const QString& path, int timeoutMs = 15000) const;

  using ListCallback = std::function<void(const QVector<QJsonObject>& items, const QString& error)>;
  using DoneCallback = std::function<void(const QString& error)>;
  void fetchPrinters(ListCallback cb);
  // Device access (see sx::accessState). The server knows the device by the cookie it sets on enrolment: the
  // client keeps ScaleX's cookies in deviceFile(), one for the whole computer (every user, settings file and copy
  // of the program is the same device), and sends them with every request; "scalex/cookies" is the older place.
  static QString deviceFile();
  using ObjectCallback = std::function<void(const QJsonObject& obj, const QString& error)>;
  void fetchAccess(ObjectCallback cb);
  void requestAccess(const QString& deviceName, DoneCallback cb);
  // Components of both warehouses, each tagged with "warehouseContext"; the orders warehouse is best effort.
  void fetchComponents(ListCallback cb);
  // quantities: component id -> copies. Never call it with nothing to save: it would wipe a composition an
  // operator assigned by hand in ScaleX.
  void saveComposition(const QString& fileName, const QVector<std::pair<QString, int>>& quantities,
                       const QString& context, DoneCallback cb);

  // Reply text for messages: HTTP status and the start of the body, or the network error.
  static QString describe(QNetworkReply* r, const QByteArray& body);

 private:
  void getList(const QString& path, const QByteArray& context, const QString& key, ListCallback cb);
  void saveCookies();
  static void writeDeviceFile(const QStringList& cookies);

  sx::Address address_;
  QNetworkAccessManager nam_;
};

// One file to one printer. Several of them run side by side (ScaleX queues the transfers to the printers itself).
class ScaleXUpload : public QObject {
  Q_OBJECT
 public:
  struct Job {
    QString file;           // on disk
    QString name;           // as ScaleX will call it
    QJsonObject printer;    // entry of /api/printers, as last seen
    bool applyRec = false;  // patch the printer's recommended exposure in (CTB only)
    bool startPrint = false;
    bool testPrint = false;  // ScaleX's "test print, not counted in the warehouse"
  };
  // Shared by the uploads of one send: the file goes to the server once for every printer that needs a patch.
  struct Draft {
    QString id;
    bool pending = false;
    QVector<std::function<void(const QString& id, const QString& error)>> waiters;
  };

  ScaleXUpload(ScaleXClient* client, const Job& job, std::shared_ptr<Draft> draft, QObject* parent = nullptr);
  void start();
  bool isFinished() const { return finished_; }
  const Job& job() const { return job_; }

 signals:
  // phase: "sending", "done", "queued_prepared" (uploaded, the start waits for the operator), "error";
  // percent: 0..100 or -1 when unknown; message: the stage or the reason of the error.
  void progress(const QString& phase, double percent, const QString& message);

 private:
  void withDraft(std::function<void(const QString& id, const QString& error)> cb);
  void postFile();
  void postPatched(const QString& draftId);
  void onUploadAccepted(QNetworkReply* r);
  void poll();
  void registerDeferredStart();
  void fail(const QString& message);
  void succeed(const QString& phase, const QString& message);

  ScaleXClient* client_;
  Job job_;
  std::shared_ptr<Draft> draft_;
  bool deferredStart_ = false;  // a start was asked for but the printer is not marked prepared
  QString uploadId_, uploadedPath_;
  QTimer pollTimer_;
  int pollFailures_ = 0;
  qint64 pollUntil_ = 0;
  bool finished_ = false;
};
