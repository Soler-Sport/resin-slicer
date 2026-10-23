// Small line icons drawn with QPainter (no image files): crisp at any scale, themed by colour.
#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <cmath>

enum class Ico {
  Select, Move, Rotate, Scale, Mirror, Bolt, Menu, Undo, Redo, Open, Folder, Export, Copy, Cube, Layout, Drop,
  Printer, Gear, Trash, Layers, List, Plus, Home, Fit, Xray, Persp, Ortho
};

namespace icons_detail {

inline void poly(QPainter& p, std::initializer_list<QPointF> pts, bool closed = false) {
  QPolygonF f;
  for (const QPointF& q : pts) f << q;
  if (closed) p.drawPolygon(f);
  else p.drawPolyline(f);
}

// All icons are laid out on a 24 x 24 grid.
inline void draw(QPainter& p, Ico k, const QColor& c) {
  QPen pen(c, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  switch (k) {
    case Ico::Select: {
      QPen dash = pen;
      dash.setStyle(Qt::DashLine);
      dash.setWidthF(1.4);
      p.setPen(dash);
      p.drawRect(QRectF(3.5, 3.5, 12, 12));
      p.setPen(pen);
      p.setBrush(c);
      poly(p, {{10, 10}, {10, 21}, {13, 18}, {15.5, 22.5}, {17.5, 21.5}, {15, 17}, {19, 17}}, true);
      break;
    }
    case Ico::Move:
      p.drawLine(QPointF(12, 3), QPointF(12, 21));
      p.drawLine(QPointF(3, 12), QPointF(21, 12));
      poly(p, {{9, 6}, {12, 3}, {15, 6}});
      poly(p, {{9, 18}, {12, 21}, {15, 18}});
      poly(p, {{6, 9}, {3, 12}, {6, 15}});
      poly(p, {{18, 9}, {21, 12}, {18, 15}});
      break;
    case Ico::Rotate:
      p.drawArc(QRectF(4.5, 4.5, 15, 15), 40 * 16, 280 * 16);
      poly(p, {{17.8, 11.5}, {17.8, 17}, {12.8, 16.6}});
      break;
    case Ico::Scale:
      p.drawRect(QRectF(4, 11, 9, 9));
      p.drawLine(QPointF(10, 14), QPointF(20, 4));
      poly(p, {{14.5, 4}, {20, 4}, {20, 9.5}});
      break;
    case Ico::Mirror: {
      QPen dash = pen;
      dash.setStyle(Qt::DashLine);
      p.setPen(dash);
      p.drawLine(QPointF(12, 3), QPointF(12, 21));
      p.setPen(pen);
      poly(p, {{3, 19}, {10, 19}, {10, 6}}, true);
      poly(p, {{21, 19}, {14, 19}, {14, 6}}, true);
      break;
    }
    case Ico::Bolt:
      p.setBrush(c);
      poly(p, {{13.5, 2}, {5, 13.5}, {11, 13.5}, {10, 22}, {19, 10}, {13, 10}}, true);
      break;
    case Ico::Menu:
      for (double y : {6.0, 12.0, 18.0}) p.drawLine(QPointF(4, y), QPointF(20, y));
      break;
    case Ico::Undo:
    case Ico::Redo: {
      if (k == Ico::Redo) {
        p.translate(24, 0);
        p.scale(-1, 1);
      }
      QPainterPath path;
      path.moveTo(6, 10);
      path.cubicTo(10, 4.5, 19.5, 6, 19, 16);
      p.drawPath(path);
      poly(p, {{10.5, 5.5}, {6, 10}, {10.5, 13.5}});
      break;
    }
    case Ico::Open:
      poly(p, {{3, 7}, {9.5, 7}, {11.5, 9.5}, {21, 9.5}, {21, 19.5}, {3, 19.5}}, true);
      break;
    case Ico::Folder:
      poly(p, {{3, 6}, {8.5, 6}, {10.5, 8}, {17, 8}, {17, 14}});
      poly(p, {{6, 11}, {11.5, 11}, {13.5, 13}, {21, 13}, {21, 20}, {6, 20}}, true);
      break;
    case Ico::Export:
      poly(p, {{4, 14}, {4, 20}, {20, 20}, {20, 14}});
      p.drawLine(QPointF(12, 16), QPointF(12, 3.5));
      poly(p, {{8, 7.5}, {12, 3.5}, {16, 7.5}});
      break;
    case Ico::Copy:
      p.drawRect(QRectF(8.5, 8.5, 11.5, 11.5));
      poly(p, {{15.5, 8.5}, {15.5, 4}, {4, 4}, {4, 15.5}, {8.5, 15.5}});
      break;
    case Ico::Cube:
      poly(p, {{12, 3}, {20, 7.5}, {20, 16.5}, {12, 21}, {4, 16.5}, {4, 7.5}}, true);
      poly(p, {{4, 7.5}, {12, 12}, {20, 7.5}});
      p.drawLine(QPointF(12, 12), QPointF(12, 21));
      break;
    case Ico::Layout:
      for (double x : {4.0, 13.0})
        for (double y : {4.0, 13.0}) p.drawRect(QRectF(x, y, 7, 7));
      break;
    case Ico::Drop:
      p.drawLine(QPointF(4, 20.5), QPointF(20, 20.5));
      p.drawLine(QPointF(12, 3.5), QPointF(12, 16));
      poly(p, {{8, 12}, {12, 16}, {16, 12}});
      break;
    case Ico::Printer:
      poly(p, {{7, 9}, {7, 3.5}, {17, 3.5}, {17, 9}});
      p.drawRect(QRectF(3.5, 9, 17, 8));
      poly(p, {{7, 14}, {7, 20.5}, {17, 20.5}, {17, 14}}, true);
      break;
    case Ico::Gear: {
      p.drawEllipse(QPointF(12, 12), 4.2, 4.2);
      for (int i = 0; i < 8; ++i) {
        const double a = i * 3.14159265 / 4;
        p.drawLine(QPointF(12 + 6.6 * std::cos(a), 12 + 6.6 * std::sin(a)),
                   QPointF(12 + 9.2 * std::cos(a), 12 + 9.2 * std::sin(a)));
      }
      break;
    }
    case Ico::Trash:
      p.drawLine(QPointF(4.5, 7), QPointF(19.5, 7));
      poly(p, {{6.5, 7}, {7.5, 20.5}, {16.5, 20.5}, {17.5, 7}});
      poly(p, {{9.5, 7}, {9.5, 3.8}, {14.5, 3.8}, {14.5, 7}});
      break;
    case Ico::Layers:
      poly(p, {{12, 3.5}, {21, 8.5}, {12, 13.5}, {3, 8.5}}, true);
      poly(p, {{3, 12.5}, {12, 17.5}, {21, 12.5}});
      poly(p, {{3, 16.5}, {12, 21.5}, {21, 16.5}});
      break;
    case Ico::List:
      for (double y : {6.0, 12.0, 18.0}) {
        p.drawPoint(QPointF(4.5, y));
        p.drawLine(QPointF(8.5, y), QPointF(20, y));
      }
      break;
    case Ico::Plus:
      p.drawLine(QPointF(12, 5), QPointF(12, 19));
      p.drawLine(QPointF(5, 12), QPointF(19, 12));
      break;
    case Ico::Home:
      poly(p, {{3, 12}, {12, 4}, {21, 12}});
      poly(p, {{6, 10.5}, {6, 20}, {10.5, 20}, {10.5, 14.5}, {13.5, 14.5}, {13.5, 20}, {18, 20}, {18, 10.5}});
      break;
    case Ico::Fit:
      poly(p, {{4, 9}, {4, 4}, {9, 4}});
      poly(p, {{15, 4}, {20, 4}, {20, 9}});
      poly(p, {{20, 15}, {20, 20}, {15, 20}});
      poly(p, {{9, 20}, {4, 20}, {4, 15}});
      p.drawRect(QRectF(9, 9, 6, 6));
      break;
    case Ico::Xray: {
      QPen dash = pen;
      dash.setStyle(Qt::DashLine);
      dash.setWidthF(1.3);
      p.setPen(dash);
      poly(p, {{12, 3}, {20, 7.5}, {20, 16.5}, {12, 21}, {4, 16.5}, {4, 7.5}}, true);
      poly(p, {{4, 7.5}, {12, 12}, {20, 7.5}});
      p.drawLine(QPointF(12, 12), QPointF(12, 21));
      break;
    }
    case Ico::Persp:
      poly(p, {{3, 19}, {21, 19}, {17, 6}, {7, 6}}, true);
      p.drawLine(QPointF(12, 6), QPointF(12, 19));
      break;
    case Ico::Ortho:
      p.drawRect(QRectF(4, 6, 16, 12));
      p.drawLine(QPointF(12, 6), QPointF(12, 18));
      break;
  }
}

inline QPixmap render(Ico k, int px, const QColor& c) {
  const qreal dpr = 2.0;
  QPixmap pm(static_cast<int>(px * dpr), static_cast<int>(px * dpr));
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(px / 24.0, px / 24.0);
  draw(p, k, c);
  return pm;
}

}  // namespace icons_detail

// `on` is the colour used when the button is checked (tools on the rail turn white on the accent colour).
inline QIcon makeIcon(Ico k, int px = 22, const QColor& normal = QColor("#c9cdd2"), const QColor& on = QColor("#ffffff"),
                      const QColor& disabled = QColor("#5b5f66")) {
  QIcon ic;
  ic.addPixmap(icons_detail::render(k, px, normal), QIcon::Normal, QIcon::Off);
  ic.addPixmap(icons_detail::render(k, px, on), QIcon::Normal, QIcon::On);
  ic.addPixmap(icons_detail::render(k, px, on), QIcon::Active, QIcon::On);
  ic.addPixmap(icons_detail::render(k, px, QColor("#ffffff")), QIcon::Active, QIcon::Off);
  ic.addPixmap(icons_detail::render(k, px, disabled), QIcon::Disabled, QIcon::Off);
  return ic;
}
