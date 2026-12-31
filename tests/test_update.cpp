// Tests of what counts as an update: version order, the releases answer of GitHub (tests/data/github_releases.json
// has the shape of GET /repos/:owner/:repo/releases, cut to two releases and the fields the program reads, plus a
// few GitHub returns) and the nightly manifest.
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cstdio>

#include "Settings.h"
#include "UpdateCore.h"
#include "test_main.h"

using upd::Package;

namespace {

QJsonArray releases() {
  QFile f(RS_TEST_DATA "/github_releases.json");
  f.open(QIODevice::ReadOnly);
  return QJsonDocument::fromJson(f.readAll()).array();
}

QJsonObject manifest() {
  return QJsonDocument::fromJson(R"({"version": "0.1.6-nightly.202612031530.gc4e9455a",
    "commit": "c4e9455a1b2c3d4e5f60718293a4b5c6d7e8f901", "date": "2026-12-03T15:30:00Z",
    "title": "Merge branch 'claude/stl-export-modes' into 'main'",
    "files": ["resin-slicer-nightly-x86_64.AppImage", "resin-slicer-nightly-amd64.deb",
              "resin-slicer-nightly-windows-x64.zip"]})").object();
}

// A copy of the newest release under another tag, with `field` set.
QJsonObject variant(const QJsonArray& r, const QString& tag, const QString& field, bool value) {
  QJsonObject o = r[0].toObject();
  o["tag_name"] = tag;
  if (!field.isEmpty()) o[field] = value;
  return o;
}

}  // namespace

TEST(version_order) {
  using upd::compareVersions;
  CHECK(compareVersions("v0.1.6", "0.1.5") > 0);
  CHECK(compareVersions("0.1.5", "v0.1.6") < 0);
  CHECK(compareVersions("v0.1.6", "0.1.6") == 0);
  CHECK(compareVersions("0.1.10", "0.1.9") > 0);  // numbers, not text
  CHECK(compareVersions("0.2", "0.1.9") > 0);
  CHECK(compareVersions("1.0", "1.0.0") == 0);
  CHECK(compareVersions("0.1.6-nightly.202612031530.gabc", "0.1.6") < 0);  // a prerelease before its release
  CHECK(compareVersions("0.1.6-nightly.202612041530.gabc", "0.1.6-nightly.202612031530.gdef") > 0);
}

TEST(release_found_for_each_package) {
  const QJsonArray r = releases();
  CHECK(r.size() == 2);
  const auto win = upd::newerRelease(r, "0.1.5", Package::WindowsZip);
  CHECK(win && win->version == "v0.1.6");
  CHECK(win && win->url == "https://github.com/Soler-Sport/resin-slicer/releases/download/v0.1.6/"
                           "resin-slicer-v0.1.6-windows-x64.zip");
  CHECK(win && win->page == "https://github.com/Soler-Sport/resin-slicer/releases/tag/v0.1.6");
  CHECK(win && win->notes.startsWith("Resin Slicer 0.1.6"));
  CHECK(win && win->channel == upd::Channel::Release);
  const auto image = upd::newerRelease(r, "0.1.5", Package::AppImage);
  CHECK(image && image->url.endsWith("/v0.1.6/resin-slicer-v0.1.6-x86_64.AppImage"));
  const auto deb = upd::newerRelease(r, "0.1.5", Package::System);  // a system package: the page only
  CHECK(deb && deb->url.isEmpty() && !deb->page.isEmpty());
}

TEST(release_not_newer) {
  const QJsonArray r = releases();
  CHECK(!upd::newerRelease(r, "0.1.6", Package::WindowsZip));
  CHECK(!upd::newerRelease(r, "0.2.0", Package::WindowsZip));
  CHECK(!upd::newerRelease({}, "0.1.5", Package::WindowsZip));
  // drafts, prereleases and the moving nightly release are not offered in the release channel
  QJsonArray withOthers = r;
  withOthers.prepend(variant(r, "v0.1.7", "draft", true));
  withOthers.prepend(variant(r, "v0.1.8-rc.1", "prerelease", true));
  withOthers.prepend(variant(r, "nightly", "prerelease", false));  // even if it lost its prerelease mark
  const auto u = upd::newerRelease(withOthers, "0.1.5", Package::WindowsZip);
  CHECK(u && u->version == "v0.1.6");
  // the order of the answer does not matter
  const QJsonArray reversed{r[1], r[0]};
  const auto v = upd::newerRelease(reversed, "0.1.5", Package::WindowsZip);
  CHECK(v && v->version == "v0.1.6");
}

TEST(nightly_manifest) {
  const QString base = QString(upd::kDownloads) + '/' + upd::kNightlyTag;
  const auto u = upd::newerNightly(manifest(), "0.1.5", "3c11702", "", Package::WindowsZip, base);
  CHECK(u && u->version == "0.1.6-nightly.202612031530.gc4e9455a");
  CHECK(u && u->url == "https://github.com/Soler-Sport/resin-slicer/releases/download/nightly/"
                       "resin-slicer-nightly-windows-x64.zip");
  CHECK(u && u->page == upd::kNightlyPage);
  CHECK(u && u->notes.contains("c4e9455a") && u->notes.contains("stl-export-modes"));
  CHECK(u && u->channel == upd::Channel::Nightly);  // taking it keeps the nightly channel
  const auto image = upd::newerNightly(manifest(), "0.1.5", "3c11702", "", Package::AppImage, base);
  CHECK(image && image->url.endsWith("-x86_64.AppImage"));
  const auto deb = upd::newerNightly(manifest(), "0.1.5", "3c11702", "", Package::System, base);
  CHECK(deb && deb->url.isEmpty());
  CHECK(!upd::newerNightly(manifest(), "0.1.5", "c4e9455", "", Package::WindowsZip, base));  // this very build
  // no commit: nothing to offer
  CHECK(!upd::newerNightly(QJsonObject{}, "0.1.5", "c4e9455", "", Package::WindowsZip, base));
  CHECK(upd::nightlyManifest(Package::WindowsZip) == "nightly-windows.json");
  CHECK(upd::nightlyManifest(Package::AppImage) == "nightly-linux.json");
}

// Never back (0.1.12 was offered "0.1.9-nightly.…" from a manifest left from 18.12): the manifest is 0.1.6-nightly of
// 2026-12-03 15:30 UTC.
TEST(nightly_never_older) {
  const QString base = QString(upd::kDownloads) + '/' + upd::kNightlyTag;
  const auto at = [&](const QString& version, const QString& date) {
    return upd::newerNightly(manifest(), version, "3c11702", date, Package::WindowsZip, base).has_value();
  };
  CHECK(!at("0.1.12", ""));                    // the nightly of an older version
  CHECK(!at("0.1.7", "2026-12-01T00:00:00Z"));  // older version, whatever the dates
  CHECK(!at("v0.1.10", ""));                   // 10 > 6 as numbers
  CHECK(at("0.1.5", ""));                      // the nightly of the next version
  CHECK(at("0.1.6", ""));                      // the same version, date unknown: by the commit only
  CHECK(at("0.1.6", "2026-12-02T10:00:00+02:00"));   // an earlier build of 0.1.6
  CHECK(!at("0.1.6", "2026-12-03T17:30:00+02:00"));  // the release itself, same moment in another zone
  CHECK(!at("0.1.6", "2026-12-04T09:00:00Z"));       // a later build of 0.1.6 (the manifest lags behind)
  CHECK(at("0.1.6", "not a date"));                  // a broken date counts as unknown
}

TEST(github_error_message) {
  CHECK(upd::errorMessage(R"({"message":"API rate limit exceeded for 203.0.113.7.","documentation_url":"x"})") ==
        "API rate limit exceeded for 203.0.113.7.");
  CHECK(upd::errorMessage("<html>Bad gateway</html>").isEmpty());  // not JSON: nothing to add
  CHECK(upd::errorMessage("[]").isEmpty());
}

TEST(channel_kept_in_settings) {
  QTemporaryDir dir;
  qputenv("RS_SETTINGS_FILE", (dir.path() + "/settings.ini").toLocal8Bit());  // never the user's registry
  CHECK(upd::savedChannel() == upd::Channel::Release);  // nothing saved yet
  upd::saveChannel(upd::Channel::Nightly);
  CHECK(upd::savedChannel() == upd::Channel::Nightly);
  CHECK(appSettings().value("update/channel").toString() == "nightly");  // the value the settings dialog writes
  upd::saveChannel(upd::Channel::Release);
  CHECK(upd::savedChannel() == upd::Channel::Release);
  qunsetenv("RS_SETTINGS_FILE");
}

TEST(notes_in_interface_language) {
  const QString both = "<!-- lang:ru -->\nНовое: экспорт\n\n<!-- lang:en -->\r\nNew: export\n";
  CHECK(upd::notesFor(both, "ru") == "Новое: экспорт");
  CHECK(upd::notesFor(both, "en") == "New: export");
  CHECK(upd::notesFor(both, "de") == "New: export");  // no German part: English
  const QString ruOnly = "<!-- lang:ru -->\nТолько русский";
  CHECK(upd::notesFor(ruOnly, "en") == "Только русский");  // no English either: the first part
  CHECK(upd::notesFor("Plain notes", "en") == "Plain notes");  // an old release without parts: whole
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  int ran = 0;
  for (const TestCase& t : testRegistry()) {
    const int before = testFailures();
    std::printf("[ RUN  ] %s\n", t.name);
    t.fn();
    std::printf("[ %s ] %s\n", testFailures() == before ? " OK " : "FAIL", t.name);
    ++ran;
  }
  std::printf("%d tests, %d failed check(s)\n", ran, testFailures());
  return testFailures() ? 1 : 0;
}
