// Logic of sending to ScaleX LAN Manager that needs no window and no network: the server address, what a
// printer entry of GET /api/printers says (online, busy, fits the file, recommended exposure), file names the
// server can store, the warehouse composition matching and the temporary folder of the files sliced for sending.
// Ported from slm_chitu_send (chitu_send/printers.py, sender.py, composition.py), the same rules.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <utility>

namespace sx {

// ---------------------------------------------------------------------------------------------------- manager
// What the send button hands a slice to (Общие настройки, "send/manager"): nothing, CHITUBOX's ChituManager, or the
// farm's own server, ScaleX LAN Manager (the default).
enum class Manager { None, Chitu, Own };
Manager manager();
void setManager(Manager m);
// With the own manager ("send/window"): the send window of its site, in the Manager tab, instead of the slicer's.
bool managerWindow();
void setManagerWindow(bool on);

// ---------------------------------------------------------------------------------------------------- address
struct Address {
  QString host = QStringLiteral("192.168.0.114");
  int port = 8081;
  QString base() const { return QStringLiteral("http://%1:%2").arg(host).arg(port); }
};
Address loadAddress();  // QSettings "scalex/host", "scalex/port"; defaults above
void saveAddress(const Address& a);
// Empty string = fine, otherwise the reason.
QString validateAddress(const QString& host, int port);

// ---------------------------------------------------------------------------------------------------- device access
// ScaleX answers 403 "device_access_denied" to a device its administrator has not let in. A device asks with
// POST /api/access/enroll {"name"} and learns its state from GET /api/access/me (ScaleX's own device-access.js).
enum class Access { Open, NotRequested, Pending, Granted, Revoked };
// Open: the server checks no devices. Granted: the administrator gave the device at least one section.
Access accessState(const QJsonObject& me);

// ---------------------------------------------------------------------------------------------------- printers
QString printerId(const QJsonObject& p);
QString printerName(const QJsonObject& p);
QString printerModel(const QJsonObject& p);
QString printerIp(const QJsonObject& p);
bool isOnline(const QJsonObject& p);
// ScaleX still has an unfinished upload to this printer (its print status can read "idle" the whole time).
bool isUploading(const QJsonObject& p);
// Printing or receiving a file (mirrors ScaleX's own isPrinterPrintingStatus()).
bool isBusy(const QJsonObject& p);
// Suffix match of the printer model against the machine the file was sliced for: "ELEGOO Saturn 4 Ultra 16K"
// fits "Saturn 4 Ultra 16K" but not "Saturn 4 Ultra". A printer without a model is never hidden.
bool matchesMachine(const QJsonObject& p, const QString& machine);

struct MemoryFit {
  bool known = false;  // the printer reports no free space: say nothing
  bool fits = true;
  QString text;
};
MemoryFit memoryFit(const QJsonObject& p, qint64 fileSize);

bool hasRecommendations(const QJsonObject& p);
QString recommendationSummary(const QJsonObject& p);  // "обычная 2.8 с, нижняя 41 с, нижних слоёв: 4"
// The fields ScaleX's own "apply recommendations" box sends to /api/ctb/patch-and-upload.
QJsonObject recommendationPatch(const QJsonObject& p);

// File name as ScaleX can store it: characters Windows forbids become "_" (ScaleX answers HTTP 500 to them).
QString sanitizeUploadName(const QString& name);
// The name offered for a slice: the first model's name with the slice's extension ("WW-35021W_L_A.ctb"), no printer
// prefix; without models, the file's own name less a "_<8 hex>" uniqueness tail (slm_chitu_send's display name).
QString defaultUploadName(const QStringList& modelFiles, const QString& sliceFile);

// ---------------------------------------------------------------------------------------------------- composition
// Warehouse components come from two ScaleX warehouses ("warehouse" and "orders", the X-Warehouse-Context
// header); each component object carries the context it came from in "warehouseContext".
struct Ambiguous {
  QString model;                    // one of the plate's file names
  QVector<QJsonObject> candidates;  // several live components share that name
  int quantity = 0;
};
struct Composition {
  QVector<std::pair<QJsonObject, int>> matched;  // component, copies on the plate
  QVector<Ambiguous> ambiguous;
  QStringList unmatched;  // file names with no component at all (one entry per copy)
};
// Exact match (case and whitespace ignored, extension stripped) of each file name against a component's code or
// name; soft-deleted components never match.
Composition matchComposition(const QStringList& modelNames, const QVector<QJsonObject>& components);
QString componentLabel(const QJsonObject& c);  // "name (арт. code)", "[склад заказов]" for the orders warehouse
// [(article, copies)] of the unmatched names, biggest group first: "WW-35001 ×14" instead of 14 file names.
QVector<std::pair<QString, int>> summarizeUnmatched(const QStringList& names);
// Display-only "similar components" for an unmatched name (same number with another letter prefix first, then
// close spellings), at most three labels. Never used to assign anything.
QStringList similarComponents(const QString& modelName, const QVector<QJsonObject>& components);
// What was found, in words; `tip` gets the full list when the text has it shortened.
QString compositionText(const Composition& c, const QVector<QJsonObject>& components, QString* tip = nullptr);
// The same match for the site of the manager, each warehouse on its own, as its own importer has it:
// {"warehouse": {"counts": {component id: copies}, "found": any name known, "complete": nothing left to decide, "text"}, "orders": …}
QJsonObject compositionForSite(const QStringList& modelNames, const QVector<QJsonObject>& components);

// ---------------------------------------------------------------------------------------------------- temp files
// Files sliced only for sending live in "<system temp>/ResinSlicer/send/<stamp>/".
QString tempRoot();
QString newTempFolder();  // created
bool isTempFile(const QString& path);
// Removes send folders older than `hours` (left behind by a crash or a file that was still being uploaded).
constexpr int kTempKeepHours = 24;  // the default of "scalex/tempHours" (Общие настройки)
int removeOldTempFolders(int hours = kTempKeepHours);

}  // namespace sx
