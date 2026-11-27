// The "Gray Scale Level" setting as CHITUBOX shows it: a black-to-white bar marked 1..8, a handle for the least and
// one for the most light of an edge pixel (0..255) to drag along it, and their values in boxes under it.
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
  }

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
    g.setPen(QColor(0x9a, 0xa0, 0xa8));
    for (int k = 1; k <= kMarks; ++k) {  // the marks at eighths of the bar, as in CHITUBOX
      const double x = bar.left() + bar.width() * (k - 1) / kMarks;
      g.drawText(QRectF(x - kLabelHalf, 0, 2 * kLabelHalf, kLabelHeight), Qt::AlignCenter, QString::number(k));
    }
    for (int i = 0; i < 2; ++i) {
      const double x = xOf(i == 0 ? from() : to());
      QPainterPath tri;
      const double top = bar.bottom() + 3;
      tri.moveTo(x, top);
      tri.lineTo(x + kHandleHalf, top + kHandleHeight - 3);
      tri.lineTo(x - kHandleHalf, top + kHandleHeight - 3);
      tri.closeSubpath();
      g.setPen(QPen(QColor(0xf3, 0xf5, 0xf8), 1.2));
      g.setBrush(i == active_ ? QColor(0xf3, 0xf5, 0xf8) : QColor(Qt::transparent));
      g.drawPath(tri);
    }
  }
  void mousePressEvent(QMouseEvent* e) override {
    const double x = e->position().x();
    active_ = std::fabs(x - xOf(from())) <= std::fabs(x - xOf(to())) ? 0 : 1;
    drag(x);
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (e->buttons() & Qt::LeftButton) drag(e->position().x());
  }

 private:
  static constexpr int kMarks = 8, kLabelHeight = 18, kBarHeight = 22, kHandleHeight = 14, kHandleHalf = 6, kGap = 6,
                       kLabelHalf = 10, kBoxWidth = 70, kMinWidth = 220, kSide = 12;
  QRectF barRect() const { return QRectF(kSide, kLabelHeight + 2, width() - 2 * kSide, kBarHeight); }
  double xOf(int v) const {
    const QRectF b = barRect();
    return b.left() + b.width() * v / 255.0;
  }
  void drag(double x) {  // the handle picked follows the pointer, the least never above the most
    const QRectF b = barRect();
    const int v = static_cast<int>(std::lround(std::clamp((x - b.left()) / b.width(), 0.0, 1.0) * 255));
    if (active_ == 0) from_->setValue(std::min(v, to()));
    else to_->setValue(std::max(v, from()));
    update();
  }
  QSpinBox *from_, *to_;
  int active_ = 1;
};
