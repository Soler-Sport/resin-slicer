// Settings shared by all windows: printer, print and resin profiles (persisted with QSettings).
#pragma once

#include <QString>

#include "rs/profile.h"

struct AppState {
  rs::PrinterProfile printer;
  rs::PrintProfile print;
  rs::ResinProfile resin;
  QString lastDir;

  void load();
  void save() const;
};
