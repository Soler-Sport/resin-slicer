// The "Gray Scale Level" setting as CHITUBOX shows it: a black-to-white bar marked 1..8, a handle for the least and
// one for the most light of an edge pixel (0..255) to drag along it, and their values in boxes under it. As there,
// the least light is one of the eight levels 1..8 (0, 31, 63 … 223): its handle snaps to them, a click on a number
// picks it, and the number of the level chosen and the one under the pointer are lit.
#pragma once

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <functional>

#include "ThemeColors.h"

class GrayScaleBar : public QWidget {
 public:
  explicit GrayScaleBar(QWidget* parent = nullptr) : QWidget(parent) {
    from_ = new QSpinBox;
    to_ = new QSpinBox;
    for (QSpinBox* s : {from_, to_}) {
      s->setRange(0, 255);
      s->setButtonSymbols(QAbstractSpinBox::NoButtons);
      s->setFixedWidth(kBoxWidth);
      connect(s, qOverload<int>(&QSpinBox::valueChanged), this, [this] {
        update();
        if (changed) changed();
      });
    }
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, kLabelHeight + kBarHeight + kHandleHeight + kGap, 0, 0);
    auto* h = new QHBoxLayout;
    h->addWidget(from_);
    h->addStretch(1);
    h->addWidget(to_);
    v->addLayout(h);
    setMinimumWidth(kMinWidth);
    setMouseTracking(true);  // the number under the pointer is lit
  }

  // The least light of level k (1..8), as CHITUBOX gives it: 0, 31, 63 … 223.
  static int levelValue(int k) { return k <= 1 ? 0 : kStep * (k - 1) - 1; }
  // The level (1..8) nearest to a light value.
  static int levelOf(int v) { return std::clamp(static_cast<int>(std::lround((v + 1) / double(kStep))) + 1, 1, kMarks); }

  int from() const { return from_->value(); }
  int to() const { return to_->value(); }
  void setValues(int from, int to) {
    from_->setValue(from);
    to_->setValue(to);
  }
  std::function<void()> changed;  // either value changed (typed or dragged)

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    const QRectF bar = barRect();
    QLinearGradient grad(bar.topLeft(), bar.topRight());
    grad.setColorAt(0, Qt::black);
    grad.setColorAt(1, Qt::white);
    g.fillRect(bar, grad);
    const int chosen = levelValue(levelOf(from())) == from() ? levelOf(from()) : 0;
    for (int k = 1; k <= kMarks; ++k) {  // each number over the place of its level, as in CHITUBOX
      const QRectF r = labelRect(k);
      if (k == chosen || k == hover_) {
        g.setPen(Qt::NoPen);
        g.setBrush(k == chosen ? theme::neutral(QColor(0x4a, 0x50, 0x57)) : theme::neutral(QColor(0x36, 0x3a, 0x40)));
        g.drawRoundedRect(r, 3, 3);
      }
      g.setPen(k == chosen ? theme::neutral(QColor(0xf3, 0xf5, 0xf8)) : theme::neutral(QColor(0x9a, 0xa0, 0xa8)));
      g.drawText(r, Qt::AlignCenter, QString::number(k));
    }
    for (int i = 0; i < 2; ++i) {
      const double x = xOf(i == 0 ? from() : to());
      QPainterPath tri;
      const double top = bar.bottom() + 3;
      tri.moveTo(x, top);
      tri.lineTo(x + kHandleHalf, top + kHandleHeight - 3);
      tri.lineTo(x - kHandleHalf, top + kHandleHeight - 3);
      tri.closeSubpath();
      g.setPen(QPen(theme::neutral(QColor(0xf3, 0xf5, 0xf8)), 1.2));
      g.setBrush(i == 1 ? theme::neutral(QColor(0xf3, 0xf5, 0xf8)) : QColor(Qt::transparent));  // as CHITUBOX: the most filled
      g.drawPath(tri);
    }
  }
  void mousePressEvent(QMouseEvent* e) override {
    const QPointF p = e->position();
    if (const int k = labelAt(p); k > 0) {  // a number: the least light of that level
      active_ = -1;
      from_->setValue(std::min(levelValue(k), to()));
      return;
    }
    active_ = std::fabs(p.x() - xOf(from())) <= std::fabs(p.x() - xOf(to())) ? 0 : 1;
    drag(p.x());
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if ((e->buttons() & Qt::LeftButton) && active_ >= 0) drag(e->position().x());
    const int k = labelAt(e->position());
    if (k != hover_) {
      hover_ = k;
      update();
    }
  }
  void leaveEvent(QEvent*) override {
    hover_ = 0;
    update();
  }

 private:
  static constexpr int kMarks = 8, kStep = 32, kLabelHeight = 18, kBarHeight = 22, kHandleHeight = 14, kHandleHalf = 6, kGap = 6,
                       kLabelHalf = 10, kBoxWidth = 70, kMinWidth = 220, kSide = 12;
  QRectF barRect() const { return QRectF(kSide, kLabelHeight + 2, width() - 2 * kSide, kBarHeight); }
  double xOf(int v) const {
    const QRectF b = barRect();
    return b.left() + b.width() * v / 255.0;
  }
  QRectF labelRect(int k) const {
    const double x = xOf(levelValue(k));
    return QRectF(x - kLabelHalf, 0, 2 * kLabelHalf, kLabelHeight);
  }
  int labelAt(QPointF p) const {  // the number (1..8) at p, 0 if none
    for (int k = 1; k <= kMarks; ++k)
      if (labelRect(k).contains(p)) return k;
    return 0;
  }
  // The handle picked follows the pointer, the least never above the most; the least snaps to the levels 1..8.
  void drag(double x) {
    const QRectF b = barRect();
    const int v = static_cast<int>(std::lround(std::clamp((x - b.left()) / b.width(), 0.0, 1.0) * 255));
    if (active_ == 0) from_->setValue(std::min(levelValue(levelOf(v)), to()));
    else to_->setValue(std::max(v, from()));
    update();
  }
  QSpinBox *from_, *to_;
  int active_ = 1;  // the handle being dragged: 0 the least, 1 the most, -1 none (a number was clicked)
  int hover_ = 0;   // the number under the pointer, 0 if none
};
