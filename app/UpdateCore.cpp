#include "UpdateCore.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>

#include "Settings.h"

namespace upd {
namespace {

// "0.1.13" of "v0.1.13-nightly.…": the release a build belongs to
QString baseVersion(QString v) {
  if (v.startsWith('v')) v.remove(0, 1);
  const int dash = v.indexOf('-');
  return dash < 0 ? v : v.left(dash);
}

}  // namespace

Channel savedChannel() {
  return appSettings().value("update/channel").toString() == "nightly" ? Channel::Nightly : Channel::Release;
}

void saveChannel(Channel ch) { appSettings().setValue("update/channel", ch == Channel::Nightly ? "nightly" : "release"); }

int compareVersions(const QString& a, const QString& b) {
  const auto split = [](QString v) {
    if (v.startsWith('v')) v.remove(0, 1);
    const int dash = v.indexOf('-');
    return std::pair{v.left(dash).split('.'), dash < 0 ? QString() : v.mid(dash + 1)};
  };
  const auto [na, pa] = split(a);
  const auto [nb, pb] = split(b);
  for (int i = 0; i < std::max(na.size(), nb.size()); ++i) {
    const int x = i < na.size() ? na[i].toInt() : 0, y = i < nb.size() ? nb[i].toInt() : 0;
    if (x != y) return x < y ? -1 : 1;
  }
  if (pa.isEmpty() != pb.isEmpty()) return pa.isEmpty() ? 1 : -1;  // the release after its prereleases
  return pa < pb ? -1 : pa > pb ? 1 : 0;  // shortcut: prereleases by text, enough for "nightly.<UTC stamp>"
}

QString fileSuffix(Package p) {
  switch (p) {
    case Package::WindowsZip: return "-windows-x64.zip";
    case Package::AppImage: return "-x86_64.AppImage";
    case Package::System: return {};
  }
  return {};
}

QString nightlyManifest(Package p) { return p == Package::WindowsZip ? "nightly-windows.json" : "nightly-linux.json"; }

std::optional<Update> newerRelease(const QJsonArray& releases, const QString& current, Package p) {
  QJsonObject best;
  for (const QJsonValue& v : releases) {
    const QJsonObject r = v.toObject();
    const QString tag = r["tag_name"].toString();
    if (r["draft"].toBool() || r["prerelease"].toBool() || tag.isEmpty() || tag == kNightlyTag) continue;
    if (best.isEmpty() || compareVersions(tag, best.value("tag_name").toString()) > 0) best = r;
  }
  if (best.isEmpty() || compareVersions(best.value("tag_name").toString(), current) <= 0) return std::nullopt;
  Update u{best.value("tag_name").toString(), best.value("body").toString(), {}, best.value("html_url").toString()};
  const QString suffix = fileSuffix(p);
  if (!suffix.isEmpty())
    for (const QJsonValue& a : best.value("assets").toArray())
      if (a["name"].toString().endsWith(suffix)) u.url = a["browser_download_url"].toString();
  return u;
}

std::optional<Update> newerNightly(const QJsonObject& manifest, const QString& currentVersion,
                                   const QString& currentRev, const QString& currentDate, Package p,
                                   const QString& packageBase) {
  const QString commit = manifest["commit"].toString();
  if (commit.isEmpty() || (!currentRev.isEmpty() && commit.startsWith(currentRev))) return std::nullopt;
  // by the release first: a nightly of main is a prerelease of the version in CMakeLists.txt, so 0.1.13-nightly.…
  // comes after 0.1.12 and before 0.1.14 (a release built from main, an rc too, reports the version alone)
  const QString version = manifest["version"].toString();
  if (!version.isEmpty() && !currentVersion.isEmpty() &&
      compareVersions(baseVersion(version), baseVersion(currentVersion)) < 0)
    return std::nullopt;
  // the same version: by the commit date (the release itself, or a later nightly, is not offered an earlier nightly)
  const QDateTime built = QDateTime::fromString(manifest["date"].toString(), Qt::ISODate);
  const QDateTime mine = QDateTime::fromString(currentDate, Qt::ISODate);
  if (built.isValid() && mine.isValid() && built <= mine) return std::nullopt;
  Update u{manifest["version"].toString(),
           QString("%1 (%2)\n\n%3").arg(manifest["date"].toString(), commit.left(8), manifest["title"].toString()),
           {}, kNightlyPage, Channel::Nightly};
  const QString suffix = fileSuffix(p);
  if (!suffix.isEmpty())
    for (const QJsonValue& f : manifest["files"].toArray())
      if (f.toString().endsWith(suffix)) u.url = packageBase + '/' + f.toString();
  return u;
}

QString errorMessage(const QByteArray& answer) {
  return QJsonDocument::fromJson(answer).object().value("message").toString();
}

QString notesFor(const QString& notes, const QString& code) {
  static const QRegularExpression marker(R"(^[ \t]*<!--\s*lang:([A-Za-z_-]+)\s*-->[ \t]*\r?$)",
                                         QRegularExpression::MultilineOption);
  QMap<QString, QString> parts;
  QString first;
  qsizetype start = -1;
  QString lang;
  const auto close = [&](qsizetype end) {
    if (start < 0) return;
    const QString text = notes.mid(start, end - start).trimmed();
    if (first.isEmpty()) first = lang;
    parts.insert(lang, text);
  };
  for (auto it = marker.globalMatch(notes); it.hasNext();) {
    const QRegularExpressionMatch m = it.next();
    close(m.capturedStart());
    lang = m.captured(1).toLower();
    start = m.capturedEnd();
  }
  close(notes.size());
  if (parts.isEmpty()) return notes;
  return parts.value(code.toLower(), parts.value("en", parts.value(first)));
}

}  // namespace upd
