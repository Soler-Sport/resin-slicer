// Interface language. The Russian text in the code is the key: lang::tr returns its translation from
// <exe folder>/lang/<code>.json ({"русский текст": "translation", ...}) or the Russian text itself when the language
// is Russian or the file lacks it. The language is chosen once at start (main), so windows built later are translated.
#pragma once

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

namespace lang {

struct State {
  QString code = "ru";
  QHash<QString, QString> map;
};
inline State& state() {
  static State s;
  return s;
}

inline QString code() { return state().code; }

// Loads the language `code` from `dir`; false (and Russian) when its file is missing or broken.
inline bool load(const QString& code, const QString& dir) {
  State& s = state();
  s.map.clear();
  s.code = "ru";
  if (code == "ru") return true;
  QFile f(dir + "/" + code + ".json");
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) return false;
  const QJsonObject o = doc.object();
  for (auto it = o.begin(); it != o.end(); ++it)
    if (it.value().isString()) s.map.insert(it.key(), it.value().toString());
  s.code = code;
  return true;
}

inline QString tr(const QString& ru) {
  const QHash<QString, QString>& m = state().map;
  if (m.isEmpty()) return ru;
  const auto it = m.constFind(ru);
  return it == m.constEnd() ? ru : *it;
}
inline QString tr(const char* ru) { return tr(QString::fromUtf8(ru)); }

}  // namespace lang
