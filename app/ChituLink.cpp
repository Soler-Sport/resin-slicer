#include "ChituLink.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QSharedMemory>
#include <QThreadPool>
#include <utility>

#include "Lang.h"

namespace {

constexpr int kTickMs = 300;
constexpr int kStartWaitMs = 40000;         // ChituManager takes several seconds to start
constexpr int kBufferMax = 1024 * 1024;     // its messages are a few hundred bytes

// Takes the first whole JSON object out of `buf`; empty when there is none yet.
QByteArray takeObject(QByteArray& buf) {
  int depth = 0;
  qsizetype begin = -1;
  bool text = false;
  for (qsizetype i = 0; i < buf.size(); ++i) {
    const char c = buf[i];
    if (text) {
      if (c == '\\') ++i;
      else if (c == '"') text = false;
    } else if (c == '"') {
      text = true;
    } else if (c == '{') {
      if (depth++ == 0) begin = i;
    } else if (c == '}' && depth > 0 && --depth == 0) {
      const QByteArray out = buf.mid(begin, i + 1 - begin);
      buf.remove(0, i + 1);
      return out;
    }
  }
  return {};
}

}  // namespace

ChituLink::ChituLink(QObject* parent, const QString& portKey) : QObject(parent), portKey_(portKey) {
  timer_.setInterval(kTickMs);
  connect(&timer_, &QTimer::timeout, this, &ChituLink::tick);
  connect(&socket_, &QTcpSocket::connected, this, &ChituLink::hello);
  connect(&socket_, &QTcpSocket::readyRead, this, &ChituLink::received);
  connect(&socket_, &QTcpSocket::errorOccurred, this, [this] { refused_ = true; });
}

QString ChituLink::program() {
#ifdef Q_OS_WIN
  const QString dir = QSettings("HKEY_CURRENT_USER\\SOFTWARE\\ChituManager", QSettings::NativeFormat).value("InstallDir").toString();
  const QString exe = dir + "/ChituManager.exe";
  if (!dir.isEmpty() && QFileInfo::exists(exe)) return exe;
#endif
  return {};
}

QUrl ChituLink::installerUrl(const QByteArray& answer) {
  const QJsonObject data = QJsonDocument::fromJson(answer).object().value("data").toObject();
  const QUrl url(data.value("versionUpdateResult").toArray().first().toObject().value("packageUrl").toString());
  return url.scheme() == "https" && url.host().endsWith(".chitubox.com") ? url : QUrl();
}

void ChituLink::send(const Job& job) {
  job_ = job;
  if (socket_.state() == QAbstractSocket::ConnectedState) return showWindow(false);
  if (timer_.isActive()) return;  // on its way already: it takes this file
  started_ = refused_ = false;
  since_.start();
  timer_.start();
  tick();
}

void ChituLink::tick() {
  if (since_.elapsed() > kStartWaitMs) {
    timer_.stop();
    socket_.abort();
    if (failed) failed(lang::tr("ChituManager не отвечает"));
    return;
  }
  if (socket_.state() != QAbstractSocket::UnconnectedState) return;
  const int port = readPort();
  if (port > 0 && (!refused_ || started_)) {
    buffer_.clear();
    socket_.connectToHost(QHostAddress(QHostAddress::LocalHost), static_cast<quint16>(port));
    return;
  }
  if (started_) return;
  const QString exe = program();
  if (exe.isEmpty() || !QProcess::startDetached(exe, {}, QFileInfo(exe).path())) {
    timer_.stop();
    if (failed)
      failed(exe.isEmpty() ? lang::tr("ChituManager не установлен. Его можно скачать на chitubox.com или выбрать другой "
                                      "менеджер печати в общих настройках.")
                           : lang::tr("ChituManager не запустился: %1").arg(QDir::toNativeSeparators(exe)));
    return;
  }
  started_ = true;
  if (status) status(lang::tr("ChituManager запускается…"));
}

int ChituLink::readPort() const {
  QSharedMemory mem(QSharedMemory::legacyNativeKey(portKey_));
  if (!mem.attach(QSharedMemory::ReadOnly)) return 0;
  const auto* text = static_cast<const char*>(mem.constData());
  const int port = QByteArray(text, qstrnlen(text, mem.size())).trimmed().toInt();
  return port > 0 && port <= 65535 ? port : 0;
}

void ChituLink::hello() {
  timer_.stop();
  write({{"MsgType", "Init"},
         {"Data", QJsonObject{{"SoftwareInfo", QJsonObject{{"Account", ""},
                                                           {"Cookie", QJsonValue::Null},
                                                           {"Language", lang::code()},
                                                           {"MachinePath", ""},
                                                           {"Password", ""},
                                                           {"SoftwareType", "CHITUBOX Pro"},
                                                           {"Theme", 0},
                                                           {"Version", "2.0.0"}}}}}});
  showWindow(true);
}

QJsonObject ChituLink::printerInfo() const {
  return {{"PrinterSize", QJsonValue::Null},
          {"PrinterType", job_.machine},
          {"ResolutionRatioW", job_.xres},
          {"ResolutionRatioH", job_.yres},
          {"SliceFileName", job_.name},
          {"SliceFormat", QJsonArray{QString("CHITUBOX slicer(*.%1)").arg(QFileInfo(job_.file).suffix())}}};
}

void ChituLink::showWindow(bool first) {
  QJsonObject load{{"MsgType", "LoadWindow"}, {"Handle", first ? "" : "network_send"}, {"Visible", true}, {"WinType", 1}};
  if (first) {  // describes the window ChituManager is to make; later only the file is another one
    load["Data"] = QJsonObject{{"PrinterInfo", printerInfo()},
                               {"WindowProperty", QJsonObject{{"Url", "/network-device-manager/send-files"},
                                                              {"Title", "Network Sending"},
                                                              {"TitleBackgroundColor", QJsonValue::Null},
                                                              {"Icon", QJsonValue::Null},
                                                              {"Width", 800},
                                                              {"Height", 640},
                                                              {"X", QJsonValue::Null},
                                                              {"Y", QJsonValue::Null},
                                                              {"WinModality", false}}}};
  } else {
    write({{"MsgType", "SlicerInfo"}, {"PrinterInfo", printerInfo()}});
  }
  write(load);
  if (status) status(lang::tr("Открыто в ChituManager: %1").arg(job_.name));
}

void ChituLink::received() {
  buffer_ += socket_.readAll();
  for (QByteArray one = takeObject(buffer_); !one.isEmpty(); one = takeObject(buffer_)) {
    const QJsonObject o = QJsonDocument::fromJson(one).object();
    if (o.value("MsgType") == QLatin1String("SaveFile")) saveTo(o.value("FilePath").toString());
  }
  if (buffer_.size() > kBufferMax) socket_.abort();
}

// The file is hundreds of megabytes: copied on another thread.
void ChituLink::saveTo(const QString& target) {
  const QString source = job_.file;
  // only a new file of the same kind: the path comes from another program
  if (!QFileInfo(target).isAbsolute() || QFileInfo::exists(target) ||
      QFileInfo(target).suffix().compare(QFileInfo(source).suffix(), Qt::CaseInsensitive) != 0)
    return saved(target, false);
  if (status) status(lang::tr("Передаю файл в ChituManager…"));
  QThreadPool::globalInstance()->start([self = QPointer<ChituLink>(this), source, target] {
    const bool ok = QDir().mkpath(QFileInfo(target).path()) && QFile::copy(source, target);
    QMetaObject::invokeMethod(qApp, [self, target, ok] {
      if (self) self->saved(target, ok);
    });
  });
}

void ChituLink::saved(const QString& target, bool ok) {
  write({{"MsgType", "SaveFile"}, {"Data", QJsonObject{{"CheckCode", QJsonValue::Null}, {"SavePath", target}, {"VerifyFlag", ok}}}});
  if (ok && status) status(lang::tr("Файл передан в ChituManager: %1").arg(job_.name));
  if (!ok && failed) failed(lang::tr("Файл не записан для ChituManager: %1").arg(QDir::toNativeSeparators(target)));
}

void ChituLink::write(QJsonObject message) {
  message["MainProgramHandle"] = QString::number(socket_.localPort());
  socket_.write(QJsonDocument(message).toJson());
}
