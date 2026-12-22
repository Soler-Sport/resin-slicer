#include "LayerView.h"
#include "Lang.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

LayerView::LayerView(QWidget* parent) : QWidget(parent) {
  setMinimumSize(320, 160);
  setCursor(Qt::OpenHandCursor);
}

void LayerView::resetView() {
  zoom_ = 1.0;
  pan_ = {};
  update();
}

QRectF LayerView::fitRect() const {
  const QSizeF s = QSizeF(img_.size()).scaled(QSizeF(size() - QSize(8, 8)), Qt::KeepAspectRatio);
  return QRectF(QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s);
}

QRectF LayerView::shownRect() const {
  const QRectF fit = fitRect();
  const QSizeF s = fit.size() * zoom_;
  return QRectF(QPointF(width() / 2.0 - s.width() / 2 + pan_.x(), height() / 2.0 - s.height() / 2 + pan_.y()), s);
}

void LayerView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), QColor("#0d1014"));
  if (img_.isNull()) {
    p.setPen(QColor("#5d6675"));
    p.drawText(rect(), Qt::AlignCenter, lang::tr("common.noModels"));
    return;
  }
  const QRectF r = shownRect();
  p.setClipRect(rect());
  // smooth while the picture is reduced or only slightly enlarged, hard pixels once zoomed in to inspect them
  p.setRenderHint(QPainter::SmoothPixmapTransform, r.width() < img_.width() * 2.0);
  p.drawImage(r, img_);
  p.setPen(QColor("#2b323d"));
  p.drawRect(r.adjusted(-1, -1, 0, 0));
  // split between the two image sections the file stores
  p.setPen(QPen(QColor("#20252e"), 1, Qt::DashLine));
  p.drawLine(QPointF(r.center().x(), r.top()), QPointF(r.center().x(), r.bottom()));
  // the islands of the layer: a frame around each, never smaller than a few screen pixels so a tiny one shows
  const double kx = r.width() / img_.width(), ky = r.height() / img_.height();
  for (size_t i = 0; i < marks_.size(); ++i) {
    const QRectF& m = marks_[i];
    QRectF f(r.left() + m.left() * kx, r.top() + m.top() * ky, m.width() * kx, m.height() * ky);
    constexpr double kMinSide = 12, kRoom = 3;
    const double gx = std::max(0.0, kMinSide - f.width()) / 2 + kRoom, gy = std::max(0.0, kMinSide - f.height()) / 2 + kRoom;
    f.adjust(-gx, -gy, gx, gy);
    const bool current = static_cast<int>(i) == currentMark_;
    p.setPen(QPen(QColor(current ? "#ff4d4f" : "#e5534b"), current ? 2.5 : 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRect(f);
  }
  p.setClipping(false);
  if (!caption_.isEmpty()) {
    p.setPen(QColor("#8791a1"));
    p.drawText(rect().adjusted(12, 0, -12, -8), Qt::AlignLeft | Qt::AlignBottom, caption_);
  }
  if (zoom_ > 1.001) {
    p.setPen(QColor("#8791a1"));
    p.drawText(rect().adjusted(12, 8, -12, 0), Qt::AlignRight | Qt::AlignTop,
               QString("%1%").arg(qRound(zoom_ * 100)));
  }
}

void LayerView::wheelEvent(QWheelEvent* e) {
  if (img_.isNull()) return;
  const double factor = std::pow(1.0015, e->angleDelta().y());
  const double nz = std::clamp(zoom_ * factor, 1.0, 64.0);
  if (nz == zoom_) return;
  // keep the point under the cursor where it is
  const QPointF c(width() / 2.0 + pan_.x(), height() / 2.0 + pan_.y());
  const QPointF d = e->position() - c;
  const double k = nz / zoom_;
  pan_ = pan_ + d - d * k;
  zoom_ = nz;
  if (zoom_ <= 1.0) pan_ = {};
  update();
  e->accept();
}

void LayerView::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && zoom_ > 1.0) {
    dragging_ = true;
    dragFrom_ = e->pos();
    setCursor(Qt::ClosedHandCursor);
  }
}

void LayerView::mouseMoveEvent(QMouseEvent* e) {
  if (!dragging_) return;
  pan_ += QPointF(e->pos() - dragFrom_);
  dragFrom_ = e->pos();
  update();
}

void LayerView::mouseReleaseEvent(QMouseEvent*) {
  dragging_ = false;
  setCursor(Qt::OpenHandCursor);
}

void LayerView::mouseDoubleClickEvent(QMouseEvent*) { resetView(); }
