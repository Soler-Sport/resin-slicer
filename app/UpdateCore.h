// What a newer build is, from the answers of GitLab: the releases of the project (channel Release) or the manifest
// of the nightly build of main (channel Nightly). No network here: Updater.cpp asks, this decides (and is tested).
// The project must be public: the program asks without a token.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <optional>

namespace upd {

inline constexpr char kApi[] = "https://gitlab.vorten.ru/api/v4/projects/so1er%2Fresin-slicer";
inline constexpr char kPackagesPage[] = "https://gitlab.vorten.ru/so1er/resin-slicer/-/packages";
inline constexpr char kNightlyPackage[] = "/packages/generic/resin-slicer/nightly";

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
// The name of the nightly manifest of this platform in the nightly package (one per platform: the Windows and Linux
// builds are published apart).
QString nightlyManifest(Package p);
// The newest release (GET /projects/:id/releases) newer than `current`, or nothing.
std::optional<Update> newerRelease(const QJsonArray& releases, const QString& current, Package p);
// The nightly build of the manifest when it is another commit than `currentRev` (the short hash of this build), or
// nothing. `packageBase` is the URL of the nightly package: the manifest names its files.
std::optional<Update> newerNightly(const QJsonObject& manifest, const QString& currentRev, Package p,
                                   const QString& packageBase);
// The part of release notes in the interface language `code`. A release text holds one part per language, each
// after a line "<!-- lang:ru -->", "<!-- lang:en -->"…; with no part for `code` the English one, then the first, and a
// text without such lines is returned whole.
QString notesFor(const QString& notes, const QString& code);

}  // namespace upd
