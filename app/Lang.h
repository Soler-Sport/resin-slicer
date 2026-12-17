// Interface language. The code holds short keys ("support.mirror.leftRight"), the texts are in <exe folder>/lang:
// one <code>.json per language, {"key": "text", ...}. A key the chosen language lacks is shown in English, and one
// missing there too as the key itself. A language is added by adding its file (README, "Язык интерфейса"). It is chosen
// once at start (main), so windows built later are translated.
#pragma once

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <utility>
#include <vector>

namespace lang {

struct State {
  QString code = "en", dir;
  QHash<QString, QString> map;
};
inline State& state() {
  static State s;
  return s;
}

inline QString code() { return state().code; }

// The texts of one language file; empty when it is missing or broken.
inline QHash<QString, QString> readFile(const QString& path) {
  QHash<QString, QString> map;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return map;
  const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
  for (auto it = o.begin(); it != o.end(); ++it)
    if (it.value().isString()) map.insert(it.key(), it.value().toString());
  return map;
}

// Loads the language `code` from `dir` over the English texts; false (and English) when its file is missing or broken.
inline bool load(const QString& code, const QString& dir) {
  State& s = state();
  s.dir = dir;
  s.code = "en";
  s.map = readFile(dir + "/en.json");
  const QHash<QString, QString> own = readFile(dir + "/" + code + ".json");
  if (own.isEmpty()) return false;
  s.map.insert(own);
  s.code = code;
  return true;
}

// {code, name of the language in itself} of every file in the folder.
inline std::vector<std::pair<QString, QString>> available() {
  std::vector<std::pair<QString, QString>> r;
  for (const QFileInfo& f : QDir(state().dir).entryInfoList({"*.json"}, QDir::Files, QDir::Name | QDir::Reversed))
    r.push_back({f.completeBaseName(), readFile(f.filePath()).value("lang.name", f.completeBaseName())});
  return r;
}

inline QString tr(const QString& key) { return state().map.value(key, key); }
inline QString tr(const char* key) { return tr(QString::fromUtf8(key)); }

}  // namespace lang
