// Tests of the persistent application state: the printer list read from files, print profiles per printer,
// printer edits shared by all profiles, custom printers. Everything runs on temporary folders and an INI file
// instead of the registry, so the user's real settings are never touched.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

#include "AppState.h"
#include "Settings.h"
#include "Lang.h"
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
  CHECK(s.shipped.entries().size() == 3 && s.catalog.entries().size() == 3 + s.imported.entries().size());
  CHECK(!s.printerId.empty() && s.catalog.find(s.printerId));
  CHECK(s.myPrinters == QStringList{QString::fromStdString(s.printerId)});  // a first run: the chosen printer only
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

TEST(saved_printers_get_the_corrected_image_flip_once) {
  Sandbox sb;
  QDir().mkpath(sb.dir.path() + "/user");
  QFile f(sb.dir.path() + "/user/printers.json");
  CHECK(f.open(QIODevice::WriteOnly));
  // a copy saved before the correction, one flipped by hand, and a printer whose shipped entry has no flip
  f.write(R"({"printers":[
    {"id":"elegoo-saturn-4-ultra-16k","name":"S16","machineType":"ELEGOO Saturn 4 Ultra 16K","format":"ctb5","resolution":[15120,6230],
     "size":[211.68,118.37,220],"partitions":1,"pixelBits":7,"flip":[false,false]},
    {"id":"elegoo-saturn-4-ultra","name":"S12","machineType":"ELEGOO Saturn 4 Ultra","format":"ctb5","resolution":[11520,5120],
     "size":[218.88,122.88,220],"partitions":1,"pixelBits":7,"flip":[true,true]},
    {"id":"elegoo-jupiter-2","name":"J2","machineType":"ELEGOO Jupiter 2","format":"goo5.1","resolution":[15120,6230],
     "size":[302.4,161.98,300],"partitions":2,"pixelBits":3,"flip":[false,false]}]})");
  f.close();
  AppState s;
  s.load();
  const rs::PrinterProfile& s16 = s.catalog.find("elegoo-saturn-4-ultra-16k")->printer;
  CHECK(!s16.flipImageX && s16.flipImageY);
  const rs::PrinterProfile& hand = s.catalog.find("elegoo-saturn-4-ultra")->printer;
  CHECK(hand.flipImageX && hand.flipImageY);
  CHECK(!s.catalog.find("elegoo-jupiter-2")->printer.flipImageX);

  // only once: turning it off afterwards stays off
  s.selectPrinter("elegoo-saturn-4-ultra-16k");
  s.printer.flipImageY = false;
  s.saveCurrentPrinter();
  AppState again;
  again.load();
  CHECK(!again.catalog.find("elegoo-saturn-4-ultra-16k")->printer.flipImageY);
}

// Copies saved after the second correction carry the columns flipped (flip [true, false]); they take the rows flip once.
TEST(saved_printers_move_the_flip_from_columns_to_rows_once) {
  Sandbox sb;
  QDir().mkpath(sb.dir.path() + "/user");
  QFile f(sb.dir.path() + "/user/printers.json");
  CHECK(f.open(QIODevice::WriteOnly));
  f.write(R"({"printers":[
    {"id":"elegoo-saturn-4-ultra-16k","name":"S16","machineType":"ELEGOO Saturn 4 Ultra 16K","format":"ctb5","resolution":[15120,6230],
     "size":[211.68,118.37,220],"partitions":1,"pixelBits":7,"flip":[true,false]},
    {"id":"my-saturn","name":"Mine","machineType":"ELEGOO Saturn 4 Ultra","format":"ctb5","resolution":[11520,5120],
     "size":[218.88,122.88,220],"partitions":1,"pixelBits":7,"flip":[true,false]},
    {"id":"other","name":"Other","machineType":"Acme One","format":"ctb5","resolution":[1000,500],
     "size":[100,50,80],"partitions":1,"pixelBits":7,"flip":[true,false]}]})");
  f.close();
  AppState s;
  s.load();
  for (const char* id : {"elegoo-saturn-4-ultra-16k", "my-saturn"}) {
    const rs::PrinterProfile& p = s.catalog.find(id)->printer;
    CHECK(!p.flipImageX && p.flipImageY);
  }
  const rs::PrinterProfile& other = s.catalog.find("other")->printer;  // not a Saturn: left as it is
  CHECK(other.flipImageX && !other.flipImageY);

  s.selectPrinter("my-saturn");  // a choice made afterwards stays
  s.printer.flipImageX = true;
  s.printer.flipImageY = false;
  s.saveCurrentPrinter();
  AppState again;
  again.load();
  CHECK(again.catalog.find("my-saturn")->printer.flipImageX && !again.catalog.find("my-saturn")->printer.flipImageY);
}

TEST(projector_type_and_build_area_survive_restart) {
  Sandbox sb;
  AppState s;
  s.load();
  s.selectPrinter("elegoo-saturn-4-ultra");
  s.printer.ctb.projectorType = 0;
  s.printer.area = {true, 2.4, 2.4, 2.0, 2.0};
  s.saveCurrentPrinter();
  s.save();
  AppState again;
  again.load();
  const rs::PrinterProfile& p = again.catalog.find("elegoo-saturn-4-ultra")->printer;
  CHECK(p.ctb.projectorType == 0);
  CHECK(p.area.enabled && p.area.left == 2.4 && p.area.right == 2.4 && p.area.back == 2.0 && p.area.front == 2.0);
}

// The printers converted from CHITUBOX ship with the program: nothing is read from an installed CHITUBOX at start.
TEST(chitubox_machines_are_built_in) {
  Sandbox sb;
  AppState s;
  s.load();
  CHECK(s.startupError.isEmpty());
  CHECK(s.imported.entries().size() > 50 && s.importSkipped > 0);
  for (const rs::CatalogEntry& e : s.imported.entries()) {
    CHECK(e.printer.id.rfind("ctbx-", 0) == 0 && s.catalog.find(e.printer.id) && s.isBuiltIn(e.printer.id));
    CHECK(e.printer.machineType != "ELEGOO Saturn 4 Ultra" && e.printer.machineType != "ELEGOO Saturn 4 Ultra 16K");
    CHECK(!s.myPrinters.contains(QString::fromStdString(e.printer.id)));  // in the catalog, not in the tabs by itself
  }
  CHECK(s.myPrinters.size() == 1);
  CHECK(!QFileInfo::exists(sb.dir.path() + "/user/chitubox_printers.json"));  // no cache of a scan any more
}

// --export-chitubox: machine files into the shipped file, which the program then reads.
TEST(chitubox_machines_are_converted_into_the_shipped_file) {
  QTemporaryDir printers;
  QFile::copy(RS_DATA_DIR "/printers/elegoo-saturn-4-ultra.json", printers.path() + "/elegoo-saturn-4-ultra.json");
  Sandbox sb(printers.path().toLocal8Bit());
  const QString mc = sb.dir.path() + "/machinecfg/Acme";
  QDir().mkpath(mc);
  auto write = [&](const QString& name, const char* type, const char* formats) {
    QFile f(mc + "/" + name + ".cfgx");
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(QString(R"j({"printerinfo":{"vendor":"ACME","output_slice_suffixs":"x(%2)",
      "machinetype":{"currentvalue":"%1"},"machinename":{"currentvalue":"%1"},"projecttype":{"currentvalue":1},
      "resolutionx":{"currentvalue":1000},"resolutiony":{"currentvalue":500},"machinewidth":{"currentvalue":100},
      "machinedepth":{"currentvalue":50},"machineheight":{"currentvalue":80}}})j").arg(type, formats).toUtf8());
  };
  write("A1", "ACME One", "*.ctb");
  write("A2", "ACME Two", "*.pwmx");
  write("S4", "ELEGOO Saturn 4 Ultra", "*.ctb");  // the shipped, calibrated entry stays
  QString report;
  CHECK(AppState::exportChituboxMachines({sb.dir.path() + "/machinecfg"}, printers.path() + "/chitubox/machines.json", &report));
  CHECK(report.startsWith("3 files, 1 printers, 1 in other formats, 0 broken"));
  AppState s;
  s.load();
  CHECK(s.imported.entries().size() == 1 && s.importSkipped == 1);
  const rs::CatalogEntry* one = s.catalog.find("ctbx-acme-one");
  CHECK(one && one->printer.vendor == "Acme" && !one->printer.flipImageX && one->printer.flipImageY && one->printer.ctb.projectorType == 1);
  CHECK(s.isBuiltIn("ctbx-acme-one"));
  CHECK(!s.myPrinters.contains("ctbx-acme-one"));  // in the catalog, not in the printer tabs by itself

  // the machine files are not read at start: a new one counts only after the next conversion
  write("A3", "ACME Three", "*.goo");
  AppState again;
  again.load();
  CHECK(again.catalog.find("ctbx-acme-one") && !again.catalog.find("ctbx-acme-three"));
  CHECK(AppState::exportChituboxMachines({sb.dir.path() + "/machinecfg"}, printers.path() + "/chitubox/machines.json", &report));
  AppState third;
  third.load();
  const rs::CatalogEntry* three = third.catalog.find("ctbx-acme-three");
  CHECK(three && three->printer.format == rs::FileFormat::Goo51 && three->printer.mirrorX && !three->printer.flipImageX && !three->printer.flipImageY);
  CHECK(!AppState::exportChituboxMachines({sb.dir.path() + "/nothing"}, sb.dir.path() + "/x.json", &report));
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

// "Общие настройки": the slice file name template and folder.
TEST(output_name_and_folder) {
  Sandbox sb;
  AppState s;
  s.load();
  CHECK(s.outputName("Burrel", 3) == "Burrel");  // the default template: the model name, as before
  const QString printer = QString::fromStdString(s.printer.name);
  CHECK(s.outputName("Burrel", 3, "{model}_{printer}_{models}") == "Burrel_" + printer + "_3");
  CHECK(s.outputName("Burrel", 3, "{model}: {profile}?") == QString::fromUtf8("Burrel_ Стандартный_"));
  CHECK(s.outputName("Burrel", 3, "  ") == "Burrel");  // nothing left: the model name
  appSettings().setValue("output/name", "{models}x {model}");
  CHECK(s.outputName("Burrel", 2) == "2x Burrel");
  s.lastDir = sb.dir.path();
  CHECK(s.outputDir() == sb.dir.path());
  appSettings().setValue("output/dir", "D:/slices");
  CHECK(s.outputDir() == "D:/slices");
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
