#include "ScaleXClient.h"
#include "Lang.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include "Settings.h"

namespace {

QString u8(const char* s) { return lang::tr(s); }

constexpr int kUploadTimeoutMs = 30 * 60 * 1000;  // a 900 MB plate over a slow link
constexpr int kPollIntervalMs = 2000;
constexpr int kPollFailuresAllowed = 5;

QString pathPart(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

// Opens the slice for a request body; the caller hands it to the reply, which closes it when done.
QFile* openBody(const QString& path) {
  auto* f = new QFile(path);
  if (!f->open(QIODevice::ReadOnly)) {
    delete f;
    return nullptr;
  }
  return f;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- client

ScaleXClient::ScaleXClient(const sx::Address& address, QObject* parent) : QObject(parent), address_(address) {
  // each cookie keeps the domain it was stored with, so one saved for another server address is never sent here
  QStringList saved;
  if (QFile f(deviceFile()); f.open(QIODevice::ReadOnly | QIODevice::Text))
    saved = QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
  const bool fromSettings = saved.isEmpty();  // kept there before the file: moved into it
  if (fromSettings) saved = appSettings().value("scalex/cookies").toStringList();
  for (const QString& raw : saved)
    for (const QNetworkCookie& c : QNetworkCookie::parseCookies(raw.toUtf8())) nam_.cookieJar()->insertCookie(c);
  if (fromSettings && !saved.isEmpty()) writeDeviceFile(saved);
}

QString ScaleXClient::deviceFile() {
#ifdef _WIN32
  return QDir(qEnvironmentVariable("ProgramData", "C:/ProgramData")).filePath("ResinSlicer/scalex_device.txt");
#else
  // the .deb/.rpm/Arch packages make this folder writable for every user (packaging/linux/nfpm.yaml); an AppImage
  // has no installer, so it keeps the file per user
  const QString shared = "/var/lib/resin-slicer";
  if (QFileInfo(shared).isWritable()) return shared + "/scalex_device.txt";
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath("ResinSlicer/scalex_device.txt");
#endif
}

void ScaleXClient::writeDeviceFile(const QStringList& cookies) {
  QDir().mkpath(QFileInfo(deviceFile()).path());
  QSaveFile f(deviceFile());
  if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
    f.write(cookies.join('\n').toUtf8());
    f.commit();
  }
}

void ScaleXClient::saveCookies() {
  QStringList raw;
  for (const QNetworkCookie& c : nam_.cookieJar()->cookiesForUrl(QUrl(address_.base())))
    raw << QString::fromUtf8(c.toRawForm(QNetworkCookie::Full));
  if (raw.isEmpty()) return;
  appSettings().setValue("scalex/cookies", raw);
  writeDeviceFile(raw);
}

void ScaleXClient::fetchAccess(ObjectCallback cb) {
  QNetworkReply* r = nam_.get(request("/api/access/me"));
  connect(r, &QNetworkReply::finished, this, [this, r, cb] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return cb({}, describe(r, body));
    if (!doc.isObject()) return cb({}, u8("неожиданный ответ сервера"));
    saveCookies();
    cb(doc.object(), {});
  });
}

void ScaleXClient::requestAccess(const QString& deviceName, DoneCallback cb) {
  QNetworkRequest req = request("/api/access/enroll");
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  QNetworkReply* r = nam_.post(req, QJsonDocument(QJsonObject{{"name", deviceName}}).toJson(QJsonDocument::Compact));
  connect(r, &QNetworkReply::finished, this, [this, r, cb] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    if (r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() / 100 != 2) return cb(describe(r, body));
    saveCookies();
    cb({});
  });
}

QNetworkRequest ScaleXClient::request(const QString& path, int timeoutMs) const {
  QNetworkRequest r(QUrl(address_.base() + path));
  r.setTransferTimeout(timeoutMs);
  return r;
}

QString ScaleXClient::describe(QNetworkReply* r, const QByteArray& body) {
  const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (code == 0) return r->errorString();
  QString text = QString::fromUtf8(body.left(300)).simplified();
  const QJsonObject o = QJsonDocument::fromJson(body).object();
  for (const char* k : {"detail", "error", "message"})
    if (o.value(k).isString()) {
      text = o.value(k).toString();
      break;
    }
  return text.isEmpty() ? QString("HTTP %1").arg(code) : QString("HTTP %1: %2").arg(code).arg(text);
}

void ScaleXClient::getList(const QString& path, const QByteArray& context, const QString& key, ListCallback cb) {
  QNetworkRequest req = request(path);
  if (!context.isEmpty()) req.setRawHeader("X-Warehouse-Context", context);
  QNetworkReply* r = nam_.get(req);
  connect(r, &QNetworkReply::finished, this, [r, key, cb] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (code != 200) {
      cb({}, describe(r, body));
      return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (key.isEmpty() ? !doc.isArray() : !doc.object().value(key).isArray()) {
      cb({}, u8("неожиданный ответ сервера"));
      return;
    }
    const QJsonArray arr = key.isEmpty() ? doc.array() : doc.object().value(key).toArray();
    QVector<QJsonObject> items;
    items.reserve(arr.size());
    for (const QJsonValue& v : arr)
      if (v.isObject()) items.append(v.toObject());
    cb(items, {});
  });
}

void ScaleXClient::fetchPrinters(ListCallback cb) { getList("/api/printers", {}, {}, std::move(cb)); }

void ScaleXClient::fetchComponents(ListCallback cb) {
  struct Pending {
    QVector<QJsonObject> main, orders;
    QString error;
    int left = 2;
  };
  auto st = std::make_shared<Pending>();
  auto tag = [](QVector<QJsonObject> items, const char* ctx) {
    for (QJsonObject& c : items) c["warehouseContext"] = QString::fromLatin1(ctx);
    return items;
  };
  auto done = [st, cb] {
    if (--st->left > 0) return;
    if (!st->error.isEmpty()) cb({}, st->error);
    else cb(st->main + st->orders, {});
  };
  getList("/api/warehouse", {}, "components", [st, tag, done](const QVector<QJsonObject>& items, const QString& err) {
    if (err.isEmpty()) st->main = tag(items, "warehouse");
    else st->error = err;  // the main warehouse is required
    done();
  });
  getList("/api/warehouse", "orders", "components", [st, tag, done](const QVector<QJsonObject>& items, const QString& err) {
    if (err.isEmpty()) st->orders = tag(items, "orders");  // best effort: the plate is still matched against the main one
    done();
  });
}

void ScaleXClient::saveComposition(const QString& fileName, const QVector<std::pair<QString, int>>& quantities,
                                   const QString& context, DoneCallback cb) {
  QJsonArray q;
  for (const auto& [id, n] : quantities) q.append(QJsonObject{{"component_id", id}, {"quantity", n}});
  QNetworkRequest req = request("/api/warehouse/ctb-mappings");
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  if (context != "warehouse") req.setRawHeader("X-Warehouse-Context", context.toUtf8());
  QNetworkReply* r = nam_.put(
      req, QJsonDocument(QJsonObject{{"file_name", fileName}, {"component_quantities", q}}).toJson(QJsonDocument::Compact));
  connect(r, &QNetworkReply::finished, this, [r, cb] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    cb(code >= 200 && code < 300 ? QString() : describe(r, body));
  });
}

// ---------------------------------------------------------------------------------------------------- upload

ScaleXUpload::ScaleXUpload(ScaleXClient* client, const Job& job, std::shared_ptr<Draft> draft, QObject* parent)
    : QObject(parent), client_(client), job_(job), draft_(std::move(draft)) {
  pollTimer_.setSingleShot(true);
  connect(&pollTimer_, &QTimer::timeout, this, &ScaleXUpload::poll);
}

void ScaleXUpload::start() {
  emit progress("sending", -1, u8("В очереди"));
  // A courtesy check against the free space ScaleX reported: an upload that cannot fit fails at once with the
  // reason instead of after the transfer. The server's own answer is still the final word.
  const sx::MemoryFit fit = sx::memoryFit(job_.printer, QFileInfo(job_.file).size());
  if (fit.known && !fit.fits) {
    fail(fit.text);
    return;
  }
  // A start on a printer the operator has not marked prepared is never sent blind: the file is uploaded without
  // starting and the start is registered with ScaleX's "queue until prepared" instead.
  deferredStart_ = job_.startPrint && !job_.printer.value("operatorPrepared").toBool(false);

  // Patching rewrites a CTB header on the server; any other format goes as is.
  const bool patchable = job_.file.endsWith(".ctb", Qt::CaseInsensitive);
  if (!(job_.applyRec && patchable && !sx::recommendationPatch(job_.printer).isEmpty())) {
    postFile();
    return;
  }
  emit progress("sending", -1, u8("Передача на сервер для подстановки экспозиции"));
  QPointer<ScaleXUpload> self(this);
  withDraft([self](const QString& id, const QString& err) {
    if (!self) return;
    if (!err.isEmpty()) self->fail(u8("Сервер не принял файл: ") + err);
    else self->postPatched(id);
  });
}

void ScaleXUpload::withDraft(std::function<void(const QString&, const QString&)> cb) {
  if (!draft_->id.isEmpty()) {
    cb(draft_->id, {});
    return;
  }
  draft_->waiters.append(std::move(cb));
  if (draft_->pending) return;
  draft_->pending = true;
  auto draft = draft_;
  auto answer = [draft](const QString& id, const QString& err) {
    draft->pending = false;
    draft->id = id;
    const auto waiters = std::move(draft->waiters);
    draft->waiters.clear();
    for (const auto& w : waiters) w(id, err);
  };
  QFile* body = openBody(job_.file);
  if (!body) {
    answer({}, u8("файл не открывается"));
    return;
  }
  QNetworkRequest req = client_->request("/api/ctb/params", kUploadTimeoutMs);
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
  req.setRawHeader("X-File-Name", QUrl::toPercentEncoding(job_.name));
  QNetworkReply* r = client_->network()->post(req, body);
  body->setParent(r);
  // the draft belongs to the whole send, not to this upload: the reply is watched in the client's context
  connect(r, &QNetworkReply::finished, client_, [r, answer] {
    r->deleteLater();
    const QByteArray data = r->readAll();
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString id = QJsonDocument::fromJson(data).object().value("draftId").toString();
    if (code == 200 && !id.isEmpty()) answer(id, {});
    else answer({}, ScaleXClient::describe(r, data));
  });
}

void ScaleXUpload::postFile() {
  QFile* body = openBody(job_.file);
  if (!body) {
    fail(u8("Файл не открывается: ") + job_.file);
    return;
  }
  const QString id = sx::printerId(job_.printer);
  QNetworkRequest req = client_->request("/api/printers/" + pathPart(id) + "/files", kUploadTimeoutMs);
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
  req.setHeader(QNetworkRequest::ContentLengthHeader, body->size());
  req.setRawHeader("X-File-Name", QUrl::toPercentEncoding(job_.name));
  req.setRawHeader("X-Start-Print", job_.startPrint && !deferredStart_ ? "true" : "false");
  if (job_.testPrint) req.setRawHeader("X-Test-Print", "true");
  QNetworkReply* r = client_->network()->post(req, body);
  body->setParent(r);
  connect(r, &QNetworkReply::uploadProgress, this, [this](qint64 sent, qint64 total) {
    if (total > 0 && !finished_) emit progress("sending", 100.0 * sent / total, u8("Передача на сервер"));
  });
  connect(r, &QNetworkReply::finished, this, [this, r] { onUploadAccepted(r); });
}

void ScaleXUpload::postPatched(const QString& draftId) {
  QJsonObject payload{{"printerId", sx::printerId(job_.printer)},
                      {"draftId", draftId},
                      {"patch", sx::recommendationPatch(job_.printer)},
                      {"autoStart", job_.startPrint && !deferredStart_}};
  if (job_.testPrint) payload["testPrint"] = true;
  QNetworkRequest req = client_->request("/api/ctb/patch-and-upload", kUploadTimeoutMs);
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  emit progress("sending", -1, u8("Сервер готовит копию с экспозицией принтера"));
  QNetworkReply* r = client_->network()->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(r, &QNetworkReply::finished, this, [this, r] { onUploadAccepted(r); });
}

void ScaleXUpload::onUploadAccepted(QNetworkReply* r) {
  r->deleteLater();
  const QByteArray body = r->readAll();
  const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (code < 200 || code >= 300) {
    // 409: ScaleX found the printer busy with something else at the moment of the transfer
    fail(code == 409 ? u8("Принтер сейчас занят другой задачей") : ScaleXClient::describe(r, body));
    return;
  }
  const QJsonObject o = QJsonDocument::fromJson(body).object();
  uploadId_ = o.value("uploadId").toString();
  uploadedPath_ = o.value("lastUploadedPath").toString();
  if (!uploadId_.isEmpty()) {
    emit progress("sending", -1, u8("Передача на принтер"));
    pollUntil_ = QDateTime::currentMSecsSinceEpoch() + kUploadTimeoutMs;
    pollTimer_.start(kPollIntervalMs);
  } else if (deferredStart_) {
    registerDeferredStart();
  } else {
    succeed("done", u8("Готово"));
  }
}

void ScaleXUpload::poll() {
  if (QDateTime::currentMSecsSinceEpoch() > pollUntil_) {
    fail(u8("Тайм-аут ожидания статуса"));
    return;
  }
  QNetworkReply* r = client_->network()->get(client_->request("/api/uploads/" + pathPart(uploadId_)));
  connect(r, &QNetworkReply::finished, this, [this, r] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (code != 200 || !doc.isObject()) {
      if (++pollFailures_ > kPollFailuresAllowed) fail(u8("Не удалось получить статус: ") + ScaleXClient::describe(r, body));
      else pollTimer_.start(kPollIntervalMs);
      return;
    }
    pollFailures_ = 0;
    const QJsonObject s = doc.object();
    // the patched upload's first answer has no path; the status gets it once the transfer moves
    if (!s.value("lastUploadedPath").toString().isEmpty()) uploadedPath_ = s.value("lastUploadedPath").toString();
    const QString state = s.value("state").toString();
    const bool error = state == "failed" || state == "error" || state == "cancelled";
    const bool terminal = s.value("done").toBool() || state == "completed" || error;
    const double percent = s.value("percent").isDouble() ? s.value("percent").toDouble() : -1;
    const QString stage = s.value("stage").toString().isEmpty() ? state : s.value("stage").toString();
    if (error) {
      const QString why = s.value("error").toString();
      fail(why.isEmpty() ? u8("ScaleX: ") + (stage.isEmpty() ? u8("ошибка передачи") : stage) : why);
    } else if (terminal) {
      if (deferredStart_) registerDeferredStart();
      else succeed("done", u8("Готово"));
    } else {
      emit progress("sending", percent, stage.isEmpty() ? u8("Передача на принтер") : u8("Передача на принтер · ") + stage);
      pollTimer_.start(kPollIntervalMs);
    }
  });
}

void ScaleXUpload::registerDeferredStart() {
  if (uploadedPath_.isEmpty()) {
    fail(u8("Загружено, но ScaleX не сообщил путь файла: старт не назначен"));
    return;
  }
  QNetworkRequest req =
      client_->request("/api/printers/" + pathPart(sx::printerId(job_.printer)) + "/stored-files/start", 30000);
  req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  QNetworkReply* r = client_->network()->post(
      req, QJsonDocument(QJsonObject{{"path", uploadedPath_}, {"queueIfNotPrepared", true}}).toJson(QJsonDocument::Compact));
  connect(r, &QNetworkReply::finished, this, [this, r] {
    r->deleteLater();
    const QByteArray body = r->readAll();
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (code >= 200 && code < 300) succeed("queued_prepared", u8("Загружено — старт назначен, ждём подтверждения подготовки"));
    else fail(u8("Загружено, но старт не назначен: ") + ScaleXClient::describe(r, body));
  });
}

void ScaleXUpload::fail(const QString& message) {
  if (finished_) return;
  finished_ = true;
  pollTimer_.stop();
  emit progress("error", 100, message);
}

void ScaleXUpload::succeed(const QString& phase, const QString& message) {
  if (finished_) return;
  finished_ = true;
  emit progress(phase, 100, message);
}
