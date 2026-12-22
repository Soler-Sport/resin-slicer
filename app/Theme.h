// The style sheet of the program, laid out like a typical slicer workspace, in the colours of the current theme.
// It is written in the shades of the dark theme; theme::fill (ThemeColors.h) turns them into those of the others.
#pragma once

#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QFontInfo>
#include <QRegularExpression>
#include <QPalette>
#include <QStandardPaths>
#include <QStyleHints>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <utility>

#include "ThemeColors.h"

inline const char* kStyleSheet = R"(
* { font-family: "Segoe UI", "Inter", sans-serif; font-size: 12px; color: #d0d3d8; }
QMainWindow, QDialog, QWidget#root { background: #1e1e1e; }
QWidget#panel { background: #242424; }
QWidget#bar, QWidget#topbar { background: #181818; }
QWidget#rail { background: #1a1a1a; border-right: 1px solid #2a2a2a; }
QWidget#toolbar { background: #1f1f1f; border-bottom: 1px solid #2a2a2a; }
QWidget#rightPanel { background: #202020; border-left: 1px solid #2a2a2a; }
QWidget#printerBar { background: #181818; border-top: 1px solid #2a2a2a; }
QFrame#floatPanel { background: #262626; border: 1px solid #3a3a3a; border-radius: 6px; }
QWizard#setupCard { background: #262626; border: 1px solid #3a3a3a; border-radius: 6px; }
QFrame#vsep { background: #333333; max-width: 1px; min-width: 1px; }
QFrame#hsep { background: #2e2e2e; max-height: 1px; min-height: 1px; }
QLabel#muted { color: #8a8f98; }
QLabel#caption { color: #8a8f98; font-size: 11px; letter-spacing: 1px; }
QLabel#section { color: #e6e8eb; font-weight: 600; font-size: 12px; }
QLabel#hud { color: #aeb3ba; font-size: 11px; }
QLabel#hudValue { color: #e6e8eb; font-size: 11px; }
QLabel#hudBanner { background: rgba(24, 24, 24, 200); border: 1px solid #3a3a3a; border-radius: 4px; padding: 3px 10px; }
QLabel#value { font-family: "JetBrains Mono", "Consolas", monospace; }
QLabel#card { background: #2a2a2a; border: 1px solid #383838; border-radius: 6px; padding: 10px 12px;
              font-size: 15px; font-weight: 600; color: #f3f5f8; }
QLabel#warn { background: ~#2a2418; border: 1px solid ~#5a4423; border-radius: 6px; padding: 10px 12px; color: ~#f7c277; }
QLabel#ok { color: ~#4cc38a; }
QPushButton, QToolButton { background: #2b2b2b; border: 1px solid #383838; border-radius: 5px; padding: 5px 12px; }
QPushButton:hover, QToolButton:hover { background: #333333; border-color: #4a4a4a; }
QPushButton:disabled, QToolButton:disabled { color: #5d6168; }
QPushButton#primary { background: @accent; border-color: @accent; color: @onAccent; font-weight: 600; }
QPushButton#primary:hover { background: @accentHover; border-color: @accentHover; }
QPushButton#primary:disabled { background: @accentOff; border-color: @accentOff; color: @accentOffText; }
QPushButton#danger { color: ~#e08a8a; border-color: ~#4a2b2b; background: transparent; }
QToolButton:checked { background: @accent; border-color: @accent; color: @onAccent; }
QToolButton#railBtn { background: transparent; border: 0; border-radius: 6px; padding: 0; }
QToolButton#railBtn:hover { background: #2c2c2c; }
QToolButton#railBtn:checked { background: @accent; }
QToolButton#railBolt { background: @accent; border: 0; border-radius: 6px; padding: 0; }
QToolButton#railBolt:hover { background: @accentHover; }
QToolButton#tbBtn { background: transparent; border: 0; border-radius: 4px; padding: 4px 6px; font-size: 11px; color: #c4c8ce; }
QToolButton#tbBtn:hover { background: #2a2a2a; }
QToolButton#tbBtn:disabled { color: #5d6168; }
QToolButton#tbBtn::menu-indicator { image: none; }
QToolButton#segtab { background: transparent; border: 0; border-bottom: 2px solid #2a2a2a; border-radius: 0; padding: 4px 1px; color: #8a8f98; font-size: 11px; }
QToolButton#segtab:hover { color: #d0d3d8; }
QToolButton#segtab:checked { color: #f3f5f8; border-bottom: 2px solid @accent; }
QToolButton#chip { background: #262626; border: 1px solid #383838; border-radius: 10px; padding: 3px 4px; color: #b4b8be; }
QToolButton#chip:hover { border-color: #4a4a4a; color: #ffffff; }
QToolButton#chip:checked { background: @accentSoft; border-color: @accent; color: #ffffff; }
QToolButton#star { background: transparent; border: 0; padding: 2px 4px; color: ~#e8b84a; font-size: 15px; }
QToolButton#star:hover { color: ~#ffd36b; }
QToolButton#iconBtn { background: transparent; border: 0; border-radius: 4px; padding: 3px; }
QToolButton#iconBtn:hover { background: #2c2c2c; }
QToolButton#iconBtn:checked { background: @accent; }
QToolButton#rowBtn { background: transparent; border: 0; border-radius: 4px; padding: 3px; }
QToolButton#rowBtn:hover { background: rgba(255, 255, 255, 46); }
QToolButton#winBtn, QToolButton#winClose { background: transparent; border: 0; border-radius: 0; padding: 0; }
QToolButton#winBtn:hover { background: #2c2c2c; }
QToolButton#winClose:hover { background: ~#c42b1c; }
QToolButton#viewBtn { background: rgba(24, 24, 24, 190); border: 1px solid #3a3a3a; border-radius: 4px; padding: 3px; }
QToolButton#viewBtn:hover { background: rgba(50, 50, 50, 220); }
QToolButton#viewBtn:checked { background: @accent; border-color: @accent; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { background: #181818; border: 1px solid #383838; border-radius: 4px;
                                                  padding: 3px 8px; min-height: 20px; selection-background-color: @accent; selection-color: @onAccent; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: @accent; }
QComboBox QAbstractItemView { background: #2a2a2a; border: 1px solid #383838; outline: 0; }
QComboBox QAbstractItemView::item { padding: 4px 8px; border: 0; }
QComboBox QAbstractItemView::item:selected { background: @accent; color: @onAccent; }
QListWidget { background: transparent; border: 0; outline: 0; }
QListWidget::item { padding: 5px 10px; border: 0; }
QListWidget::item:hover { background: #2a2a2a; }
QListWidget::item:selected { background: @accent; color: @onAccent; }
QListWidget#bigList { background: #2c2c2e; border: 1px solid #4d4d52; border-radius: 8px; padding: 6px;
                                           outline: 0; font-size: 14px; color: #eceef1; }
QListWidget#bigList::item { background: #3a3a3e; border: 1px solid #55555b; border-radius: 8px; margin: 6px; padding: 10px; color: #eceef1; }
QListWidget#bigList::item:hover { background: #46464b; border-color: #7a7a82; }
QListWidget#bigList::item:selected { background: @accent; border-color: @accentLine; color: @onAccent; }
QLabel#bigTitle { font-size: 15px; font-weight: 600; color: #ffffff; }
QLineEdit#bigSearch { font-size: 14px; min-height: 28px; background: #2c2c2e; border: 1px solid #55555b; }
QTabBar#modes { background: transparent; }
QTabBar#modes::tab { padding: 8px 26px; color: #b4b8be; border: 0; border-top: 2px solid transparent; }
QTabBar#modes::tab:selected { color: #ffffff; background: #2c2c2c; border-top: 2px solid @accent; }
QTabBar#modes::tab:hover:!selected { color: #ffffff; }
QTabBar#modes::tab:disabled { color: #5d6168; }
QTabBar#printers { background: transparent; }
QTabBar#printers::tab { padding: 5px 14px; margin: 3px 2px; color: #aab0b8; border: 1px solid transparent; border-radius: 3px; }
QTabBar#printers::tab:selected { color: #ffffff; border: 1px solid @accent; }
QTabBar#printers::tab:hover:!selected { color: #ffffff; background: #262626; }
QTabWidget::pane { border: 0; border-top: 1px solid #2a2a2a; }
QTabBar::tab { padding: 9px 16px; color: #8a8f98; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #f3f5f8; border-bottom: 2px solid @accent; }
QProgressBar { background: #2c2c2c; border: 0; border-radius: 3px; height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: @accent; border-radius: 3px; }
QProgressBar#bigProgress { background: #2c2c2c; border: 1px solid #383838; border-radius: 5px; color: @pickText;
                           font-weight: 600; min-height: 20px; max-height: 20px; text-align: center; }
QProgressBar#bigProgress::chunk { background: @pick; border-radius: 4px; }
QSlider::groove:vertical { background: #2c2c2c; width: 4px; border-radius: 2px; }
QSlider::sub-page:vertical { background: #2c2c2c; border-radius: 2px; }
QSlider::add-page:vertical { background: @accent; border-radius: 2px; }
QSlider::handle:vertical { background: @knob; border: 3px solid @accent; width: 14px; height: 14px; margin: 0 -9px; border-radius: 10px; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid #4a4a4a; border-radius: 3px; background: #181818; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; }
QListView::indicator { width: 16px; height: 16px; border: 1px solid #55555b; border-radius: 3px; background: #181818; }
QListView::indicator:checked { background: @accent; border-color: @accent; }
QListView::indicator:unchecked:selected { background: rgba(255, 255, 255, 45); border-color: @onAccent; }
QToolButton#iconBtn::menu-indicator, QToolButton#rowBtn::menu-indicator { image: none; }
QGroupBox { border: 1px solid #333333; border-radius: 6px; margin-top: 0.9em; padding: 8px; padding-top: 0.8em; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top center; padding: 0 4px; }
QPushButton#menuBtn::menu-indicator { image: none; width: 0; }
QToolButton#iconBtn::menu-indicator { image: none; width: 0; }
QWidget#dlgStrip { background: #181818; border-bottom: 1px solid #2a2a2a; }
QWidget#dlgFoot { background: #181818; border-top: 1px solid #2a2a2a; }
QListWidget#sideNav { background: #181818; border-right: 1px solid #2a2a2a; padding: 6px 0; }
QListWidget#sideNav::item { padding: 8px 14px; color: #aab0b8; border-left: 2px solid transparent; }
QListWidget#sideNav::item:hover { background: #222222; color: #f3f5f8; }
QListWidget#sideNav::item:selected { background: #262626; color: #f3f5f8; font-weight: 600; border-left: 2px solid @accent; }
QLabel#fieldLabel { color: #8a8f98; font-size: 11px; padding-top: 6px; }
QWidget#paramHint { background: #1f2226; border: 1px solid #3a3f46; border-radius: 8px; }
QLabel#paramHintTitle { color: #e6e8eb; font-weight: 600; }
QLabel#paramHintText { color: #aab0b8; }
QLabel#infoBox { background: #1a1d21; border: 1px solid #2f3338; border-radius: 6px; padding: 10px 12px; color: #aab0b8; }
QSplitter::handle { background: #2a2a2a; width: 1px; }
QStatusBar { background: #181818; border-top: 1px solid #2a2a2a; color: #8a8f98; }
QStatusBar::item { border: 0; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { width: 0; border: 0; }
QStatusBar QLabel { color: #8a8f98; font-size: 11px; }
QMenuBar { background: #181818; border-bottom: 1px solid #2a2a2a; }
QMenuBar::item { padding: 6px 12px; background: transparent; }
QMenuBar::item:selected { background: #2c2c2c; }
QMenu { background: #262626; border: 1px solid #3a3a3a; padding: 4px; }
QMenu::item { padding: 6px 28px 6px 16px; border-radius: 4px; }
QMenu::item:selected { background: @pick; color: @pickText; }
QMenu::item:disabled { color: #5d6168; }
QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 8px; }
QTableWidget { background: #202020; border: 1px solid #383838; }
QHeaderView::section { background: #181818; color: #8a8f98; border: 0; padding: 6px 8px; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #3a3a3a; border-radius: 4px; min-height: 24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
QToolTip { background: #2a2a2a; color: #d0d3d8; border: 1px solid #3a3a3a; }
QSpinBox#layerNum { background: transparent; border: none; color: #9aa0a8; font-size: 11px; padding: 0; }
QSpinBox#layerNum:focus { background: #2c2c2c; color: #f3f5f8; border-radius: 3px; }
QLabel#axisX { color: ~#e26a6a; font-weight: 600; }
QLabel#axisY { color: ~#4cc38a; font-weight: 600; }
QWidget[picked="true"] > QLabel { color: @rowText; }
QFrame#sxCard { background: #262626; border: 1px solid #343434; border-radius: 6px; }
QFrame#sxCard:hover { border-color: #4a4a4a; }
QFrame#sxCard[selected="true"] { background: @accentCard; border-color: @accent; }
QLabel#sxName { font-size: 13px; font-weight: 600; color: #f3f5f8; }
QLabel#sxMeta { color: #8a8f98; }
QLabel#sxFit { font-size: 11px; color: ~#6fbf8e; }
QLabel#sxFit[fit="no"] { color: ~#e08a8a; }
QLabel#sxState { font-size: 11px; font-weight: 600; padding: 2px 8px; border-radius: 9px; background: #2e2e2e; color: #8a8f98; }
QLabel#sxState[state="ready"] { background: ~#1d3328; color: ~#4cc38a; }
QLabel#sxState[state="busy"] { background: ~#3a2f1a; color: ~#f7c277; }
QLabel#sxRec { color: #8a8f98; }
QLabel#sxNotice { background: #22262c; border: 1px solid #333a44; border-radius: 6px; padding: 8px 10px; color: #c9cdd2; }
QLabel#sxEyebrow { color: ~#6b8fb8; font-size: 10px; font-weight: 600; letter-spacing: 1px; }
QLabel#sxProgressText { color: #9aa0a8; font-size: 11px; }
QProgressBar#sxBar { background: #2c2c2c; border: 0; border-radius: 3px; min-height: 6px; max-height: 6px; }
QProgressBar#sxBar::chunk { background: @accent; border-radius: 3px; }
QProgressBar#sxBar[phase="done"]::chunk, QProgressBar#sxBar[phase="queued_prepared"]::chunk { background: ~#4cc38a; }
QProgressBar#sxBar[phase="error"]::chunk { background: ~#d9534f; }
QPushButton#sxRetry { padding: 2px 10px; }
ScaleXSendWindow QScrollBar::add-page:vertical, ScaleXSendWindow QScrollBar::sub-page:vertical { background: transparent; }
)";

namespace theme {

// A style sheet can only show an image from a file: the path of one with this line, 24 by 24, in the cache folder. One
// file per colour, as Qt keeps a picture it has read by its path.
inline QString lineImage(const QString& name, const QColor& color, double width, const char* points) {
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  QDir().mkpath(dir);
  const QString path = QString("%1/%2-%3.svg").arg(dir, name, color.name().mid(1));
  QFile f(path);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    f.write(QString("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='%2' "
                    "stroke-linecap='round' stroke-linejoin='round'><polyline points='%3'/></svg>")
                .arg(color.name()).arg(width).arg(points).toLatin1());
  return QDir::fromNativeSeparators(path);
}

// The font of the interface outside Windows: IBM Plex Sans (SIL OFL, data/fonts/IBMPlexSans), which ships next to the
// program like printers/ and lang/. Called once at start, before the first sheet is set.
inline constexpr const char* kPlexFamily = "IBM Plex Sans";
inline void loadUiFonts() {
#ifndef Q_OS_WIN
  const QDir dir(QDir(QCoreApplication::applicationDirPath()).filePath("fonts/IBMPlexSans"));
  for (const char* style : {"Regular", "Medium", "SemiBold"})
    if (QFontDatabase::addApplicationFont(dir.filePath(QString("IBMPlexSans-%1.ttf").arg(style))) < 0)
      qWarning("cannot load %s", qPrintable(dir.filePath(QString("IBMPlexSans-%1.ttf").arg(style))));
#endif
}

// The family of the interface: Segoe UI on Windows, where the layout was drawn; IBM Plex Sans elsewhere, and if it
// could not be loaded the system's own font, as every other Qt program shows it, even a monospace one.
inline QString uiFamily() {
#ifdef Q_OS_WIN
  return QStringLiteral("Segoe UI");
#else
  if (QFontDatabase::hasFamily(kPlexFamily)) return QString::fromLatin1(kPlexFamily);
  return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
#endif
}

// How much larger the sheet's text should be: 1 on Windows, where its 12 px were drawn for Segoe UI; elsewhere the
// pixel size of the system font over those 12 px (10 pt is about 13 px at 96 dpi), never below 13/12 (Plex Sans is
// drawn small for its size) and at most 1.5, as the paddings and widths of the sheet stay in px.
inline double fontScale() {
#ifdef Q_OS_WIN
  return 1.0;
#else
  const int px = QFontInfo(QFontDatabase::systemFont(QFontDatabase::GeneralFont)).pixelSize();
  return std::clamp(px / 12.0, 13.0 / 12.0, 1.5);
#endif
}

// Every "font-size: N px" of the sheet times k, rounded.
inline QString scaleFontSizes(const QString& sheet, double k) {
  if (k == 1.0) return sheet;
  static const QRegularExpression re(QStringLiteral("font-size:\\s*(\\d+)px"));
  QString out;
  qsizetype last = 0;
  for (auto it = re.globalMatch(sheet); it.hasNext();) {
    const QRegularExpressionMatch m = it.next();
    out += sheet.mid(last, m.capturedStart() - last);
    out += QString("font-size: %1px").arg(std::lround(m.captured(1).toInt() * k));
    last = m.capturedEnd();
  }
  return out + sheet.mid(last);
}

// The sheet of the current theme.
inline QString styleSheet() {
  QString sheet = scaleFontSizes(fill(kStyleSheet).replace(QStringLiteral("\"Segoe UI\", \"Inter\", sans-serif"),
                                                           QString("\"%1\", sans-serif").arg(uiFamily())),
                                 fontScale()) + QString("QCheckBox::indicator:checked, QListView::indicator:checked { image: url(\"%1\"); }")
                                          .arg(lineImage("check", onAccent(), 3.4, "5 12.5 10 17.5 19 7"));
  if (isLight())  // Qt draws a dark bevel around the arrow of a drop-down list, which only a dark field hides
    sheet += QString("QComboBox::drop-down { border: none; width: 18px; } QComboBox::down-arrow { image: url(\"%1\"); width: 12px; height: 12px; }")
                 .arg(lineImage("arrow", color(Muted), 2.4, "5 9 12 16 19 9"));
  return sheet;
}

// Shows the whole program in these colours, at once.
inline void set(const Colors& c) {
  State& s = state();
  if (s.revision > 0 && s.colors == c) return;
  s.colors = c;
  ++s.revision;
  // the title bars of the system windows, and what the sheet does not name (a text field, a link)
  QGuiApplication::styleHints()->setColorScheme(isLight() ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark);
  QApplication::setPalette(QPalette());  // the system's own: the dark theme has always had it, on a dark system
  if (c != dark() || lightness(QApplication::palette().color(QPalette::Window)) > 127) {
    QPalette pal;
    const std::pair<QPalette::ColorRole, QColor> roles[] = {
        {QPalette::Window, c[Window]},           {QPalette::WindowText, c[Text]},       {QPalette::Base, c[Bar]},
        {QPalette::AlternateBase, c[Panel]},     {QPalette::Text, c[Text]},             {QPalette::Button, c[Button]},
        {QPalette::ButtonText, c[Text]},         {QPalette::PlaceholderText, c[Muted]}, {QPalette::Highlight, c[Accent]},
        {QPalette::HighlightedText, onAccent()}, {QPalette::Link, signal(c[Accent])}};
    for (const auto& [role, value] : roles) pal.setColor(role, value);
    QApplication::setPalette(pal);
  }
  qApp->setStyleSheet(styleSheet());
  for (QWidget* w : QApplication::allWidgets()) w->update();  // what paints itself
}

}  // namespace theme
