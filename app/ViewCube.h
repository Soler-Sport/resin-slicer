// Orientation cube in the corner of the 3D view: shows the camera direction, a click on a face snaps the view.
#pragma once

#include <QPolygonF>
#include <QVector3D>
#include <QTransform>
#include <QWidget>
#include <vector>

class ViewCube : public QWidget {
  Q_OBJECT
 public:
  explicit ViewCube(QWidget* parent = nullptr);

  // The camera as Viewport keeps it: direction towards the eye and the screen's up (any orientation, upside down too).
  void setCamera(const QVector3D& eyeDir, const QVector3D& up);

 signals:
  // Face index = Viewport preset: 1 top, 2 front, 3 left, 4 back, 5 right, 6 bottom.
  void faceClicked(int preset);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  struct Face {
    int preset = 0;
    QPolygonF poly;
    double depth = 0;
    QTransform text;  // maps a 100 x 100 square centred on the origin (y down) onto the face, so a label lies on it
  };
  std::vector<Face> visibleFaces() const;
  int faceAt(const QPointF& p) const;

  QVector3D eye_{-0.486f, -0.695f, 0.530f}, up_{0.304f, 0.434f, 0.848f};
  int hover_ = 0;
};
