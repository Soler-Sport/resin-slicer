#include "LayerView.h"

#include <QPainter>

LayerView::LayerView(QWidget* parent) : QWidget(parent) { setMinimumSize(320, 160); }

void LayerView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), QColor("#0d1014"));
  if (img_.isNull()) {
    p.setPen(QColor("#5d6675"));
    p.drawText(rect(), Qt::AlignCenter, QString::fromUtf8("Добавьте модель на платформу, чтобы увидеть слои"));
    return;
  }
  QSize s = img_.size().scaled(size() - QSize(8, 8), Qt::KeepAspectRatio);
  QRect r(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.drawImage(r, img_);
  p.setPen(QColor("#2b323d"));
  p.drawRect(r.adjusted(-1, -1, 0, 0));
  // split between the two image sections the file stores
  p.setPen(QPen(QColor("#20252e"), 1, Qt::DashLine));
  p.drawLine(r.center().x(), r.top(), r.center().x(), r.bottom());
  if (!caption_.isEmpty()) {
    p.setPen(QColor("#8791a1"));
    p.drawText(r.adjusted(8, 0, -8, -6), Qt::AlignLeft | Qt::AlignBottom, caption_);
  }
}
