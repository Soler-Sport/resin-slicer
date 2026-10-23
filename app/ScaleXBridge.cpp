#include "ScaleXBridge.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// slm_chitu_send (and the original ChituManager) publish their port in this named shared-memory
// segment. If it exists but the hand-off pipe does not answer, a manager is running that predates
// the hand-off: starting a second one would only make them fight over the segment.
bool managerAlreadyRunning() {
#ifdef Q_OS_WIN
  HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, L"qipc_sharedmemory_ServerPort07a1a6dcfadd97d64f9f7f13063e6345d8b33ce8");
  if (h) {
    CloseHandle(h);
    return true;
  }
#endif
  return false;
}

}  // namespace

ScaleXBridge::Settings ScaleXBridge::loadSettings() {
  QSettings q("ResinSlicer", "ResinSlicer");
  Settings s;
  s.host = q.value("scalex/host").toString();
  s.port = q.value("scalex/port", 0).toInt();
  s.installDir = q.value("scalex/installDir", s.installDir).toString();
  return s;
}

void ScaleXBridge::saveSettings(const Settings& s) {
  QSettings q("ResinSlicer", "ResinSlicer");
  q.setValue("scalex/host", s.host);
  q.setValue("scalex/port", s.port);
  q.setValue("scalex/installDir", s.installDir);
}

QString ScaleXBridge::validateAddress(const QString& host, int port) {
  static const QRegularExpression re("^[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?$");
  if (!re.match(host.trimmed()).hasMatch()) return QString::fromUtf8("адрес должен быть именем хоста или IPv4-адресом");
  if (port < 1 || port > 65535) return QString::fromUtf8("порт должен быть от 1 до 65535");
  return {};
}

ScaleXBridge::ScaleXBridge(const Options& opt, QObject* parent) : QObject(parent), opt_(opt) {
  const Settings saved = loadSettings();
  if (opt_.installDir.isEmpty()) opt_.installDir = saved.installDir;
  if (opt_.host.isEmpty()) {
    opt_.host = saved.host;
    opt_.port = saved.port;
  }
  deadline_.setSingleShot(true);
  connect(&deadline_, &QTimer::timeout, this, [this] {
    finish(false, launched_ ? QString::fromUtf8("slm_chitu_send не ответил за отведённое время")
                            : QString::fromUtf8("slm_chitu_send не запущен"));
  });
}

ScaleXBridge::~ScaleXBridge() {
  if (sock_) sock_->abort();
}

void ScaleXBridge::sendFile(const QString& absolutePath) {
  if (busy_) return;
  const QFileInfo fi(absolutePath);
  if (!fi.isAbsolute() || !fi.isFile()) {
    emit finished(false, QString::fromUtf8("Файл не найден: ") + absolutePath);
    return;
  }
  path_ = QDir::toNativeSeparators(fi.absoluteFilePath());
  busy_ = true;
  launched_ = false;
  deadline_.start(opt_.totalTimeoutMs);
  emit progress(QString::fromUtf8("Передаю файл в slm_chitu_send…"));
  attempt();
}

void ScaleXBridge::attempt() {
  if (!busy_) return;
  if (sock_) {
    sock_->disconnect(this);
    sock_->abort();
    sock_->deleteLater();
  }
  reply_.clear();
  answered_ = false;
  sock_ = new QLocalSocket(this);
  connect(sock_, &QLocalSocket::connected, this, [this] {
    QJsonObject req;
    req["file"] = path_;
    if (!opt_.host.isEmpty() && opt_.port > 0)  // the address configured in the slicer wins
      req["scalex"] = QJsonObject{{"host", opt_.host.trimmed()}, {"port", opt_.port}};
    sock_->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + "\n");
  });
  connect(sock_, &QLocalSocket::readyRead, this, &ScaleXBridge::onReadyRead);
  connect(sock_, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
    if (!answered_) retryLater(sock_->errorString());
  });
  connect(sock_, &QLocalSocket::disconnected, this, [this] {
    if (busy_ && !answered_) retryLater(QStringLiteral("connection closed"));
  });
  sock_->connectToServer(opt_.pipeName);
}

bool ScaleXBridge::launchApp() {
  const QString vbs = QDir(opt_.installDir).filePath("slm_chitu_send_autostart.vbs");
  if (!QFileInfo::exists(vbs)) return false;
  // The vbs starts the right interpreter by full path, hidden, in the project folder.
  return QProcess::startDetached("wscript.exe", {QDir::toNativeSeparators(vbs)}, opt_.installDir);
}

void ScaleXBridge::retryLater(const QString& why) {
  if (!busy_ || answered_) return;
  if (!launched_ && opt_.launchIfDown && managerAlreadyRunning()) {
    finish(false, QString::fromUtf8("Менеджер отправки уже запущен, но не принимает файлы от слайсера: нужна версия "
                                    "slm_chitu_send с поддержкой передачи. Обновите и перезапустите slm_chitu_send."));
    return;
  }
  if (!launched_ && opt_.launchIfDown) {
    launched_ = true;
    emit progress(QString::fromUtf8("slm_chitu_send не запущен, запускаю…"));
    if (!launchApp()) {
      finish(false, QString::fromUtf8("slm_chitu_send не запущен, а файл запуска не найден в %1. "
                                      "Укажите папку установки в настройках.")
                        .arg(QDir::toNativeSeparators(opt_.installDir)));
      return;
    }
  } else if (!launched_) {
    finish(false, QString::fromUtf8("slm_chitu_send не запущен (%1)").arg(why));
    return;
  }
  QTimer::singleShot(500, this, [this] { attempt(); });
}

void ScaleXBridge::onReadyRead() {
  reply_ += sock_->readAll();
  const int nl = reply_.indexOf('\n');
  if (nl < 0) return;
  answered_ = true;
  const QJsonObject o = QJsonDocument::fromJson(reply_.left(nl)).object();
  if (o.value("ok").toBool()) {
    finish(true, QString::fromUtf8("Окно выбора принтеров открыто в slm_chitu_send"));
  } else {
    const QString err = o.value("error").toString();
    finish(false, QString::fromUtf8("slm_chitu_send отклонил файл: ") + (err.isEmpty() ? QStringLiteral("неизвестная ошибка") : err));
  }
}

void ScaleXBridge::finish(bool ok, const QString& message) {
  if (!busy_) return;
  busy_ = false;
  deadline_.stop();
  if (sock_) {
    sock_->disconnect(this);
    sock_->abort();
    sock_->deleteLater();
    sock_ = nullptr;
  }
  emit finished(ok, message);
}
