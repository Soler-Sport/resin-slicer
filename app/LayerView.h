// Shows one rasterised layer the way the printer's LCD would display it.
#pragma once

#include <QImage>
#include <QRectF>
#include <QWidget>
#include <vector>

class LayerView : public QWidget {
  Q_OBJECT
 public:
  explicit LayerView(QWidget* parent = nullptr);
  void setImage(const QImage& img) {
    img_ = img;
    update();
  }
  void setCaption(const QString& s) {
    caption_ = s;
    update();
  }
  // Frames drawn over the picture (islands), in its pixels; `current` is drawn bolder (-1: none).
  void setMarks(std::vector<QRectF> marks, int current) {
    marks_ = std::move(marks);
    currentMark_ = current;
    update();
  }
  QSize sizeHint() const override { return {760, 320}; }
  void resetView();

 protected:
  void paintEvent(QPaintEvent*) override;
  void wheelEvent(QWheelEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;

 private:
  QRectF fitRect() const;  // where the whole image sits at zoom 1
  QRectF shownRect() const;
  QImage img_;
  QString caption_;
  std::vector<QRectF> marks_;
  int currentMark_ = -1;
  double zoom_ = 1.0;
  QPointF pan_;  // shift of the image centre from the widget centre, in pixels
  QPoint dragFrom_;
  bool dragging_ = false;
};
