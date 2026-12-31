// Updates of the program from GitHub Releases (UpdateCore.h decides what is newer): the channel and the check at start are
// in the general settings ("update/channel": release or nightly, "update/onStart"). An update found is shown with
// its notes; "Обновить" downloads the file of this package and replaces the program: on Windows a small PowerShell
// script waits for the program to exit, swaps its folder for the new one and starts it again; an AppImage replaces
// its own file; a deb, rpm or pacman install only gets the page to download it from.
#pragma once

#include <QString>
#include <functional>
#include <optional>

#include "UpdateCore.h"

class QObject;
class QWidget;

namespace upd {

bool checkOnStart();  // savedChannel() is in UpdateCore.h
Package thisPackage();

// Asks GitHub (RS_UPDATE_API instead of kApi, RS_UPDATE_DOWNLOADS instead of kDownloads: a test against saved
// answers, a file:// folder works) for a build of `ch` newer than `version` / `rev` / `date` (the commit date of the
// build, empty: unknown; see newerNightly); `done` gets it, nothing, or the error.
void fetch(QObject* ctx, Channel ch, const QString& version, const QString& rev, const QString& date,
           std::function<void(std::optional<Update>, QString error)> done);
// The whole check with its windows; `quiet` says nothing when there is nothing new or no answer (the check at start).
void check(QWidget* parent, Channel ch, bool quiet);

}  // namespace upd
