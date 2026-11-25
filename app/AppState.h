// Settings shared by all windows: the printers the user works with, the selected printer with its (shared)
// parameters, and its named print profiles. Everything is persisted: printer edits as override entries of the
// printer catalog (printers.json), print profiles in profiles.json, small things in QSettings.
#pragma once

#include <QString>
#include <QStringList>
#include <string>
#include <vector>

#include "rs/catalog.h"
#include "rs/profile.h"

struct NamedProfile {
  QString name;
  rs::PrintProfile print;
  rs::ResinProfile resin;
};

// The application data folder (profiles, the user's printers, imported support profiles); RS_USER_DIR moves it.
QString userDataDir();

struct AppState {
  rs::Catalog catalog;  // shipped printers plus the user's own, read from files
  rs::Catalog shipped;  // only what ships in <exe folder>/printers (used to reset a printer to its stock values)
  // Printers converted from CHITUBOX machine files and shipped in <exe folder>/printers/chitubox/machines.json (types
  // the calibrated files lack), and how many CHITUBOX machines take a file format we don't write.
  rs::Catalog imported;
  int importSkipped = 0;
  QString startupError;  // set by load() when the printer files are missing or broken
  std::string printerId;
  rs::PrinterProfile printer;  // shared by all print profiles of this printer
  rs::PrintProfile print;      // the active print profile
  rs::ResinProfile resin;
  QString lastDir;

  std::vector<NamedProfile> profiles;  // print profiles of the current printer, never empty after load()
  int profileIndex = 0;
  QStringList myPrinters;  // ids of the printers shown in the printer tabs

  // Reads the catalog (the files in <exe folder>/printers, or RS_PRINTERS_DIR, plus printers.json next to the
  // program and in the application data folder), the printer list, the saved printer and its print profiles.
  void load();
  // Persists the printer id, the printer list, the active profile (with the current edits) and the profiles.
  void save();
  void saveProfiles() const;  // the profiles of the current printer into profiles.json

  // --- the slice file ("Общие настройки"): its name from the template "output/name" and its folder "output/dir"
  static constexpr const char* kOutputTemplateDefault = "{model}";
  static QString outputTemplate();
  // The template with {model} {printer} {profile} {resin} {models} (models on the plate) {date} {time} filled in,
  // without extension; characters Windows forbids become "_". An empty result falls back to the model name.
  QString outputName(const QString& model, int models, const QString& templ = outputTemplate()) const;
  QString outputDir() const;  // "output/dir", else the last used folder, else the home folder

  // Switches to a catalog printer and loads its print profiles (the first start creates "Стандартный").
  bool selectPrinter(const std::string& id);

  // --- print profiles of the current printer
  void applyProfile(int i);
  int addProfile(const QString& name);  // copy of the active one, becomes active
  bool removeProfile(int i);            // the last profile cannot be removed
  void renameProfile(int i, const QString& name);
  void resetProfile(int i);  // back to the printer's default values
  // index < 0 exports every profile
  bool exportProfiles(const QString& path, int index, QString* err) const;
  int importProfiles(const QString& path, QString* err);  // returns how many were added, -1 on error

  // --- printers
  // Stores the current printer parameters (after an edit) so they survive a restart.
  void saveCurrentPrinter();
  // Back to the built-in values of a catalog printer.
  void resetPrinter(const std::string& id);
  // New custom printer based on a catalog one; returns its id.
  std::string addPrinterFrom(const std::string& baseId, const QString& name);
  void addToMyPrinters(const std::string& id);
  // Takes the printer off the list (a custom printer is deleted for good); false if it is the last one.
  bool removePrinter(const std::string& id);
  static bool isCustomPrinter(const std::string& id);
  // Converts the CHITUBOX machine files under `dirs` (machinecfg/<vendor>/*.cfgx) into the file the program ships
  // (data/printers/chitubox/machines.json); run by hand when CHITUBOX gets new machines, never at start.
  static bool exportChituboxMachines(const QStringList& dirs, const QString& out, QString* report);
  bool isBuiltIn(const std::string& id) const;
};
