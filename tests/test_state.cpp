// Tests of the persistent application state: the printer list read from files, print profiles per printer,
// printer edits shared by all profiles, custom printers. Everything runs on temporary folders and an INI file
// instead of the registry, so the user's real settings are never touched.
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

#include "AppState.h"
#include "Settings.h"
#include "test_main.h"

namespace {

// One isolated world per test: its own user folder, the shipped printer files of the source tree, an empty INI.
struct Sandbox {
  QTemporaryDir dir;
  Sandbox(const QByteArray& printers = QByteArray(RS_DATA_DIR "/printers")) {
    qputenv("RS_USER_DIR", (dir.path() + "/user").toLocal8Bit());
    qputenv("RS_PRINTERS_DIR", printers);
    // the program's settings go to this sandbox's file: never the user's registry
    qputenv("RS_SETTINGS_FILE", (dir.path() + "/settings.ini").toLocal8Bit());
    appSettings().clear();
  }
};

}  // namespace

TEST(printer_list_comes_from_files) {
  Sandbox sb;
  AppState s;
  s.load();
  CHECK(s.startupError.isEmpty());
  CHECK(s.catalog.entries().size() == 3 && s.shipped.entries().size() == 3);
  CHECK(!s.printerId.empty() && s.catalog.find(s.printerId));
  CHECK(s.myPrinters.size() == 3);
  CHECK(s.profiles.size() == 1 && s.profiles[0].name == QString::fromUtf8("Стандартный"));
  CHECK(s.print.layerHeight > 0 && s.printer.xres > 0);
  // the saved printer is restored
  s.selectPrinter("elegoo-saturn-4-ultra-16k");
  s.save();
  AppState again;
  again.load();
  CHECK(again.printerId == "elegoo-saturn-4-ultra-16k");
}

TEST(missing_printer_folder_is_reported) {
  Sandbox sb(QByteArray("Z:/definitely/not/here"));
  AppState s;
  s.load();
  CHECK(!s.startupError.isEmpty());
  CHECK(s.catalog.entries().empty());
  CHECK(s.profiles.empty());  // nothing to select, but no crash
}

TEST(print_profiles_persist_per_printer) {
  Sandbox sb;
  AppState s;
  s.load();
  const std::string first = s.printerId;
  s.print.exposure = 4.25;
  const int idx = s.addProfile(QString::fromUtf8("Быстрый"));
  CHECK(idx == 1 && s.profileIndex == 1);
  CHECK(s.profiles[0].print.exposure == 4.25);  // the edit made before the copy stays in the first profile
  s.print.exposure = 1.5;
  s.save();

  AppState again;
  again.load();
  CHECK(again.profiles.size() == 2 && again.profileIndex == 1);
  CHECK(again.print.exposure == 1.5 && again.profiles[0].print.exposure == 4.25);
  again.applyProfile(0);
  CHECK(again.print.exposure == 4.25);

  // another printer has its own profile list
  std::string other;
  for (const rs::CatalogEntry& e : again.catalog.entries())
    if (e.printer.id != first) other = e.printer.id;
  CHECK(!other.empty());
  again.selectPrinter(other);
  CHECK(again.profiles.size() == 1);
  again.selectPrinter(first);
  CHECK(again.profiles.size() == 2);

  // rename, reset, remove
  again.renameProfile(1, QString::fromUtf8("Тест"));
  CHECK(again.profiles[1].name == QString::fromUtf8("Тест"));
  again.resetProfile(1);
  CHECK(again.profiles[1].print.exposure == again.catalog.find(first)->print.exposure);
  CHECK(again.removeProfile(1) && again.profiles.size() == 1);
  CHECK(!again.removeProfile(0));  // the last one stays
}

TEST(printer_edits_are_shared_and_survive_restart) {
  Sandbox sb;
  AppState s;
  s.load();
  const std::string id = s.printerId;
  const int xres = s.printer.xres;
  s.addProfile("second");  // two profiles of the same printer
  s.printer.xres = xres - 2;
  s.printer.mirrorY = !s.printer.mirrorY;
  s.saveCurrentPrinter();
  s.save();

  AppState again;
  again.load();
  CHECK(again.printerId == id && again.printer.xres == xres - 2);  // the override entry replaced the shipped one
  CHECK(again.shipped.find(id)->printer.xres == xres);            // the shipped values are still known
  again.applyProfile(0);
  CHECK(again.printer.xres == xres - 2);  // same printer parameters whichever profile is active

  again.resetPrinter(id);
  CHECK(again.printer.xres == xres && again.catalog.find(id)->printer.xres == xres);
  AppState third;
  third.load();
  CHECK(third.printer.xres == xres);  // the override is gone
}

TEST(custom_printers_can_be_added_and_removed) {
  Sandbox sb;
  AppState s;
  s.load();
  const std::string base = s.printerId;
  const std::string id = s.addPrinterFrom(base, QString::fromUtf8("Мой принтер 1"));
  CHECK(AppState::isCustomPrinter(id) && s.catalog.find(id) && s.myPrinters.contains(QString::fromStdString(id)));
  CHECK(s.addPrinterFrom(base, QString::fromUtf8("Мой принтер 1")) != id);  // ids stay unique
  s.save();

  AppState again;
  again.load();
  CHECK(again.catalog.find(id) && again.catalog.find(id)->printer.name == "Мой принтер 1");
  CHECK(!again.isBuiltIn(id) && again.isBuiltIn(base));

  again.selectPrinter(id);
  again.addProfile("p2");
  CHECK(again.removePrinter(id));
  CHECK(!again.catalog.find(id));
  AppState last;
  last.load();
  CHECK(!last.catalog.find(id));

  // a built-in printer leaves the list but stays in the catalog; the last one cannot be removed
  AppState t;
  t.load();
  const std::string keep = t.myPrinters.first().toStdString();
  while (t.myPrinters.size() > 1) CHECK(t.removePrinter(t.myPrinters.last().toStdString()));
  CHECK(!t.removePrinter(keep));
  CHECK(t.catalog.entries().size() >= 3);
}

TEST(profiles_export_and_import) {
  Sandbox sb;
  AppState s;
  s.load();
  s.addProfile("A");
  s.print.exposure = 7.0;
  s.addProfile("B");
  const QString file = sb.dir.path() + "/profiles.json";
  QString err;
  CHECK(s.exportProfiles(file, -1, &err));

  AppState t;
  t.load();
  t.selectPrinter(s.printerId);
  const int before = static_cast<int>(t.profiles.size());
  const int n = t.importProfiles(file, &err);
  CHECK(n == static_cast<int>(s.profiles.size()));
  CHECK(static_cast<int>(t.profiles.size()) == before + n);
  // imported names do not clash with existing ones
  for (size_t i = 0; i < t.profiles.size(); ++i)
    for (size_t j = i + 1; j < t.profiles.size(); ++j) CHECK(t.profiles[i].name != t.profiles[j].name);
  CHECK(t.importProfiles(sb.dir.path() + "/missing.json", &err) < 0 && !err.isEmpty());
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
