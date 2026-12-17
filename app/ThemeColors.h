// The colour themes. The code and the style sheet (Theme.h) are written in the shades of the dark theme. A theme gives
// its own colours to the few named ones (kNames); every other shade moves along with the two named ones it lies
// between, so the dark theme stays exactly as written.
#pragma once

#include <QColor>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <array>
#include <cmath>

#include "Lang.h"
#include "Settings.h"

namespace theme {

// Bar..Strong are in the order of their lightness in the dark theme: neutral() relies on it.
enum Name { Bar, Window, Panel, Popup, Button, Border, BorderHover, Disabled, Muted, Text, Strong, View3d, Accent, kNameCount };
inline constexpr const char* kNames[kNameCount] = {"bar",          "window",    "panel", "popup",      "button", "border", "borderHover",
                                                   "disabledText", "mutedText", "text",  "strongText", "view3d", "accent"};
using Colors = std::array<QColor, kNameCount>;

struct Builtin {
  const char* id;
  const char* title;
  Colors colors;
};
inline const std::array<Builtin, 11>& builtins() {
  static const std::array<Builtin, 11> b = {{
      {"light", "theme.name.light",
       {"#ffffff", "#f3f4f6", "#eaecef", "#f0f1f4", "#e2e5e9", "#cbd0d6", "#b0b6be", "#9aa0a9", "#5f656e",
        "#25282c", "#000000", "#d5d9de", "#1a8cff"}},
      {"sky", "theme.name.sky",
       {"#ffffff", "#eaf2fa", "#dfebf6", "#edf4fb", "#d3e2f0", "#b8cde0", "#98b3cb", "#8a9fb3", "#4f6377",
        "#1d2a36", "#000000", "#cddce9", "#2a8fdc"}},
      {"sand", "theme.name.sand",
       {"#fffdf8", "#f7f2e8", "#f0e9db", "#f6f0e4", "#e8dfcd", "#d3c7b0", "#b9ab90", "#a39880", "#685e4a",
        "#2c271d", "#000000", "#ddd5c5", "#c0702a"}},
      {"rose", "theme.name.rose",
       {"#fffafb", "#faeef2", "#f5e4ea", "#f9edf1", "#efd8e0", "#dfbfca", "#c99fae", "#b08f9b", "#72545f",
        "#33232a", "#000000", "#e5d2d9", "#d6457a"}},
      {"dark", "theme.name.dark",
       {"#181818", "#1e1e1e", "#242424", "#262626", "#2b2b2b", "#383838", "#4a4a4a", "#5d6168", "#8a8f98",
        "#d0d3d8", "#ffffff", "#242526", "#1a8cff"}},
      {"darker", "theme.name.darker",
       {"#0d0d0d", "#121212", "#161616", "#191919", "#1f1f1f", "#2c2c2c", "#3e3e3e", "#565a61", "#858a93",
        "#c8cbd0", "#ffffff", "#161718", "#1a8cff"}},
      {"oled", "theme.name.oled",
       {"#000000", "#000000", "#000000", "#000000", "#121212", "#262626", "#3a3a3a", "#5a5e65", "#8a8f98",
        "#d0d3d8", "#ffffff", "#000000", "#1a8cff"}},
      {"night", "theme.name.night",
       {"#0e1621", "#17212b", "#1c2733", "#1f2b38", "#243341", "#2f4052", "#42566b", "#566778", "#8395a7",
        "#d3dde6", "#ffffff", "#1b2733", "#4a90d9"}},
      {"violet", "theme.name.violet",
       {"#17121f", "#1e1829", "#251e32", "#281f36", "#2f2640", "#3e3353", "#54466e", "#675b7c", "#9689ab",
        "#dcd5e6", "#ffffff", "#241d31", "#9b6dff"}},
      {"forest", "theme.name.forest",
       {"#101814", "#16201b", "#1b2721", "#1d2a24", "#23332b", "#31463b", "#456152", "#5a7065", "#8a9e93",
        "#d3ded8", "#ffffff", "#1b2621", "#2e9e6b"}},
      {"cherry", "theme.name.cherry",
       {"#1a1014", "#22161b", "#2a1b21", "#2d1d24", "#36232b", "#49303a", "#644350", "#77606a", "#a58c96",
        "#e6d7dc", "#ffffff", "#291b21", "#e0457b"}},
  }};
  return b;
}
inline constexpr const char* kDefaultId = "dark";
inline const Colors* builtin(const QString& id) {
  for (const Builtin& b : builtins())
    if (id == QLatin1String(b.id)) return &b.colors;
  return nullptr;
}
inline const Colors& dark() {
  static const Colors& c = *builtin(kDefaultId);
  return c;
}

struct State {
  Colors colors = dark();
  int revision = 0;  // grows with every change, for what keeps drawn pictures (the icons)
};
inline State& state() {
  static State s;
  return s;
}
inline const QColor& color(Name n) { return state().colors[n]; }

// ---- shades

inline double lightness(const QColor& c) { return (11 * c.red() + 16 * c.green() + 5 * c.blue()) / 32.0; }  // as qGray, not rounded
inline bool isLight() { return lightness(color(Window)) > 127; }

inline double contrast(const QColor& a, const QColor& b) {  // as WCAG counts it
  auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
  auto lum = [lin](const QColor& c) { return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF()) + 0.05; };
  const double x = lum(a), y = lum(b);
  return std::max(x, y) / std::min(x, y);
}
inline QColor mix(const QColor& a, const QColor& b, double k) {  // k = 1: b
  auto at = [k](int x, int y) { return static_cast<int>(std::lround(x + (y - x) * k)); };
  return QColor(at(a.red(), b.red()), at(a.green(), b.green()), at(a.blue(), b.blue()));
}

// A shade of the dark theme in the current one.
inline QColor neutral(const QColor& c) {
  const Colors &d = dark(), &now = state().colors;
  const double g = lightness(c);
  int i = Bar;
  while (i + 1 < Strong && lightness(d[i + 1]) < g) ++i;
  const double lo = lightness(d[i]), k = std::clamp((g - lo) / (lightness(d[i + 1]) - lo), 0.0, 1.0);
  // its difference from the named shades (a tint) is kept
  auto at = [k](int own, int d0, int d1, int n0, int n1) {
    return std::clamp(static_cast<int>(std::lround(own + (n0 + (n1 - n0) * k) - (d0 + (d1 - d0) * k))), 0, 255);
  };
  return QColor(at(c.red(), d[i].red(), d[i + 1].red(), now[i].red(), now[i + 1].red()),
                at(c.green(), d[i].green(), d[i + 1].green(), now[i].green(), now[i + 1].green()),
                at(c.blue(), d[i].blue(), d[i + 1].blue(), now[i].blue(), now[i + 1].blue()), c.alpha());
}

// A colour with a meaning, picked for the dark theme: on a light one the same hue, dark enough to be read
// (a dark one, the ground of a warning, turns pale instead).
inline QColor signal(const QColor& c) {
  constexpr double kReadable = 4.5;  // the contrast WCAG asks of a text
  constexpr float kGround = 0.35f;   // darker than this: a background or a border
  if (!isLight()) return c;
  if (c.lightnessF() < kGround) return QColor::fromHslF(std::max(0.f, c.hslHueF()), c.hslSaturationF(), 1 - c.lightnessF());
  QColor r = c;
  while (r.value() > 0 && contrast(r, color(Window)) < kReadable) r = r.darker(110);
  return r;
}

// What is written on the accent colour: white, or black on an accent too light for white.
inline QColor onAccent() {
  constexpr double kWhiteReads = 3;  // the contrast WCAG asks of large text and controls; white on #1a8cff has 3.4
  return contrast(Qt::white, color(Accent)) >= kWhiteReads ? QColor(Qt::white) : QColor(Qt::black);
}

struct AccentShade {
  const char* name;
  const char* stock;  // with the default accent on the dark theme
  Name towards;       // otherwise: the accent mixed with this colour; Accent: what is written on it
  double k;
};
inline constexpr AccentShade kAccentShades[] = {
    {"accentHover", "#3aa0ff", Strong, 0.14}, {"accentLine", "#7cc0ff", Strong, 0.43},  {"accentCurve", "#4aa3ff", Strong, 0.2},
    {"accentOff", "#1c3550", Window, 0.75},   {"accentOffText", "#6b86a3", Muted, 0.6}, {"accentSoft", "#1d2a38", Window, 0.9},
    {"accentCard", "#1d2733", Window, 0.92},  {"rowText", "#d0d3d8", Accent, 0},        {"boltIcon", "#c9cdd2", Accent, 0},
    {"onAccent", "#ffffff", Accent, 0},       {"knob", "#f3f5f8", Accent, 0},
    // a ground for what keeps its own colour whatever the accent: the icon of a menu, the figure across a progress bar
    {"pick", "#1a8cff", Popup, 0.65},         {"pickText", "#ffffff", Strong, 1}};
inline QColor accentShade(const QString& name) {
  const bool stock = color(Accent) == dark()[Accent] && color(Window) == dark()[Window];
  for (const AccentShade& s : kAccentShades) {
    if (name != QLatin1String(s.name)) continue;
    if (stock) return QColor(s.stock);
    return s.towards == Accent ? onAccent() : mix(color(Accent), color(s.towards), s.k);
  }
  return color(Accent);
}

// A text (the style sheet) with its colours turned into those of the current theme:
//   #rrggbb, rgba(r, g, b, a)  neutral()
//   ~#rrggbb                   signal()
//   @name                      accentShade()
inline QString fill(const QString& text) {
  static const QRegularExpression re(R"((~?)#([0-9a-f]{6})\b|rgba\((\d+), (\d+), (\d+), (\d+)\)|@(\w+))");
  QString out;
  qsizetype from = 0;
  for (auto it = re.globalMatch(text); it.hasNext();) {
    const QRegularExpressionMatch m = it.next();
    out += QStringView(text).mid(from, m.capturedStart() - from);
    from = m.capturedEnd();
    if (m.hasCaptured(7)) {
      out += accentShade(m.captured(7)).name();
    } else if (m.hasCaptured(3)) {
      const QColor c = neutral(QColor(m.captured(3).toInt(), m.captured(4).toInt(), m.captured(5).toInt()));
      out += QString("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(m.captured(6));
    } else {
      const QColor c('#' + m.captured(2));
      out += (m.captured(1).isEmpty() ? neutral(c) : signal(c)).name();
    }
  }
  return out += QStringView(text).mid(from);
}

// ---- files: {"base": "dark", "colors": {"window": "#101014", "accent": "#e0457b"}}; what is left out comes from the base

inline bool isHex(const QString& s) {  // "#rrggbb" only
  static const QRegularExpression re(R"(\A#[0-9a-fA-F]{6}\z)");
  return re.match(s).hasMatch();
}

// On an error `out` is left as it was.
inline bool parse(const QByteArray& json, Colors& out, QString& error) {
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
  if (!doc.isObject()) {
    error = lang::tr("theme.error.notJson").arg(pe.error ? pe.errorString() : lang::tr("theme.error.noObject"));
    return false;
  }
  const QJsonObject o = doc.object();
  const Colors* base = builtin(o.contains("base") ? o.value("base").toString() : QString(kDefaultId));
  if (!base) {
    QStringList ids;
    for (const Builtin& b : builtins()) ids << b.id;
    error = lang::tr("theme.error.base").arg(ids.join(", "));
    return false;
  }
  if (!o.value("colors").isObject()) {
    error = lang::tr("theme.error.noColors");
    return false;
  }
  Colors c = *base;
  const QJsonObject colors = o.value("colors").toObject();
  for (auto it = colors.begin(); it != colors.end(); ++it) {
    const auto n = std::find(std::begin(kNames), std::end(kNames), it.key());
    if (n == std::end(kNames)) {
      error = lang::tr("theme.error.name").arg(it.key());
      return false;
    }
    if (!isHex(it.value().toString())) {
      error = lang::tr("theme.error.color").arg(it.key());
      return false;
    }
    c[static_cast<size_t>(n - std::begin(kNames))] = QColor(it.value().toString());
  }
  out = c;
  return true;
}

inline bool loadFile(const QString& path, Colors& out, QString& error) {
  constexpr qint64 kMaxBytes = 1 << 20;  // a theme is under a kilobyte: a huge file picked by mistake is not read whole
  QFile f(path);
  QString why;
  if (!f.open(QIODevice::ReadOnly)) why = f.errorString();
  else if (parse(f.read(kMaxBytes), out, why)) return true;
  error = lang::tr("theme.error.notLoaded").arg(QDir::toNativeSeparators(path), why);
  return false;
}

// Every colour of the theme, in the order of kNames (QJsonObject would sort them).
inline QByteArray toJson(const Colors& c) {
  QByteArray s = "{\n  \"base\": \"dark\",\n  \"colors\": {\n";
  for (int i = 0; i < kNameCount; ++i)
    s += QByteArray("    \"") + kNames[i] + "\": \"" + c[i].name().toLatin1() + (i + 1 < kNameCount ? "\",\n" : "\"\n");
  return s + "  }\n}\n";
}

inline bool saveFile(const QString& path, const Colors& c, QString& error) {
  QSaveFile f(path);
  if (f.open(QIODevice::WriteOnly) && f.write(toJson(c)) >= 0 && f.commit()) return true;
  error = f.errorString();
  return false;
}

// ---- the choice kept in the settings: ui/theme (a built-in one), ui/themeFile (over it, if set), ui/accent (if set)

// A theme file that is gone or broken gives its error and the built-in theme chosen before it.
inline Colors saved(QString* error = nullptr) {
  const QSettings s = appSettings();
  const Colors* base = builtin(s.value("ui/theme", kDefaultId).toString());
  Colors c = base ? *base : dark();
  QString why;
  if (const QString file = s.value("ui/themeFile").toString(); !file.isEmpty()) loadFile(file, c, why);
  if (error) *error = why;
  if (const QString accent = s.value("ui/accent").toString(); isHex(accent)) c[Accent] = QColor(accent);
  return c;
}

}  // namespace theme
