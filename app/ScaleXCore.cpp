#include "ScaleXCore.h"
#include "Lang.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSettings>
#include <algorithm>

#include "Settings.h"

namespace sx {

namespace {

QString u8(const char* s) { return lang::tr(s); }

// A field of ScaleX's JSON that is a number or a numeric string ("currentStatus": 0 or "0").
qint64 number(const QJsonValue& v, qint64 fallback = 0) {
  if (v.isDouble()) return static_cast<qint64>(v.toDouble());
  bool ok = false;
  const qint64 n = v.toString().toLongLong(&ok);
  return ok ? n : fallback;
}

bool present(const QJsonValue& v) { return !v.isNull() && !v.isUndefined() && !(v.isString() && v.toString().isEmpty()); }

QString text(const QJsonValue& v) {
  if (v.isDouble()) return QString::number(v.toDouble(), 'g', 6);
  return v.toString();
}

QString formatBytes(qint64 n) {
  if (n >= 1024LL * 1024 * 1024) return u8("unit.gb").arg(n / (1024.0 * 1024 * 1024), 0, 'f', 1);
  return u8("unit.mb").arg(n / (1024.0 * 1024), 0, 'f', 0);
}

QString normalizedKey(const QString& s) {
  QString out;
  out.reserve(s.size());
  for (const QChar c : s)
    if (!c.isSpace()) out += c.toLower();
  return out;
}

// The name without its last extension, as Python's os.path.splitext does it.
QString stem(const QString& name) {
  const int dot = name.lastIndexOf('.');
  const int slash = std::max(name.lastIndexOf('/'), name.lastIndexOf('\\'));
  return dot > slash + 1 ? name.left(dot) : name;
}

QString componentId(const QJsonObject& c) { return text(c.value("id")); }

// difflib-like closeness: twice the longest common subsequence over the total length.
double similarity(const QString& a, const QString& b) {
  if (a.isEmpty() && b.isEmpty()) return 1.0;
  QVector<int> prev(b.size() + 1, 0), cur(b.size() + 1, 0);
  for (int i = 1; i <= a.size(); ++i) {
    for (int j = 1; j <= b.size(); ++j)
      cur[j] = a[i - 1] == b[j - 1] ? prev[j - 1] + 1 : std::max(prev[j], cur[j - 1]);
    std::swap(prev, cur);
  }
  return 2.0 * prev[b.size()] / (a.size() + b.size());
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- manager

Manager manager() {
  const QString id = appSettings().value("send/manager").toString();
  return id == "none" ? Manager::None : id == "chitu" ? Manager::Chitu : Manager::Own;
}

void setManager(Manager m) {
  appSettings().setValue("send/manager", m == Manager::None ? "none" : m == Manager::Chitu ? "chitu" : "own");
}

bool managerWindow() { return appSettings().value("send/window").toString() == "manager"; }

void setManagerWindow(bool on) { appSettings().setValue("send/window", on ? "manager" : "builtin"); }

// ---------------------------------------------------------------------------------------------------- address

Address loadAddress() {
  const QSettings q = appSettings();
  Address a;
  const QString host = q.value("scalex/host").toString().trimmed();
  const int port = q.value("scalex/port", 0).toInt();
  if (!host.isEmpty()) a.host = host;
  if (port > 0) a.port = port;
  return a;
}

void saveAddress(const Address& a) {
  QSettings q = appSettings();
  q.setValue("scalex/host", a.host.trimmed());
  q.setValue("scalex/port", a.port);
}

QString validateAddress(const QString& host, int port) {
  static const QRegularExpression re("^[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?$");
  if (!re.match(host.trimmed()).hasMatch()) return u8("scalex.badHost");
  if (port < 1 || port > 65535) return u8("scalex.badPort");
  return {};
}

// ---------------------------------------------------------------------------------------------------- device access

Access accessState(const QJsonObject& me) {
  if (!me.value("enabled").toBool()) return Access::Open;
  const QJsonObject d = me.value("device").toObject();
  if (d.isEmpty()) return Access::NotRequested;
  if (!d.value("sections").toArray().isEmpty()) return Access::Granted;
  return d.value("role").toString() == QLatin1String("revoked") ? Access::Revoked : Access::Pending;
}

// ---------------------------------------------------------------------------------------------------- printers

QString printerId(const QJsonObject& p) { return text(p.value("id")); }

QString printerName(const QJsonObject& p) {
  for (const char* k : {"displayName", "name", "liveName"})
    if (present(p.value(k))) return text(p.value(k));
  return printerId(p);
}

QString printerModel(const QJsonObject& p) {
  return (present(p.value("model")) ? p.value("model") : p.value("machineModel")).toString().trimmed();
}

QString printerIp(const QJsonObject& p) {
  return (present(p.value("currentIp")) ? p.value("currentIp") : p.value("ipAddress")).toString();
}

bool isOnline(const QJsonObject& p) { return p.value("status").toObject().value("online").toBool(false); }

bool isUploading(const QJsonObject& p) {
  const QJsonObject u = p.value("upload").toObject();
  if (u.isEmpty()) return false;
  return !(u.value("done").toBool() || u.value("cancelled").toBool());
}

bool isBusy(const QJsonObject& p) {
  if (isUploading(p)) return true;
  const QJsonObject s = p.value("status").toObject();
  const qint64 current = number(s.value("currentStatus"));
  const qint64 print = number(s.value("printStatus"));
  const QString t = s.value("printStatusText").toString().toLower();
  static const QStringList idle = {"idle", "stopped", "complete", "completed"};
  static const QStringList busy = {"preparing", "homing", "lifting", "exposing", "printing", "pausing", "paused", "stopping"};
  if (current == 0 || print == 8 || print == 9 || idle.contains(t)) return false;
  return current == 1 || (print >= 1 && print <= 7) || busy.contains(t);
}

bool matchesMachine(const QJsonObject& p, const QString& machine) {
  if (machine.trimmed().isEmpty()) return true;
  const QString model = printerModel(p);
  if (model.isEmpty()) return true;
  return machine.trimmed().endsWith(model, Qt::CaseInsensitive);
}

MemoryFit memoryFit(const QJsonObject& p, qint64 fileSize) {
  MemoryFit f;
  const QJsonValue v = p.value("status").toObject().value("remainingMemory");
  if (fileSize < 0 || !present(v)) return f;
  const qint64 remaining = number(v, -1);
  if (remaining < 0) return f;
  f.known = true;
  f.fits = remaining >= fileSize;
  f.text = f.fits ? u8("scalex.fits").arg(formatBytes(remaining))
                  : u8("scalex.noSpace").arg(formatBytes(fileSize), formatBytes(remaining));
  return f;
}

bool hasRecommendations(const QJsonObject& p) {
  return present(p.value("recommendedNormalExposure")) || present(p.value("recommendedBottomExposure")) ||
         present(p.value("recommendedBottomLayers"));
}

QString recommendationSummary(const QJsonObject& p) {
  QStringList parts;
  if (present(p.value("recommendedNormalExposure")))
    parts << u8("scalex.normalExposure").arg(text(p.value("recommendedNormalExposure")));
  if (present(p.value("recommendedBottomExposure")))
    parts << u8("scalex.bottomExposure").arg(text(p.value("recommendedBottomExposure")));
  if (present(p.value("recommendedBottomLayers")))
    parts << u8("scalex.bottomLayers").arg(text(p.value("recommendedBottomLayers")));
  return parts.join(", ");
}

QJsonObject recommendationPatch(const QJsonObject& p) {
  QJsonObject patch;
  if (present(p.value("recommendedNormalExposure"))) patch["normalExposure"] = p.value("recommendedNormalExposure");
  if (present(p.value("recommendedBottomExposure"))) patch["bottomExposure"] = p.value("recommendedBottomExposure");
  if (present(p.value("recommendedBottomLayers"))) patch["bottomLayers"] = p.value("recommendedBottomLayers");
  return patch;
}

QString sanitizeUploadName(const QString& name) {
  static const QRegularExpression bad(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
  QString cleaned = QString(name).replace(bad, "_").trimmed();
  QString stripped = cleaned;
  while (!stripped.isEmpty() && (stripped.endsWith('.') || stripped.endsWith(' '))) stripped.chop(1);
  return stripped.isEmpty() ? cleaned : stripped;
}

QString defaultUploadName(const QStringList& modelFiles, const QString& sliceFile) {
  static const QRegularExpression hexTail(QStringLiteral("_[0-9a-fA-F]{8}$"));
  const QFileInfo slice(sliceFile);
  QString stem = modelFiles.isEmpty() ? QString() : QFileInfo(modelFiles.first()).completeBaseName();
  if (stem.trimmed().isEmpty()) {
    stem = slice.completeBaseName();
    const QString cut = QString(stem).remove(hexTail);
    if (!cut.isEmpty()) stem = cut;
  }
  const QString ext = slice.suffix();
  return sanitizeUploadName(ext.isEmpty() ? stem : stem + "." + ext);
}

// ---------------------------------------------------------------------------------------------------- composition

Composition matchComposition(const QStringList& modelNames, const QVector<QJsonObject>& components) {
  QHash<QString, QVector<QJsonObject>> byKey;
  for (const QJsonObject& c : components) {
    if (present(c.value("deletedAt"))) continue;  // ScaleX answers 404 to soft-deleted components
    for (const char* field : {"code", "name"}) {
      const QString key = normalizedKey(c.value(field).toString());
      if (key.isEmpty()) continue;
      QVector<QJsonObject>& group = byKey[key];
      if (std::none_of(group.begin(), group.end(), [&](const QJsonObject& e) { return componentId(e) == componentId(c); }))
        group.append(c);
    }
  }

  Composition out;
  QStringList order;           // component ids in order of first appearance
  QHash<QString, int> counts;  // id -> copies
  QHash<QString, QJsonObject> byId;
  QHash<QString, int> ambiguousAt;  // normalized stem -> index in out.ambiguous
  for (const QString& name : modelNames) {
    const QString key = normalizedKey(stem(name));
    const auto it = byKey.constFind(key);
    if (it == byKey.constEnd()) {
      out.unmatched << name;
    } else if (it->size() == 1) {
      const QString id = componentId(it->first());
      if (!counts.contains(id)) {
        order << id;
        byId[id] = it->first();
      }
      ++counts[id];
    } else {
      if (!ambiguousAt.contains(key)) {
        ambiguousAt[key] = out.ambiguous.size();
        out.ambiguous.append({name, *it, 0});
      }
      ++out.ambiguous[ambiguousAt[key]].quantity;
    }
  }
  for (const QString& id : order) out.matched.append({byId[id], counts[id]});
  return out;
}

QString componentLabel(const QJsonObject& c) {
  const QString name = c.value("name").toString(), code = c.value("code").toString();
  QString label;
  if (!name.isEmpty() && !code.isEmpty() && name != code) label = u8("scalex.component").arg(name, code);
  else if (!name.isEmpty()) label = name;
  else if (!code.isEmpty()) label = code;
  else label = componentId(c).isEmpty() ? QStringLiteral("?") : componentId(c);
  if (c.value("warehouseContext").toString() == "orders") label += u8("scalex.ordersWarehouse");
  return label;
}

QVector<std::pair<QString, int>> summarizeUnmatched(const QStringList& names) {
  static const QRegularExpression article("^[A-Za-z]{1,4}-?\\d{3,}");
  QStringList order;
  QHash<QString, int> counts;
  for (const QString& n : names) {
    const QRegularExpressionMatch m = article.match(n);
    const QString key = m.hasMatch() ? m.captured(0) : stem(n);
    if (!counts.contains(key)) order << key;
    ++counts[key];
  }
  QVector<std::pair<QString, int>> out;
  for (const QString& k : order) out.append({k, counts[k]});
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    return a.second != b.second ? a.second > b.second : a.first < b.first;
  });
  return out;
}

QStringList similarComponents(const QString& modelName, const QVector<QJsonObject>& components) {
  QStringList keys;
  QHash<QString, QString> labels;
  for (const QJsonObject& c : components) {
    if (present(c.value("deletedAt"))) continue;
    for (const char* field : {"code", "name"}) {
      const QString label = c.value(field).toString();
      const QString key = normalizedKey(label);
      if (!key.isEmpty() && !labels.contains(key)) {
        labels[key] = label;
        keys << key;
      }
    }
  }
  static const QRegularExpression prefix("^[a-z]+-?");
  auto tail = [](QString k) { return k.remove(prefix); };
  const QString s = normalizedKey(stem(modelName));
  QStringList close;
  if (tail(s).size() >= 5)
    for (const QString& k : keys)
      if (k != s && tail(k) == tail(s)) close << k;
  QVector<std::pair<double, QString>> scored;
  for (const QString& k : keys) {
    const double r = similarity(s, k);
    if (r >= 0.85 && !close.contains(k)) scored.append({r, k});
  }
  std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (int i = 0; i < scored.size() && i < 3; ++i) close << scored[i].second;
  QStringList out;
  for (int i = 0; i < close.size() && i < 3; ++i) out << labels[close[i]];
  return out;
}

QString compositionText(const Composition& c, const QVector<QJsonObject>& components, QString* tip) {
  QStringList parts;
  if (!c.matched.isEmpty()) {
    QStringList items;
    for (const auto& [part, n] : c.matched) items << QString::fromUtf8("%1 ×%2").arg(componentLabel(part)).arg(n);
    parts << lang::tr("scalex.composition") + items.join(", ");
  } else if (c.ambiguous.isEmpty()) {
    parts << lang::tr("scalex.compositionNone");
  }
  if (!c.ambiguous.isEmpty())
    parts << lang::tr("scalex.sameNames").arg(c.ambiguous.size());
  if (!c.unmatched.isEmpty()) {
    QStringList shown, distinct;
    for (const QString& n : c.unmatched)
      if (!distinct.contains(n)) distinct << n;
    for (const QString& n : distinct) {
      const int copies = static_cast<int>(c.unmatched.count(n));
      QString item = copies == 1 ? n : QString::fromUtf8("%1 ×%2").arg(n).arg(copies);
      const QStringList similar = similarComponents(n, components);
      if (!similar.isEmpty()) item += lang::tr("scalex.similar").arg(similar.join(" / "));
      shown << item;
    }
    const QString detail = lang::tr("scalex.noMatch").arg(c.unmatched.size()).arg(shown.join(", "));
    if (distinct.size() > 3) {  // a whole plate of unknown parts: by article, the details in the tool tip
      QStringList groups;
      for (const auto& [article, n] : summarizeUnmatched(c.unmatched)) groups << QString::fromUtf8("%1 ×%2").arg(article).arg(n);
      parts << lang::tr("scalex.noMatchMore")
                   .arg(c.unmatched.size())
                   .arg(groups.join(", "));
      if (tip) *tip = detail;
    } else {
      parts << detail;
    }
  }
  return parts.join('\n');
}

QJsonObject compositionForSite(const QStringList& modelNames, const QVector<QJsonObject>& components) {
  QJsonObject out;
  for (const char* context : {"warehouse", "orders"}) {
    QVector<QJsonObject> own;
    for (const QJsonObject& c : components)
      if (c.value("warehouseContext").toString() == QLatin1String(context)) own.append(c);
    const Composition c = matchComposition(modelNames, own);
    QJsonObject counts;
    for (const auto& [part, n] : c.matched) counts[componentId(part)] = n;
    QString text = compositionText(c, own);
    for (const Ambiguous& a : c.ambiguous) {  // the articles to choose from
      QStringList labels;
      for (const QJsonObject& part : a.candidates) labels << componentLabel(part);
      text += QString::fromUtf8("\n%1 ×%2: %3").arg(a.model).arg(a.quantity).arg(labels.join(" / "));
    }
    out[context] = QJsonObject{{"counts", counts},
                               {"found", !c.matched.isEmpty() || !c.ambiguous.isEmpty()},
                               {"complete", !c.matched.isEmpty() && c.ambiguous.isEmpty() && c.unmatched.isEmpty()},
                               {"text", text}};
  }
  return out;
}

// ---------------------------------------------------------------------------------------------------- temp files

QString tempRoot() { return QDir::cleanPath(QDir::tempPath() + "/ResinSlicer/send"); }

QString newTempFolder() {
  const QString base = tempRoot() + "/" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss-zzz");
  QString dir = base;
  for (int i = 2; QFileInfo::exists(dir); ++i) dir = base + QString("-%1").arg(i);
  QDir().mkpath(dir);
  return dir;
}

bool isTempFile(const QString& path) {
  const QString p = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
  return p.startsWith(tempRoot() + "/", Qt::CaseInsensitive);
}

int removeOldTempFolders(int hours) {
  const QDateTime limit = QDateTime::currentDateTime().addSecs(-3600LL * hours);
  int removed = 0;
  for (const QFileInfo& fi : QDir(tempRoot()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
    if (fi.lastModified() < limit && QDir(fi.absoluteFilePath()).removeRecursively()) ++removed;
  return removed;
}

}  // namespace sx
