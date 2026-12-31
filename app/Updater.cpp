#include "Updater.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>
#include <cstdio>

#include "Lang.h"
#include "Settings.h"

namespace upd {
namespace {

QString u8(const char* s) { return lang::tr(s); }

constexpr int kTimeoutMs = 20000;           // no answer from GitHub in this time: the check fails
constexpr int kNotesWidth = 560, kNotesHeight = 360;
constexpr qint64 kProgressUnit = 1024;      // the progress bar counts kilobytes (an int)

// Waits for the program to exit, unpacks the archive next to its folder, swaps the folders (the old one comes back
// if the swap fails) and starts the program again. Written with a BOM: Windows PowerShell reads a file without one
// in the ANSI code page.
constexpr char kWindowsScript[] = R"ps1(param([int]$ProcessId, [string]$Zip, [string]$Dest, [string]$Exe, [string]$Failed)
$ErrorActionPreference = 'Stop'
$new = "$Dest.new"; $old = "$Dest.old"
# a shell whose current folder is inside the program folder holds it open, and Windows refuses to move it
[Environment]::CurrentDirectory = [IO.Path]::GetTempPath()  # the process's folder: Set-Location alone keeps it
Set-Location -LiteralPath ([IO.Path]::GetTempPath())
try {
  Wait-Process -Id $ProcessId -Timeout 120 -ErrorAction SilentlyContinue
  Start-Sleep -Seconds 1
  Remove-Item -LiteralPath $new, $old -Recurse -Force -ErrorAction SilentlyContinue
  Expand-Archive -LiteralPath $Zip -DestinationPath $new
  $src = $new
  $inner = @(Get-ChildItem -LiteralPath $new)
  if ($inner.Count -eq 1 -and $inner[0].PSIsContainer) { $src = $inner[0].FullName }
  if (-not (Test-Path -LiteralPath (Join-Path $src $Exe))) { throw "no $Exe in $Zip" }
  # the closed program's files (an antivirus scan, the last handles) can stay open a moment: retry the move a while
  for ($i = 1; ; $i++) {
    try { Move-Item -LiteralPath $Dest -Destination $old; break }
    catch { if ($i -ge 30) { throw }; Start-Sleep -Seconds 1 }
  }
  try { Move-Item -LiteralPath $src -Destination $Dest } catch { Move-Item -LiteralPath $old -Destination $Dest; throw }
  Remove-Item -LiteralPath $old, $new, $Zip -Recurse -Force -ErrorAction SilentlyContinue
} catch {
  Add-Type -AssemblyName PresentationFramework
  [System.Windows.MessageBox]::Show("$Failed`n$_", 'Resin Slicer') | Out-Null
}
Start-Process -FilePath (Join-Path $Dest $Exe)
)ps1";

// Closes the windows (the main one may ask to save the project): false when one of them stayed open.
bool closeProgram() {
  QApplication::closeAllWindows();
  for (const QWidget* w : QApplication::topLevelWidgets())
    if (w->isVisible()) return false;
  return true;
}

// The downloaded file replaces the program, which closes and starts again (or a message why not).
void apply(QWidget* parent, Package p, const QString& file) {
  if (p == Package::AppImage) {
    const QString image = qEnvironmentVariable("APPIMAGE");
    QFile::setPermissions(file, QFile::permissions(file) | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
    // rename() over a running file is allowed on Linux and atomic (the new file is in the same folder)
    if (std::rename(QFile::encodeName(file).constData(), QFile::encodeName(image).constData()) != 0) {
      QMessageBox::warning(parent, u8("update.title"), u8("update.replaceFailed").arg(image));
      return;
    }
    if (closeProgram()) {
      QProcess::startDetached(image, {});
      QCoreApplication::quit();
    }
    return;
  }
  const QString script = QDir::temp().filePath("resin-slicer-update.ps1");
  QFile f(script);
  if (!f.open(QIODevice::WriteOnly) || f.write("\xEF\xBB\xBF") < 0 || f.write(kWindowsScript) < 0) {
    QMessageBox::warning(parent, u8("update.title"), u8("error.file.write").arg(script));
    return;
  }
  f.close();
  if (!closeProgram()) return;  // the downloaded archive waits for the next "Установить обновление"
  QProcess::startDetached("powershell", {"-NoProfile", "-ExecutionPolicy", "Bypass", "-WindowStyle", "Hidden", "-File",
                                         QDir::toNativeSeparators(script), "-ProcessId",
                                         QString::number(QCoreApplication::applicationPid()), "-Zip",
                                         QDir::toNativeSeparators(file), "-Dest",
                                         QDir::toNativeSeparators(QCoreApplication::applicationDirPath()), "-Exe",
                                         QFileInfo(QCoreApplication::applicationFilePath()).fileName(), "-Failed",
                                         u8("update.notUpdated")},
                          QDir::tempPath());  // not the program folder: a process started in it keeps it busy
  QCoreApplication::quit();
}

// Can the program replace itself here: the AppImage's folder writable; on Windows the program folder and the one
// around it (the new folder is unpacked beside the old one).
bool canReplace(Package p) {
  if (p == Package::AppImage) return QFileInfo(QFileInfo(qEnvironmentVariable("APPIMAGE")).absolutePath()).isWritable();
  QDir app(QCoreApplication::applicationDirPath());
  const bool appWritable = QFileInfo(app.absolutePath()).isWritable();
  return appWritable && app.cdUp() && QFileInfo(app.absolutePath()).isWritable();
}

void download(QWidget* parent, const Update& u) {
  const Package p = thisPackage();
  const QString name = QFileInfo(QUrl(u.url).path()).fileName();
  const QString target = p == Package::AppImage ? qEnvironmentVariable("APPIMAGE") + ".new" : QDir::temp().filePath(name);
  auto* file = new QFile(target);
  if (!file->open(QIODevice::WriteOnly)) {
    QMessageBox::warning(parent, u8("update.title"), u8("error.file.write").arg(target));
    delete file;
    return;
  }
  auto* nam = new QNetworkAccessManager(parent);
  QNetworkReply* reply = nam->get(QNetworkRequest(QUrl(u.url)));
  auto* progress = new QProgressDialog(u8("update.downloading").arg(name), u8("common.cancel"), 0, 0, parent);
  progress->setWindowTitle(u8("update.title"));
  progress->setWindowModality(Qt::WindowModal);
  progress->setMinimumDuration(0);
  QObject::connect(reply, &QNetworkReply::readyRead, file, [file, reply] { file->write(reply->readAll()); });
  QObject::connect(reply, &QNetworkReply::downloadProgress, progress, [progress](qint64 got, qint64 total) {
    progress->setMaximum(total > 0 ? static_cast<int>(total / kProgressUnit) : 0);
    progress->setValue(static_cast<int>(got / kProgressUnit));
  });
  QObject::connect(progress, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
  QObject::connect(reply, &QNetworkReply::finished, parent, [=] {
    file->write(reply->readAll());
    const bool written = file->flush();
    file->close();
    progress->deleteLater();
    nam->deleteLater();
    const QNetworkReply::NetworkError error = reply->error();
    const QString why = !written ? file->errorString() : reply->errorString();
    if (error != QNetworkReply::NoError || !written) {
      file->remove();
      delete file;
      if (error != QNetworkReply::OperationCanceledError)
        QMessageBox::warning(parent, u8("update.title"), u8("update.downloadFailed").arg(why));
      return;
    }
    delete file;
    apply(parent, p, target);
  });
}

// The window of an update found: the version, its notes in the interface language and what "Установить обновление"
// will do.
void offer(QWidget* parent, const Update& u) {
  const Package p = thisPackage();
  const bool byHand = p == Package::System || u.url.isEmpty();
  QDialog d(parent);
  d.setWindowTitle(u8("update.available"));
  auto* v = new QVBoxLayout(&d);
  v->addWidget(new QLabel(u8("update.versionAvailable").arg(u.version, QCoreApplication::applicationVersion())));
  auto* notes = new QTextBrowser;
  notes->setOpenExternalLinks(true);
  notes->setMarkdown(notesFor(u.notes, lang::code()));
  notes->setMinimumSize(kNotesWidth, kNotesHeight);
  v->addWidget(notes);
  if (byHand)
    v->addWidget(new QLabel(u8("update.systemPackage")));
  auto* buttons = new QDialogButtonBox;
  buttons->addButton(byHand ? u8("update.openPage") : u8("update.install"), QDialogButtonBox::AcceptRole);
  buttons->addButton(u8("update.later"), QDialogButtonBox::RejectRole);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  v->addWidget(buttons);
  if (d.exec() != QDialog::Accepted) return;
  // The channel of the update taken is the one to check from now on. "Check now" in the general settings checks
  // the channel shown there, saved or not, and installing closes every window, that dialog too, without "Apply".
  saveChannel(u.channel);
  if (byHand) {
    QDesktopServices::openUrl(QUrl(u.page));
  } else if (!canReplace(p)) {
    QMessageBox::warning(parent, u8("update.title"),
                         u8("update.noRights").arg(u.page));
    QDesktopServices::openUrl(QUrl(u.page));
  } else {
    download(parent, u);
  }
}

}  // namespace

bool checkOnStart() { return appSettings().value("update/onStart", true).toBool(); }

Package thisPackage() {
#ifdef _WIN32
  return Package::WindowsZip;
#else
  return qEnvironmentVariableIsSet("APPIMAGE") ? Package::AppImage : Package::System;
#endif
}

void fetch(QObject* ctx, Channel ch, const QString& version, const QString& rev, const QString& date,
           std::function<void(std::optional<Update>, QString)> done) {
  const QString api = qEnvironmentVariableIsSet("RS_UPDATE_API") ? qEnvironmentVariable("RS_UPDATE_API") : kApi;
  const QString downloads =
      qEnvironmentVariableIsSet("RS_UPDATE_DOWNLOADS") ? qEnvironmentVariable("RS_UPDATE_DOWNLOADS") : kDownloads;
  const QString nightly = downloads + '/' + kNightlyTag;
  const Package p = thisPackage();
  QNetworkRequest req(QUrl(ch == Channel::Release ? api + "/releases" : nightly + '/' + nightlyManifest(p)));
  req.setTransferTimeout(kTimeoutMs);
  // GitHub refuses an API request without a User-Agent; a release file is a redirect to its file storage
  req.setHeader(QNetworkRequest::UserAgentHeader, "ResinSlicer/" + QCoreApplication::applicationVersion());
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  if (ch == Channel::Release) {
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
  }
  auto* nam = new QNetworkAccessManager(ctx);
  QNetworkReply* reply = nam->get(req);
  QObject::connect(reply, &QNetworkReply::finished, ctx, [=] {
    nam->deleteLater();
    const QByteArray answer = reply->readAll();
    if (reply->error() != QNetworkReply::NoError) {
      const QString why = errorMessage(answer);  // "API rate limit exceeded…": more than the HTTP status
      return done(std::nullopt, why.isEmpty() ? reply->errorString() : reply->errorString() + ": " + why);
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(answer, &err);
    if (err.error != QJsonParseError::NoError) return done(std::nullopt, err.errorString());
    done(ch == Channel::Release ? newerRelease(doc.array(), version, p)
                                : newerNightly(doc.object(), version, rev, date, p, nightly),
         {});
  });
}

void check(QWidget* parent, Channel ch, bool quiet) {
  fetch(parent, ch, QCoreApplication::applicationVersion(), RS_GIT_REV, RS_GIT_DATE,
        [parent, quiet](std::optional<Update> u, const QString& error) {
          if (!error.isEmpty()) {
            if (!quiet)
              QMessageBox::warning(parent, u8("update.title"), u8("update.checkFailed").arg(error));
          } else if (!u) {
            if (!quiet)
              QMessageBox::information(parent, u8("update.title"),
                                       u8("update.latest").arg(QCoreApplication::applicationVersion()));
          } else {
            offer(parent, *u);
          }
        });
}

}  // namespace upd
