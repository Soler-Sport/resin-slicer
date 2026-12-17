#include "SupportDiagram.h"

#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

#include "Lang.h"
#include "ThemeColors.h"

SupportDiagram::SupportDiagram(QWidget* parent) : QWidget(parent) {
  setMinimumHeight(140);
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void SupportDiagram::setValue(const std::string& key, double value) {
  values_[key] = value;
  update();
}

void SupportDiagram::setFocusKey(const std::string& key) {
  if (key == focus_) return;
  focus_ = key;
  update();
}

double SupportDiagram::v(const char* key, double fallback) const {
  const auto it = values_.find(key);
  return it == values_.end() ? fallback : it->second;
}

void SupportDiagram::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(rect(), theme::neutral(QColor(0x1c, 0x1c, 0x1c)));
  p.setPen(theme::neutral(QColor(0x30, 0x30, 0x30)));
  p.setBrush(Qt::NoBrush);
  p.drawRect(rect().adjusted(0, 0, -1, -1));

  const std::string& f = focus_;
  const bool onModel = f.rfind("baseTip", 0) == 0;  // the lower tip is there only on a support standing on the model
  const double pen = v("penetration", 0.05), contact = v("contactD", 0.3), tipLen = v("tipLength", 2);
  const double columnD = v("columnD", 1.2), tipD = std::max(columnD, contact), breakD = v("breakD", 0.6);
  const double baseD = v("baseD", 5.5), baseH = v("baseH", 0.275), coneH = v("coneH", 1.5), coneStart = v("coneStart", 0.3);
  const double lowContact = v("baseTipContactD", 0.3), lowLen = v("baseTipLength", 2);
  const double columnLen = 3;  // only a piece of the column is drawn: its length depends on where the support stands

  // Heights in mm from the surface the tip touches (the tip's end is `pen` above it, inside the model), drawn to
  // one scale both ways so the shape is true. The model on top, the plate (or the model) below.
  const double tipBottom = tipLen, colBottom = tipBottom + columnLen;
  const double bottom = onModel ? colBottom + lowLen : colBottom + coneH + baseH;
  const double band = 12, margin = 8, labelRoom = 64;
  const double widest = onModel ? std::max({tipD, columnD, lowContact}) : std::max({tipD, columnD, baseD});
  const double drawW = width() - labelRoom - 2 * margin;
  const double s = std::min((height() - 2 * band - 2 * margin) / (bottom + pen), drawW / widest);
  const double cx = margin + drawW / 2, top = band + margin;
  auto Y = [&](double mm) { return top + (mm + pen) * s; };

  const QColor part = theme::neutral(QColor(0x5c, 0x63, 0x6b)), edge = theme::neutral(QColor(0x80, 0x88, 0x92)),
               accent = theme::color(theme::Accent), model = theme::neutral(QColor(0x3a, 0x3f, 0x45));
  auto trap = [&](double y0, double w0, double y1, double w1, bool lit) {
    QPainterPath path;
    path.moveTo(cx - w0 * s / 2, Y(y0));
    path.lineTo(cx + w0 * s / 2, Y(y0));
    path.lineTo(cx + w1 * s / 2, Y(y1));
    path.lineTo(cx - w1 * s / 2, Y(y1));
    path.closeSubpath();
    p.setPen(QPen(lit ? accent.lighter(130) : edge, 1));
    p.setBrush(lit ? accent : part);
    p.drawPath(path);
  };
  // the break point as supportMesh makes it: a ball at the very end of the tip, sitting in the model so that the
  // circle they share is the contact; the cone of the tip starts from it
  const double ballR = breakD / 2;
  const bool ball = ballR > contact / 2 && tipLen > 2 * ballR + 0.05;
  const double ballY = ball ? std::max(0.0, std::sqrt(ballR * ballR - contact * contact / 4) - pen) : 0;

  p.setPen(Qt::NoPen);
  p.setBrush(model);
  p.drawRect(QRectF(0, Y(0) - band, width(), band));
  trap(ball ? ballY : -pen, contact, tipBottom, tipD, f == "contactD" || f == "tipLength" || f == "penetration");
  if (ball) {
    p.setPen(QPen(f == "breakD" ? accent.lighter(130) : edge, 1));
    p.setBrush(f == "breakD" ? accent : part);
    p.drawEllipse(QPointF(cx, Y(ballY)), breakD * s / 2, breakD * s / 2);
  }
  trap(tipBottom, columnD, colBottom, columnD, f == "columnD");
  if (onModel) {
    trap(colBottom, columnD, bottom, lowContact, true);
    p.setPen(Qt::NoPen);
    p.setBrush(model);
    p.drawRect(QRectF(0, Y(bottom), width(), band));
  } else {
    trap(colBottom, columnD, colBottom + coneH, std::max(columnD, coneStart * baseD), f == "coneH" || f == "coneStart");
    trap(colBottom + coneH, baseD, bottom, baseD, f == "baseD" || f == "baseH");
    p.setPen(QPen(theme::neutral(QColor(0x55, 0x55, 0x55)), 1));
    p.drawLine(QPointF(0, Y(bottom)), QPointF(width(), Y(bottom)));
  }
  // the surface the tip touches, over the tip that goes into it
  p.setPen(QPen(theme::neutral(QColor(0x9a, 0xa0, 0xa8)), 1, Qt::DashLine));
  p.drawLine(QPointF(0, Y(0)), QPointF(margin + drawW, Y(0)));

  // the measure of the parameter: across at a height, or along a stretch at the right of the drawing
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.9);
  p.setFont(small);
  const QColor line = theme::signal(accent.lighter(140));
  auto across = [&](double y, double w, const QString& text) {
    const double yy = Y(y), x0 = cx - w * s / 2, x1 = cx + w * s / 2;
    p.setPen(QPen(line, 1));
    p.drawLine(QPointF(x0, yy), QPointF(x1, yy));
    for (double x : {x0, x1}) p.drawLine(QPointF(x, yy - 3), QPointF(x, yy + 3));
    p.setPen(QPen(line, 1, Qt::DotLine));
    p.drawLine(QPointF(x1, yy), QPointF(width() - labelRoom, yy));
    p.setPen(line);
    p.drawText(QRectF(width() - labelRoom + 2, yy - 9, labelRoom - 4, 18), Qt::AlignLeft | Qt::AlignVCenter, text);
  };
  auto along = [&](double y0, double y1, const QString& text) {
    const double x = width() - labelRoom - 4, a = Y(y0), b = Y(y1);
    p.setPen(QPen(line, 1));
    p.drawLine(QPointF(x, a), QPointF(x, b));
    for (double y : {a, b}) p.drawLine(QPointF(x - 3, y), QPointF(x + 3, y));
    p.drawText(QRectF(x + 6, (a + b) / 2 - 9, labelRoom - 6, 18), Qt::AlignLeft | Qt::AlignVCenter, text);
  };
  const QString mm = lang::tr("unit.mm");
  auto num = [](double x, int decimals) { return QLocale().toString(x, 'f', decimals); };
  if (f == "penetration") along(-pen, 0, num(pen, 2) + mm);
  else if (f == "contactD") across(ball ? 0 : -pen, contact, num(contact, 2) + mm);
  else if (f == "tipLength") along(0, tipBottom, num(tipLen, 2) + mm);
  else if (f == "breakD") across(ballY, breakD, num(breakD, 2) + mm);
  else if (f == "columnD") across((tipBottom + colBottom) / 2, columnD, num(columnD, 2) + mm);
  else if (f == "coneH") along(colBottom, colBottom + coneH, num(coneH, 2) + mm);
  else if (f == "coneStart") across(colBottom + coneH, coneStart * baseD, QString::fromUtf8("%1 × Ø").arg(num(coneStart, 2)));
  else if (f == "baseD") across(colBottom + coneH + baseH / 2, baseD, num(baseD, 2) + mm);
  else if (f == "baseH") along(colBottom + coneH, bottom, num(baseH, 3) + mm);
  else if (f == "baseTipContactD") across(bottom, lowContact, num(lowContact, 2) + mm);
  else if (f == "baseTipLength") along(colBottom, bottom, num(lowLen, 2) + mm);
}
