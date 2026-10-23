// Settings shared by all windows: the selected printer from the catalog plus print and resin
// profiles (persisted with QSettings, one print profile per printer).
#pragma once

#include <QString>
#include <string>

#include "rs/catalog.h"
#include "rs/profile.h"

struct AppState {
  rs::Catalog catalog = rs::Catalog::builtIn();
  std::string printerId = "elegoo-jupiter-2";
  rs::PrinterProfile printer;
  rs::PrintProfile print;
  rs::ResinProfile resin;
  QString lastDir;

  // Reads the catalog (built-in list plus %APPDATA%/ResinSlicer/printers.json if present) and the saved settings.
  void load();
  void save() const;
  // Switches to a catalog printer and takes over its default print and resin profile.
  bool selectPrinter(const std::string& id);
};
