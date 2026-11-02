// Where the program keeps its settings: the registry key "ResinSlicer/ResinSlicer" (QSettings' native place), or
// the INI file named by the RS_SETTINGS_FILE environment variable. The tests set that variable, so they never read
// or wipe the user's real settings (QSettings("org", "app") ignores QSettings::setDefaultFormat()).
#pragma once

#include <QSettings>
#include <QString>

inline QSettings appSettings() {
  const QString file = qEnvironmentVariable("RS_SETTINGS_FILE");
  if (!file.isEmpty()) return QSettings(file, QSettings::IniFormat);
  return QSettings("ResinSlicer", "ResinSlicer");
}
