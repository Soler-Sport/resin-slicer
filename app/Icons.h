// Line icons rendered from small SVG snippets (shapes of the Feather and Lucide icon sets, MIT / ISC licence).
// Themed by colour at run time, crisp at any scale.
#pragma once

#include <QByteArray>
#include <QColor>
#include <QIcon>
#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>

#include "ThemeColors.h"

enum class Ico {
  Select, Move, Rotate, Scale, Mirror, Bolt, Menu, Undo, Redo, Open, Folder, Export, Copy, Cube, Layout, Drop,
  Printer, ResinPrinter, Gear, Trash, Layers, List, Plus, Home, Fit, Xray, Persp, Ortho, Import, Reset, Edit,
  Minimize, Maximize, Restore, Close, Plate, Save, Hollow, Hole, CloseHoles, Orient, Shells, Iso, Shading, Overlap, ShadowView, DetailView,
  Overhang, Feedback, Language, ExternalLink, ExportAll, ExportSelected, ExportEach, Cut, Split, Replace, Union, Subtract, Intersect,
  SupAll, SupNoRaft, SupTipsBases, SupTips, SupTipsMid, SupContact, SupLine  // what of the supports is shown
};

namespace icons_detail {

inline const char* body(Ico k) {
  switch (k) {
    case Ico::Select:
      return R"(<path d="M3 3l7.07 16.97 2.51-7.39 7.39-2.51L3 3z"/><path d="M13 13l6 6"/>)";
    case Ico::Move:
      return R"(<polyline points="5 9 2 12 5 15"/><polyline points="9 5 12 2 15 5"/><polyline points="15 19 12 22 9 19"/><polyline points="19 9 22 12 19 15"/><line x1="2" y1="12" x2="22" y2="12"/><line x1="12" y1="2" x2="12" y2="22"/>)";
    case Ico::Rotate:
      return R"(<polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/>)";
    case Ico::Scale:
      return R"(<polyline points="15 3 21 3 21 9"/><polyline points="9 21 3 21 3 15"/><line x1="21" y1="3" x2="14" y2="10"/><line x1="3" y1="21" x2="10" y2="14"/>)";
    case Ico::Mirror:
      return R"(<path d="M8 3H5a2 2 0 0 0-2 2v14c0 1.1.9 2 2 2h3"/><path d="M16 3h3a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2h-3"/><path d="M12 20v2"/><path d="M12 14v2"/><path d="M12 8v2"/><path d="M12 2v2"/>)";
    case Ico::Bolt:
      return R"(<polygon points="13 2 3 14 12 14 11 22 21 10 12 10 13 2"/>)";
    case Ico::Menu:
      return R"(<line x1="3" y1="12" x2="21" y2="12"/><line x1="3" y1="6" x2="21" y2="6"/><line x1="3" y1="18" x2="21" y2="18"/>)";
    case Ico::Undo:
      return R"(<path d="M9 14 4 9l5-5"/><path d="M4 9h10.5a5.5 5.5 0 0 1 5.5 5.5v0a5.5 5.5 0 0 1-5.5 5.5H11"/>)";
    case Ico::Redo:
      return R"(<path d="m15 14 5-5-5-5"/><path d="M20 9H9.5A5.5 5.5 0 0 0 4 14.5v0A5.5 5.5 0 0 0 9.5 20H13"/>)";
    case Ico::Open:
      return R"(<path d="m6 14 1.5-2.9A2 2 0 0 1 9.24 10H20a2 2 0 0 1 1.94 2.5l-1.54 6a2 2 0 0 1-1.95 1.5H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h3.9a2 2 0 0 1 1.69.9l.81 1.2a2 2 0 0 0 1.67.9H18a2 2 0 0 1 2 2v2"/>)";
    case Ico::Folder:
      return R"(<path d="M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z"/><path d="M12 10v6"/><path d="M9 13h6"/>)";
    case Ico::Export:
      return R"(<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="17 8 12 3 7 8"/><line x1="12" y1="3" x2="12" y2="15"/>)";
    case Ico::Import:
      return R"(<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="7 10 12 15 17 10"/><line x1="12" y1="15" x2="12" y2="3"/>)";
    case Ico::Copy:
      return R"(<rect x="9" y="9" width="13" height="13" rx="2" ry="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/>)";
    case Ico::Cube:
      return R"(<path d="M21 16V8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16z"/><polyline points="3.27 6.96 12 12.01 20.73 6.96"/><line x1="12" y1="22.08" x2="12" y2="12"/>)";
    case Ico::Layout:
      return R"(<rect x="3" y="3" width="7" height="7"/><rect x="14" y="3" width="7" height="7"/><rect x="14" y="14" width="7" height="7"/><rect x="3" y="14" width="7" height="7"/>)";
    case Ico::Drop:
      return R"(<path d="M12 17V3"/><path d="m6 11 6 6 6-6"/><path d="M19 21H5"/>)";
    case Ico::Printer:
      return R"(<polyline points="6 9 6 2 18 2 18 9"/><path d="M6 18H4a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2h-2"/><rect x="6" y="14" width="12" height="8"/>)";
    case Ico::ResinPrinter:
      return R"(<rect x="5" y="2" width="14" height="13" rx="1"/><path d="M4 15h16v7H4z"/><path d="M12 2v6"/><path d="M8.5 8h7"/><path d="M10 18.5h4"/>)";
    case Ico::Gear:
      return R"(<line x1="4" y1="21" x2="4" y2="14"/><line x1="4" y1="10" x2="4" y2="3"/><line x1="12" y1="21" x2="12" y2="12"/><line x1="12" y1="8" x2="12" y2="3"/><line x1="20" y1="21" x2="20" y2="16"/><line x1="20" y1="12" x2="20" y2="3"/><line x1="1" y1="14" x2="7" y2="14"/><line x1="9" y1="8" x2="15" y2="8"/><line x1="17" y1="16" x2="23" y2="16"/>)";
    case Ico::Trash:
      return R"(<polyline points="3 6 5 6 21 6"/><path d="M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"/><path d="M10 11v6"/><path d="M14 11v6"/><path d="M9 6V4a1 1 0 0 1 1-1h4a1 1 0 0 1 1 1v2"/>)";
    case Ico::ShadowView:  // a solid ball, hatched where the shadow falls
      return R"(<circle cx="12" cy="12" r="9.5" fill="currentColor" stroke="none"/><path stroke="#1b1c1e" stroke-width="1.6" d="M11 19.5l1.2-1.2M14 18.5l2.2-2.2M17 15.5l1.5-1.5"/>)";
    case Ico::DetailView:  // a ring, with a highlight and the same hatching
      return R"(<circle cx="12" cy="12" r="9"/><path d="M7.5 11a5 5 0 0 1 4-4"/><path stroke-width="1.5" d="M11.5 16.5l.8-.8M14 15.5l1.6-1.6"/>)";
    case Ico::Iso:
      return R"(<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M12 12l8-4.5M12 12L4 7.5M12 12v9"/>)";
    case Ico::Shading:
      return R"(<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M12 21v-9L4 7.5M12 12l8-4.5"/><path d="M15 18.2v-6.6M18 16.5v-6.6"/>)";
    case Ico::Overhang:  // a shelf sticking out over nothing, and the way it would fall
      return R"(<path d="M3 4h18v5H9v11H3z"/><path d="M15 12v7"/><polyline points="12.5 16.5 15 19 17.5 16.5"/>)";
    case Ico::Overlap:
      return R"(<rect x="3" y="3" width="13" height="13" rx="1"/><rect x="8" y="8" width="13" height="13" rx="1"/>)";
    case Ico::Layers:
      return R"(<polygon points="12 2 2 7 12 12 22 7 12 2"/><polyline points="2 17 12 22 22 17"/><polyline points="2 12 12 17 22 12"/>)";
    case Ico::List:
      return R"(<line x1="8" y1="6" x2="21" y2="6"/><line x1="8" y1="12" x2="21" y2="12"/><line x1="8" y1="18" x2="21" y2="18"/><line x1="3" y1="6" x2="3.01" y2="6"/><line x1="3" y1="12" x2="3.01" y2="12"/><line x1="3" y1="18" x2="3.01" y2="18"/>)";
    case Ico::Plus:
      return R"(<line x1="12" y1="5" x2="12" y2="19"/><line x1="5" y1="12" x2="19" y2="12"/>)";
    case Ico::Home:
      return R"(<path d="M3 9l9-7 9 7v11a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/><polyline points="9 22 9 12 15 12 15 22"/>)";
    case Ico::Fit:
      return R"(<path d="M8 3H5a2 2 0 0 0-2 2v3m18 0V5a2 2 0 0 0-2-2h-3m0 18h3a2 2 0 0 0 2-2v-3M3 16v3a2 2 0 0 0 2 2h3"/>)";
    case Ico::Xray:
      return R"(<path d="M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z"/><circle cx="12" cy="12" r="3"/>)";
    case Ico::Persp:
      return R"(<g stroke="none" fill="currentColor"><path d="M3 9l6-5h10l-4 5z" fill-opacity=".6"/><path d="M15.6 9.6l3.9-5v10.2l-3.9 6z" fill-opacity=".35"/><path d="M3 9.6h12v11.2H3z"/></g>)";
    case Ico::Ortho:
      return R"(<g stroke="none" fill="currentColor"><path d="M3 8.4l5-5h13l-5 5z" fill-opacity=".6"/><path d="M16.6 9l4.9-4.9v11.5l-4.9 5z" fill-opacity=".35"/><path d="M3 9h13v11.6H3z"/></g>)";
    case Ico::Reset:
      return R"(<polyline points="1 4 1 10 7 10"/><path d="M3.51 15a9 9 0 1 0 2.13-9.36L1 10"/>)";
    case Ico::Edit:
      return R"(<path d="M12 20h9"/><path d="M16.5 3.5a2.121 2.121 0 0 1 3 3L7 19l-4 1 1-4L16.5 3.5z"/>)";
    case Ico::Minimize:
      return R"(<line x1="5" y1="12" x2="19" y2="12"/>)";
    case Ico::Language:  // a globe
      return R"(<circle cx="12" cy="12" r="8"/><line x1="4" y1="12" x2="20" y2="12"/><path d="M12 4c2.5 2.2 3.5 5 3.5 8s-1 5.8-3.5 8c-2.5-2.2-3.5-5-3.5-8s1-5.8 3.5-8z"/>)";
    case Ico::ExternalLink:
      return R"(<path d="M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6"/><polyline points="15 3 21 3 21 9"/><line x1="10" y1="14" x2="21" y2="3"/>)";
    case Ico::ExportAll:  // a box with an arrow out of it
      return R"(<rect x="4" y="9" width="16" height="12" rx="1"/><polyline points="9 6 12 3 15 6"/><line x1="12" y1="3" x2="12" y2="15"/>)";
    case Ico::ExportSelected:  // a dashed selection frame with two boxes inside
      return R"(<rect x="3" y="3" width="18" height="18" rx="1" stroke-dasharray="3 2"/><rect x="7" y="7" width="5" height="5"/><rect x="12" y="12" width="5" height="5"/>)";
    case Ico::ExportEach:  // three separate boxes
      return R"(<rect x="3" y="3" width="7" height="7"/><rect x="14" y="3" width="7" height="7"/><rect x="8.5" y="14" width="7" height="7"/>)";
    case Ico::Feedback:  // a speech bubble with two lines of text
      return R"(<path d="M5 5h14a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-8l-4 3v-3H5a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1z"/><line x1="8" y1="9" x2="16" y2="9"/><line x1="8" y1="12" x2="13" y2="12"/>)";
    case Ico::Maximize:
      return R"(<rect x="5" y="5" width="14" height="14" rx="1"/>)";
    case Ico::Restore:
      return R"(<rect x="4" y="9" width="11" height="11" rx="1"/><path d="M9 9V5a1 1 0 0 1 1-1h9a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-4"/>)";
    case Ico::Close:
      return R"(<line x1="6" y1="6" x2="18" y2="18"/><line x1="18" y1="6" x2="6" y2="18"/>)";
    case Ico::Save:
      return R"(<path d="M19 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h11l5 5v11a2 2 0 0 1-2 2z"/><polyline points="17 21 17 13 7 13 7 21"/><polyline points="7 3 7 8 15 8"/>)";
    case Ico::Hollow:  // a can, open at the top
      return R"(<ellipse cx="12" cy="5" rx="8" ry="3"/><path d="M4 5v14c0 1.66 3.58 3 8 3s8-1.34 8-3V5"/>)";
    case Ico::Hole:  // a solid with a round opening
      return R"(<rect x="3" y="3" width="18" height="18" rx="2"/><circle cx="12" cy="12" r="4"/>)";
    case Ico::CloseHoles:  // a cube with a patch
      return R"(<path d="M21 16V8l-9-5-9 5v8l9 5 9-5z"/><line x1="12" y1="9" x2="12" y2="15"/><line x1="9" y1="12" x2="15" y2="12"/>)";
    case Ico::Orient:  // a surface with its outward arrow
      return R"(<path d="M3 20h18"/><line x1="12" y1="20" x2="12" y2="6"/><polyline points="7 11 12 6 17 11"/>)";
    case Ico::Shells:  // one body inside another
      return R"(<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="4" stroke-dasharray="2 2"/>)";
    // Two overlapping bodies, A (left, the main one) and B; the result is filled with the accent colour.
    case Ico::Union:  // one outline, the old seam faint: the two became one body
      return R"(<path d="M12 5.94A7 7 0 1 0 12 18.06A7 7 0 1 0 12 5.94z" fill="@accent" fill-opacity="0.8"/><path d="M12 5.94A7 7 0 0 0 12 18.06A7 7 0 0 0 12 5.94z" stroke-dasharray="1.5 2" stroke-opacity="0.45"/>)";
    case Ico::Subtract:  // B is dashed: it is taken away
      return R"(<path d="M12 5.94A7 7 0 1 0 12 18.06A7 7 0 0 1 12 5.94z" fill="@accent" fill-opacity="0.8" stroke="none"/><circle cx="8.5" cy="12" r="7"/><circle cx="15.5" cy="12" r="7" stroke-dasharray="2 2"/>)";
    case Ico::Intersect:
      return R"(<path d="M12 5.94A7 7 0 0 0 12 18.06A7 7 0 0 0 12 5.94z" fill="@accent" fill-opacity="0.8" stroke="none"/><circle cx="8.5" cy="12" r="7"/><circle cx="15.5" cy="12" r="7"/>)";
    case Ico::SupAll:
      return R"(<path d="M12 4 10.6 9.5h2.8z"/><rect x="10.6" y="9.5" width="2.8" height="7.5"/><path d="M10.6 17 7 19.5h10L13.4 17"/><line x1="3" y1="21.5" x2="21" y2="21.5"/>)";
    case Ico::SupNoRaft:
      return R"(<path d="M12 4 10.6 9.5h2.8z"/><rect x="10.6" y="9.5" width="2.8" height="7.5"/><path d="M10.6 17 7 19.5h10L13.4 17"/>)";
    case Ico::SupTipsBases:
      return R"(<path d="M12 4 10.6 9.5h2.8z"/><path d="M10.6 17 7 19.5h10L13.4 17"/>)";
    case Ico::SupTips:
      return R"(<path d="M12 4 10.6 9.5h2.8z"/>)";
    case Ico::SupTipsMid:
      return R"(<path d="M12 4 10.6 9.5h2.8z"/><rect x="10.6" y="9.5" width="2.8" height="7.5"/>)";
    case Ico::SupContact:
      return R"(<circle cx="12" cy="4.5" r="1.7" fill="currentColor"/><line x1="12" y1="9" x2="12" y2="20" stroke-dasharray="1.5 2.5" stroke-width="1"/>)";
    case Ico::SupLine:
      return R"(<polyline points="12 4 12 20" stroke-dasharray="2.5 2"/><line x1="9" y1="20" x2="15" y2="20"/>)";
    case Ico::Cut:  // a body crossed by the cutting plane
      return R"(<rect x="6" y="3" width="12" height="18" rx="1.5"/><line x1="2" y1="12" x2="22" y2="12" stroke="@accent"/>)";
    case Ico::Split:  // one model falls apart into separate bodies
      return R"(<circle cx="7" cy="8" r="4"/><rect x="13" y="13" width="8" height="8" rx="1"/><line x1="19" y1="3" x2="5" y2="21" stroke="@accent" stroke-dasharray="2 2.5"/>)";
    case Ico::Replace:  // a new model on the same supports
      return R"(<rect x="5" y="3" width="14" height="9" rx="1.5"/><polyline points="13 5.5 15.5 7.5 13 9.5" stroke="@accent"/><line x1="8.5" y1="7.5" x2="15" y2="7.5" stroke="@accent"/><line x1="8" y1="12" x2="8" y2="20"/><line x1="12" y1="12" x2="12" y2="20"/><line x1="16" y1="12" x2="16" y2="20"/><line x1="4" y1="21" x2="20" y2="21"/>)";
    case Ico::Plate:  // a build plate with a plus
      return R"(<path d="M5 8h14l3 10H2z"/><line x1="12" y1="10.5" x2="12" y2="15.5"/><line x1="9.5" y1="13" x2="14.5" y2="13"/>)";
  }
  return "";
}

inline QPixmap render(Ico k, int px, const QColor& c) {
  const QByteArray svg = QByteArray("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\" color=\"") +
                         c.name().toLatin1() + "\" stroke=\"" + c.name().toLatin1() +
                         "\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\">" + theme::fill(body(k)).toLatin1() + "</svg>";
  QSvgRenderer renderer(svg);
  const qreal dpr = 2.0;
  QPixmap pm(static_cast<int>(px * dpr), static_cast<int>(px * dpr));
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  renderer.render(&p, QRectF(0, 0, px, px));
  return pm;
}

// The colour of an icon at rest: as the text beside it, brighter, or as what is written on the accent colour.
enum class Tone { Plain, Strong, OnAccent, Bolt };

inline QColor toneColor(Tone t) {
  switch (t) {
    case Tone::Strong: return theme::neutral(QColor("#ffffff"));
    case Tone::OnAccent: return theme::onAccent();
    case Tone::Bolt: return theme::accentShade("boltIcon");
    default: return theme::neutral(QColor("#c9cdd2"));
  }
}

// Draws through the pixmaps of an ordinary icon, made anew when the theme changes: every icon on screen follows it.
class Engine : public QIconEngine {
 public:
  Engine(Ico k, int px, Tone tone) : k_(k), px_(px), tone_(tone) {}
  void paint(QPainter* p, const QRect& r, QIcon::Mode m, QIcon::State s) override { icon().paint(p, r, Qt::AlignCenter, m, s); }
  QPixmap pixmap(const QSize& size, QIcon::Mode m, QIcon::State s) override { return icon().pixmap(size, 1.0, m, s); }
  QPixmap scaledPixmap(const QSize& size, QIcon::Mode m, QIcon::State s, qreal scale) override {
    return icon().pixmap(size / scale, scale, m, s);
  }
  QSize actualSize(const QSize& size, QIcon::Mode m, QIcon::State s) override { return icon().actualSize(size, m, s); }
  QList<QSize> availableSizes(QIcon::Mode m, QIcon::State s) override { return icon().availableSizes(m, s); }
  QIconEngine* clone() const override { return new Engine(*this); }

 private:
  const QIcon& icon() {
    if (made_ == theme::state().revision) return icon_;
    made_ = theme::state().revision;
    icon_ = QIcon();
    const bool lit = tone_ == Tone::OnAccent || tone_ == Tone::Bolt;
    const QPixmap on = render(k_, px_, theme::onAccent());  // a checked button lies on the accent colour
    icon_.addPixmap(render(k_, px_, toneColor(tone_)), QIcon::Normal, QIcon::Off);
    icon_.addPixmap(on, QIcon::Normal, QIcon::On);
    icon_.addPixmap(on, QIcon::Active, QIcon::On);
    icon_.addPixmap(lit ? on : render(k_, px_, toneColor(Tone::Strong)), QIcon::Active, QIcon::Off);
    icon_.addPixmap(render(k_, px_, theme::neutral(QColor("#5b5f66"))), QIcon::Disabled, QIcon::Off);
    return icon_;
  }
  Ico k_;
  int px_;
  Tone tone_;
  QIcon icon_;
  int made_ = -1;
};

}  // namespace icons_detail

using IconTone = icons_detail::Tone;

inline QIcon makeIcon(Ico k, int px = 22, IconTone tone = IconTone::Plain) { return QIcon(new icons_detail::Engine(k, px, tone)); }
