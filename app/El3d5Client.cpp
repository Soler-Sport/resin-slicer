#include "El3d5Client.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>
#include <QUuid>

namespace {

const char* kMachineNames[] = {"свободен", "печатает", "передача файла", "тест экспозиции", "проверка устройства"};
const char* kPrintNames[] = {"ожидание", "поиск нуля", "опускание", "экспозиция", "подъём", "пауза…", "пауза",
                             "остановка…", "остановлено", "завершено", "проверка файла"};

QJsonObject parse(const QByteArray& b) { return QJsonDocument::fromJson(b).object(); }

bool sleepCancelable(int ms, std::atomic<bool>* cancel) {
  for (int waited = 0; waited < ms; waited += 100) {
    if (cancel && *cancel) return false;
    QThread::msleep(100);
  }
  return true;
}

}  // namespace

El3d5Client::El3d5Client(const QString& host, int port) : host_(host), port_(port) {}

El3d5Client::Reply El3d5Client::request(const QByteArray& method, const QString& path, const Headers& headers,
                                        const QByteArray& body, int timeoutMs, std::atomic<bool>* cancel) {
  QNetworkAccessManager nam;
  QNetworkRequest req(QUrl(QStringLiteral("http://%1:%2%3").arg(host_).arg(port_).arg(path)));
  req.setRawHeader("Connection", "close");
  for (const auto& kv : headers) req.setRawHeader(kv.first, kv.second);
  QNetworkReply* r = method == "GET" ? nam.get(req) : nam.post(req, body);

  QEventLoop loop;
  QTimer timeout, poll;
  bool timedOut = false, cancelled = false;
  timeout.setSingleShot(true);
  QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
    timedOut = true;
    r->abort();
  });
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (cancel && *cancel) {
      cancelled = true;
      r->abort();
    }
  });
  timeout.start(timeoutMs);
  poll.start(100);
  loop.exec();

  Reply out;
  out.http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  out.body = r->readAll();
  if (out.http == 0) out.error = timedOut ? QStringLiteral("нет ответа (тайм-аут)")
                                          : (cancelled ? QStringLiteral("отменено") : r->errorString());
  r->deleteLater();
  return out;
}

bool El3d5Client::postJson(const QString& path, const QString& key, const QByteArray& json, Reply& out, int timeoutMs) {
  // The firmware expects a JSON body that is labelled as a urlencoded form.
  out = request("POST", path,
                {{"x-api-key", key.toLatin1()}, {"Content-Type", "application/x-www-form-urlencoded"}}, json, timeoutMs);
  return out.http == 200;
}

QString El3d5Client::localAddressFor() const {
  QUdpSocket s;
  s.connectToHost(host_, static_cast<quint16>(port_));
  if (s.waitForConnected(1000)) return s.localAddress().toString();
  return QStringLiteral("127.0.0.1");
}

PrinterStatus El3d5Client::status(int timeoutMs) {
  PrinterStatus st;
  const Reply r = request("GET", "/status", {}, {}, timeoutMs);
  if (r.http != 200) {
    st.error = r.error.isEmpty() ? QStringLiteral("HTTP %1").arg(r.http) : r.error;
    return st;
  }
  QJsonObject o = parse(r.body);
  if (o.contains("status") && o["status"].isObject()) o = o["status"].toObject();
  if (!o.contains("CurrentStatus")) {
    st.error = QStringLiteral("не похоже на принтер EL3D-5");
    return st;
  }
  st.reachable = true;
  st.machine = o["CurrentStatus"].toInt(-1);
  const QJsonObject info = o["PrintInfo"].toObject();
  st.print = info["Status"].toInt(-1);
  st.layer = info["CurrentLayer"].toInt(-1);
  st.totalLayers = info["TotalLayer"].toInt(-1);
  st.errorReason = info["ErrorReason"].toInt(0);
  st.file = info["Filename"].toString();
  return st;
}

QString El3d5Client::infoSummary(int timeoutMs) {
  const Reply r = request("GET", "/info", {}, {}, timeoutMs);
  if (r.http != 200) return {};
  const QJsonObject o = parse(r.body);
  if (o.isEmpty()) return {};
  for (const char* k : {"name", "hostname", "machine_name", "model", "sn", "id"})
    if (o.contains(k) && !o[k].toString().isEmpty()) return o[k].toString();
  return QStringLiteral("принтер");
}

QString El3d5Client::describe(const PrinterStatus& s) {
  if (!s.reachable) return QStringLiteral("нет связи");
  if (s.machine == 0 && (s.print <= 0 || s.print == 8 || s.print == 9)) return QStringLiteral("свободен");
  QString t;
  if (s.machine >= 0 && s.machine < 5 && s.machine != 0) t = QString::fromUtf8(kMachineNames[s.machine]);
  if (s.print >= 0 && s.print <= 10 && s.print != 0) t = QString::fromUtf8(kPrintNames[s.print]);
  if (t.isEmpty()) t = QStringLiteral("занят");
  if (s.layer > 0 && s.totalLayers > 0) t += QStringLiteral(" · слой %1 / %2").arg(s.layer).arg(s.totalLayers);
  return t;
}

bool El3d5Client::login(QString& key, QString& err, bool& heldByOther, std::atomic<bool>* cancel) {
  static const QRegularExpression keyRe("^[0-9a-fA-F]{32}$");
  const QByteArray clientIp = localAddressFor().toLatin1();
  QElapsedTimer t;
  t.start();
  int garbage = 0;
  heldByOther = false;
  for (;;) {
    if (cancel && *cancel) {
      err = QStringLiteral("отменено");
      return false;
    }
    const Reply r = request("GET", "/login", {{"X-Client-IP", clientIp}}, {}, 8000, cancel);
    const QJsonObject o = parse(r.body);
    if (o["code"].toInt() == 200 && o.contains("api_key")) {
      const QString k = o["api_key"].toString();
      if (keyRe.match(k).hasMatch()) {
        key = k;
        return true;
      }
      // After rapid login/logout cycles the firmware can return a corrupted key: wait and retry.
      if (++garbage >= 3) {
        err = QStringLiteral("принтер возвращает повреждённый ключ сессии; подождите несколько секунд и повторите");
        return false;
      }
      if (!sleepCancelable(1500, cancel)) continue;
    } else if (r.http == 0) {
      err = QStringLiteral("нет связи с принтером: ") + r.error;
      return false;
    } else {
      heldByOther = true;  // "IP already bound": another controller owns the printer
    }
    if (t.elapsed() > 45000) {
      err = heldByOther ? QStringLiteral("принтером управляет другой контроллер (слот не освободился за 45 с)")
                        : QStringLiteral("не удалось войти на принтер");
      return false;
    }
    sleepCancelable(2000, cancel);
  }
}

void El3d5Client::logout(const QString& key) {
  request("POST", "/logout", {{"x-api-key", key.toLatin1()}}, {}, 5000);
}

bool El3d5Client::send(const QString& file, const Options& opt, const Progress& progress, std::atomic<bool>* cancel,
                       QString& message) {
  auto report = [&](qint64 d, qint64 t, const QString& s) {
    if (progress) progress(d, t, s);
  };
  QFile f(file);
  if (!f.open(QIODevice::ReadOnly)) {
    message = QStringLiteral("не удалось открыть файл: ") + file;
    return false;
  }
  const qint64 size = f.size();
  const QString remoteName = QFileInfo(file).fileName();

  report(0, 0, QStringLiteral("Проверка принтера"));
  PrinterStatus st = status();
  if (!st.reachable) {
    message = QStringLiteral("принтер не отвечает: ") + st.error;
    return false;
  }
  if (opt.startPrint && st.busy() && !opt.abortRunningPrint) {
    message = QStringLiteral("Принтер сейчас печатает (%1). Запуск новой печати оборвал бы текущую, поэтому он не выполнен.")
                  .arg(describe(st));
    return false;
  }

  report(0, size, QStringLiteral("Контрольная сумма"));
  QCryptographicHash md5(QCryptographicHash::Md5);
  while (!f.atEnd()) {
    if (cancel && *cancel) {
      message = QStringLiteral("отменено");
      return false;
    }
    md5.addData(f.read(8 * 1024 * 1024));
  }
  const QByteArray fileMd5 = md5.result().toHex();
  f.seek(0);

  QString key, err;
  bool heldByOther = false;
  report(0, 0, QStringLiteral("Вход на принтер"));
  if (!login(key, err, heldByOther, cancel)) {
    message = err;
    return false;
  }
  struct Guard {  // always release the controller slot, even on error or cancel
    El3d5Client* c;
    QString* key;
    ~Guard() {
      if (!key->isEmpty()) c->logout(*key);
    }
  } guard{this, &key};

  const Reply space = request("GET", "/api/space", {{"x-api-key", key.toLatin1()}}, {}, 8000);
  const QJsonObject so = parse(space.body);
  if (so["success"].toBool() && so["space"].toDouble() > 0 && so["space"].toDouble() < static_cast<double>(size)) {
    message = QStringLiteral("на принтере недостаточно места (%1 МБ свободно, нужно %2 МБ)")
                  .arg(so["space"].toDouble() / 1048576.0, 0, 'f', 0)
                  .arg(size / 1048576.0, 0, 'f', 0);
    return false;
  }
  request("GET", "/api/upload/start", {{"x-api-key", key.toLatin1()}}, {}, 8000);  // firmware refuses while busy, upload still works

  const qint64 total = std::max<qint64>(1, (size + kChunkSize - 1) / kChunkSize);
  const QByteArray boundary = "rs_boundary_" + QUuid::createUuid().toString(QUuid::Id128).toLatin1();
  Reply last;
  for (qint64 idx = 1; idx <= total; ++idx) {
    if (cancel && *cancel) {
      message = QStringLiteral("отменено");
      return false;
    }
    const QByteArray chunk = f.read(kChunkSize);
    QByteArray body = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file_chunk\"; filename=\"" +
                      remoteName.toUtf8() + "\"\r\nContent-Type: application/octet-stream\r\n\r\n" + chunk + "\r\n--" +
                      boundary + "--\r\n";
    const Headers h = {{"Content-Type", "multipart/form-data; boundary=" + boundary},
                       {"file_md5", fileMd5},
                       {"file_size", QByteArray::number(size)},
                       {"chunk_size", QByteArray::number(chunk.size())},
                       {"file_name", remoteName.toUtf8()},
                       {"x-api-key", key.toLatin1()},
                       {"chunk_index", QByteArray::number(idx)},
                       {"total_chunks", QByteArray::number(total)}};
    bool ok = false;
    for (int attempt = 1; attempt <= 3 && !ok; ++attempt) {
      last = request("POST", "/api/files/internal", h, body, 1800000, cancel);
      ok = last.http == 200;
      if (!ok && cancel && *cancel) {
        message = QStringLiteral("отменено");
        return false;
      }
      if (!ok && attempt < 3) QThread::msleep(2000 * attempt);
    }
    if (!ok) {
      message = QStringLiteral("часть %1 из %2 не передалась: %3").arg(idx).arg(total).arg(last.error.isEmpty() ? QStringLiteral("HTTP %1").arg(last.http) : last.error);
      return false;
    }
    report(idx, total, QStringLiteral("Передача файла"));
  }
  if (!parse(last.body)["Upload complete"].toBool()) {
    message = QStringLiteral("принтер не подтвердил завершение загрузки");
    return false;
  }
  logout(key);
  key.clear();

  if (!opt.startPrint) {
    message = QStringLiteral("Файл передан на принтер");
    return true;
  }

  report(total, total, QStringLiteral("Подготовка к печати"));
  if (!sleepCancelable(1500, cancel)) {  // the firmware needs a pause between logout and the next login
    message = QStringLiteral("файл передан, запуск печати отменён");
    return false;
  }
  st = status();
  if (st.busy() && !opt.abortRunningPrint) {
    message = QStringLiteral("Файл передан, но принтер занят (%1): печать не запущена, чтобы не оборвать текущую.").arg(describe(st));
    return false;
  }
  if (!login(key, err, heldByOther, cancel)) {
    message = QStringLiteral("файл передан, но запустить печать не удалось: ") + err;
    return false;
  }
  Reply start;
  const QByteArray json = QJsonDocument(QJsonObject{{"file_path", "/" + remoteName}, {"overwrite", true}, {"type", "local"}}).toJson(QJsonDocument::Compact);
  postJson("/api/print/start", key, json, start);
  if (!parse(start.body)["success"].toBool()) {
    message = QStringLiteral("принтер отказался запускать печать: ") + QString::fromUtf8(start.body.left(200));
    return false;
  }
  message = QStringLiteral("Печать запущена");
  return true;
}
