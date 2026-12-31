// What a newer build is, from the answers of GitHub: the releases of the repository (channel Release) or the manifest
// of the nightly build of main (channel Nightly), an asset of the prerelease with the moving tag "nightly". No network
// here: Updater.cpp asks, this decides (and is tested). The repository must be public: the program asks without a
// token (GitHub allows 60 such API requests an hour from one address; the nightly manifest is a download, not an API
// request, and is not counted).
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <optional>

namespace upd {

inline constexpr char kApi[] = "https://api.github.com/repos/Soler-Sport/resin-slicer";
// The files of a release: <kDownloads>/<tag>/<file name> (GitHub redirects it to its file storage).
inline constexpr char kDownloads[] = "https://github.com/Soler-Sport/resin-slicer/releases/download";
inline constexpr char kNightlyTag[] = "nightly";
inline constexpr char kNightlyPage[] = "https://github.com/Soler-Sport/resin-slicer/releases/tag/nightly";

enum class Channel { Release, Nightly };
// How this copy is installed, so what an update can replace: the unpacked Windows folder, the AppImage file, or a
// system package (deb, rpm, pacman) that only its package manager may replace.
enum class Package { WindowsZip, AppImage, System };

struct Update {
  QString version;
  QString notes;  // Markdown
  QString url;    // the file for this package; empty for a system package
  QString page;   // where a person downloads it by hand
  Channel channel = Channel::Release;  // the channel it was found in
};

// The update channel kept in the settings, "update/channel": "release" or "nightly" (anything else reads Release).
Channel savedChannel();
void saveChannel(Channel ch);

// -1, 0, 1 as a < b, a == b, a > b: "v0.1.10" > "0.1.9"; a prerelease ("0.1.6-nightly.…") is older than "0.1.6".
int compareVersions(const QString& a, const QString& b);
// The end of the file name of each package in a release or the nightly build (none for a system package).
QString fileSuffix(Package p);
// The name of the nightly manifest of this platform in the nightly release (one per platform: the Windows and Linux
// builds are published apart).
QString nightlyManifest(Package p);
// The newest release (GET /repos/:owner/:repo/releases) newer than `current`, or nothing. Drafts, prereleases and
// the moving "nightly" release are not releases of this channel.
std::optional<Update> newerRelease(const QJsonArray& releases, const QString& current, Package p);
// The nightly build of the manifest when it is another commit than `currentRev` (the short hash of this build) and
// not older than this build, or nothing. Never back: not the nightly of an older version than `currentVersion` (a
// manifest left from before a release: "0.1.9-nightly.…" for 0.1.12), and, when `currentDate` (the commit date of
// this build, ISO 8601; empty: unknown) and the manifest's "date" are known, not a build of a commit as old or older.
// `packageBase` is the URL of the files of the nightly release: the manifest names them.
std::optional<Update> newerNightly(const QJsonObject& manifest, const QString& currentVersion,
                                   const QString& currentRev, const QString& currentDate, Package p,
                                   const QString& packageBase);
// The reason in an error answer of GitHub ({"message": "API rate limit exceeded for …"}), or empty.
QString errorMessage(const QByteArray& answer);
// The part of release notes in the interface language `code`. A release text holds one part per language, each
// after a line "<!-- lang:ru -->", "<!-- lang:en -->"…; with no part for `code` the English one, then the first, and a
// text without such lines is returned whole.
QString notesFor(const QString& notes, const QString& code);

}  // namespace upd
