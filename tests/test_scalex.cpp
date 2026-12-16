// Tests of the ScaleX sending rules that need no network: what a printer entry says, upload names, the warehouse
// composition matching and the temporary send folder. The JSON shapes are those of ScaleX LAN Manager's API.
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cstdio>

#include "ScaleXCore.h"
#include "Lang.h"
#include "test_main.h"

namespace {

QJsonObject json(const char* text) { return QJsonDocument::fromJson(text).object(); }

QJsonObject printer(int currentStatus, int printStatus, const char* text, bool online = true) {
  return QJsonObject{{"id", "p1"},
                     {"displayName", "16K No01"},
                     {"model", "Saturn 4 Ultra 16K"},
                     {"currentIp", "192.168.1.101"},
                     {"status", QJsonObject{{"online", online},
                                            {"currentStatus", currentStatus},
                                            {"printStatus", printStatus},
                                            {"printStatusText", text},
                                            {"remainingMemory", 477626368.0}}}};
}

QJsonObject component(const char* id, const char* code, const char* name, const char* ctx = "warehouse",
                      bool deleted = false) {
  QJsonObject c{{"id", id}, {"code", code}, {"name", name}, {"warehouseContext", ctx}};
  c["deletedAt"] = deleted ? QJsonValue("2026-10-01T00:00:00Z") : QJsonValue();
  return c;
}

}  // namespace

// The shapes of GET /api/access/me (the second one is what ScaleX answered a new device on 2026-11-25).
TEST(device_access) {
  using sx::Access;
  CHECK(sx::accessState(json(R"({"enabled": false, "device": null})")) == Access::Open);
  CHECK(sx::accessState(json(R"({"enabled": true, "setupRequired": false, "device": null, "profiles": {}})")) == Access::NotRequested);
  CHECK(sx::accessState(json(R"({"enabled": true, "device": {"name": "PC", "role": "pending", "sections": []}})")) == Access::Pending);
  CHECK(sx::accessState(json(R"({"enabled": true, "device": {"name": "PC", "role": "revoked", "sections": []}})")) == Access::Revoked);
  CHECK(sx::accessState(json(R"({"enabled": true, "device": {"name": "PC", "role": "operator", "sections": ["printers"]}})")) == Access::Granted);
}

TEST(printer_states) {
  CHECK(!sx::isBusy(printer(0, 9, "complete")));
  CHECK(sx::isBusy(printer(1, 3, "exposing")));
  CHECK(sx::isBusy(printer(2, 0, "printing")));  // the text alone
  CHECK(sx::isOnline(printer(0, 0, "idle")) && !sx::isOnline(printer(0, 0, "idle", false)));
  // an unfinished upload makes an idle printer busy
  QJsonObject p = printer(0, 0, "idle");
  p["upload"] = QJsonObject{{"done", false}};
  CHECK(sx::isUploading(p) && sx::isBusy(p));
  p["upload"] = QJsonObject{{"done", true}};
  CHECK(!sx::isUploading(p) && !sx::isBusy(p));
  // numbers as strings, as some firmware reports them
  CHECK(sx::isBusy(json(R"({"status": {"currentStatus": "1", "printStatus": "2"}})")));
  CHECK(sx::printerName(p) == "16K No01" && sx::printerIp(p) == "192.168.1.101");
}

TEST(machine_match_is_a_suffix_match) {
  const QJsonObject p = printer(0, 0, "idle");
  CHECK(sx::matchesMachine(p, "ELEGOO Saturn 4 Ultra 16K"));
  CHECK(!sx::matchesMachine(p, "ELEGOO Saturn 4 Ultra"));
  CHECK(sx::matchesMachine(p, ""));  // nothing known about the file: everything fits
  CHECK(sx::matchesMachine(json(R"({"id": "x"})"), "ELEGOO Jupiter 2"));  // a printer without a model is never hidden
}

TEST(memory_fit) {
  const QJsonObject p = printer(0, 0, "idle");  // 455.5 MB free
  sx::MemoryFit f = sx::memoryFit(p, 100LL * 1024 * 1024);
  CHECK(f.known && f.fits && f.text.contains(QString::fromUtf8("свободно 456 МБ")));
  f = sx::memoryFit(p, 900LL * 1024 * 1024);
  CHECK(f.known && !f.fits && f.text.contains(QString::fromUtf8("нужно 900 МБ")));
  CHECK(!sx::memoryFit(json(R"({"status": {}})"), 10).known);  // not reported: say nothing
}

TEST(recommendations) {
  const QJsonObject p = json(R"({"recommendedNormalExposure": 2.8, "recommendedBottomExposure": 41.0,
                                 "recommendedBottomLayers": 4})");
  CHECK(sx::hasRecommendations(p));
  CHECK(sx::recommendationSummary(p) == QString::fromUtf8("обычная 2.8 с, нижняя 41 с, нижних слоёв: 4"));
  const QJsonObject patch = sx::recommendationPatch(p);
  CHECK(patch.value("normalExposure").toDouble() == 2.8 && patch.value("bottomLayers").toInt() == 4);
  const QJsonObject none = json(R"({"recommendedNormalExposure": null, "recommendedBottomExposure": ""})");
  CHECK(!sx::hasRecommendations(none) && sx::recommendationPatch(none).isEmpty());
}

TEST(upload_names) {
  CHECK(sx::sanitizeUploadName("WW-35001* x5.ctb") == "WW-35001_ x5.ctb");
  CHECK(sx::sanitizeUploadName("a/b\\c:d?.goo") == "a_b_c_d_.goo");
  CHECK(sx::sanitizeUploadName("plate. ") == "plate");
  // the offered name: the model, no printer prefix; without models the file less slm_chitu_send's "_<8 hex>" tail
  const QString temp = "C:/tmp/rs-send-1/ELEGOO Saturn 4 Ultra 16K WW-35021W_L_A.ctb";
  CHECK(sx::defaultUploadName({"WW-35021W_L_A.stl", "WW-35021W_L_A.stl"}, temp) == "WW-35021W_L_A.ctb");
  CHECK(sx::defaultUploadName({"WW-35001*.stl"}, "plate.goo") == "WW-35001_.goo");
  CHECK(sx::defaultUploadName({}, "C:/x/Box F x8_1a2b3c4d.ctb") == "Box F x8.ctb");
  CHECK(sx::defaultUploadName({}, "C:/x/WW-35042.ctb") == "WW-35042.ctb");
}

TEST(composition_matching) {
  const QVector<QJsonObject> comps = {
      component("c1", "WW-35033W:RA", "WW-35033_W_R_A"),
      component("c2", "WM-24001W:LA", "WM-24001W L A"),
      component("c3", "BOX-1", "Box (17,18)", "orders"),
      component("c4", "BOX-2", "Box (17,18)", "orders"),             // same name, another article
      component("c5", "OLD-1", "WM-24001W L A", "warehouse", true),  // deleted: never matches
  };
  const QStringList models = {"WW-35033 _W_R_A.stl", "ww-35033_w_r_a.STL", "WM-24001W L A.stl",
                              "Box (17,18).stl",     "Box (17,18).stl",    "Unknown part.stl"};
  const sx::Composition c = sx::matchComposition(models, comps);
  CHECK(c.matched.size() == 2);
  CHECK(c.matched[0].first.value("id").toString() == "c1" && c.matched[0].second == 2);  // spaces and case ignored
  CHECK(c.matched[1].first.value("id").toString() == "c2" && c.matched[1].second == 1);  // the deleted twin is ignored
  CHECK(c.ambiguous.size() == 1 && c.ambiguous[0].candidates.size() == 2 && c.ambiguous[0].quantity == 2);
  CHECK(c.unmatched == QStringList{"Unknown part.stl"});
  CHECK(sx::componentLabel(comps[0]) == QString::fromUtf8("WW-35033_W_R_A (арт. WW-35033W:RA)"));
  CHECK(sx::componentLabel(comps[2]).endsWith(QString::fromUtf8("[склад заказов]")));
}

TEST(unmatched_summary_and_hints) {
  const auto groups = sx::summarizeUnmatched({"WW-35001_W_L_B.stl", "WW-35001_W_L_A.stl", "WW-35041 x.stl", "plain.stl"});
  CHECK(groups.size() == 3 && groups[0].first == "WW-35001" && groups[0].second == 2);
  // the typical typo: the same number under another letter prefix
  const QStringList hints = sx::similarComponents("WW-35042_L_A.stl", {component("a", "WM-35042:LA", "WM-35042_L_A")});
  CHECK(hints.contains("WM-35042_L_A"));
  CHECK(sx::similarComponents("Totally different.stl", {component("a", "WM-35042:LA", "WM-35042_L_A")}).isEmpty());
}

TEST(address_and_temp_folder) {
  QTemporaryDir dir;
  qputenv("RS_SETTINGS_FILE", (dir.path() + "/settings.ini").toLocal8Bit());  // never the user's registry
  sx::Address a = sx::loadAddress();
  CHECK(a.host == "192.168.0.114" && a.port == 8081);  // the farm's ScaleX unless set otherwise
  a.host = "scalex.local";
  a.port = 8082;
  sx::saveAddress(a);
  CHECK(sx::loadAddress().host == "scalex.local" && sx::loadAddress().base() == "http://scalex.local:8082");
  CHECK(sx::validateAddress("192.168.0.114", 8081).isEmpty() && !sx::validateAddress("bad host", 1).isEmpty());

  qputenv("TMP", dir.path().toLocal8Bit());
  qputenv("TEMP", dir.path().toLocal8Bit());
  qputenv("TMPDIR", dir.path().toLocal8Bit());
  const QString folder = sx::newTempFolder();
  CHECK(QDir(folder).exists() && folder.startsWith(QDir::cleanPath(dir.path()), Qt::CaseInsensitive));
  CHECK(sx::isTempFile(folder + "/plate.ctb") && !sx::isTempFile(QDir::homePath() + "/plate.ctb"));
  CHECK(sx::removeOldTempFolders(24) == 0 && QDir(folder).exists());  // fresh folders stay
  CHECK(sx::removeOldTempFolders(-1) == 1 && !QDir(folder).exists());
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  lang::load("ru", RS_DATA_DIR "/lang");  // the checks compare with the Russian texts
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
