// 3D view of the build platform and the models on it (OpenGL 3.3 core).
#pragma once

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <memory>
#include <vector>

#include "Scene.h"

class Viewport : public QOpenGLWidget, protected QOpenGLFunctions {
  Q_OBJECT
 public:
  explicit Viewport(Scene* scene, QWidget* parent = nullptr);
  ~Viewport() override;

  void setPrinter(const rs::PrinterProfile& p);
  // 0 isometric, 1 top, 2 front, 3 left
  void setPreset(int preset);

 signals:
  void picked(int index);

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;

 private:
  struct Gpu {
    std::unique_ptr<QOpenGLBuffer> vbo;
    int vertices = 0;
  };
  struct Ray {
    QVector3D origin, dir;
  };

  void rebuild();
  Gpu upload(const std::vector<float>& data);
  void draw(const Gpu& g, GLenum mode, const QVector4D& color, bool flat);
  QMatrix4x4 viewMatrix() const;
  QMatrix4x4 projMatrix() const;
  Ray rayAt(const QPoint& p) const;
  int pick(const QPoint& p) const;

  Scene* scene_;
  rs::PrinterProfile printer_;
  bool dirty_ = true;
  bool glReady_ = false;

  QOpenGLShaderProgram prog_;
  QOpenGLVertexArrayObject vao_;
  Gpu platform_, grid_, volume_;
  std::vector<Gpu> models_;

  float yaw_ = -55.f, pitch_ = 32.f, dist_ = 520.f;
  QVector3D target_{0, 0, 25};
  QPoint lastPos_, pressPos_;
  bool moved_ = false;
};
