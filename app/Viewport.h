// 3D view of the build platform and the models on it (OpenGL 3.3 core), with a transform gizmo.
#pragma once

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QRubberBand>
#include <map>
#include <memory>
#include <vector>

#include "Scene.h"

class QPainter;

class Viewport : public QOpenGLWidget, protected QOpenGLFunctions {
  Q_OBJECT
 public:
  // Which manipulator is drawn on the selection: arrows, rings or scale handles.
  enum class Tool { None, Move, Rotate, Scale };

  explicit Viewport(Scene* scene, QWidget* parent = nullptr);
  ~Viewport() override;

  // Sets the platform and frames all plates.
  void setPrinter(const rs::PrinterProfile& p);
  // 0 isometric, 1 top, 2 front, 3 left, 4 back, 5 right, 6 bottom; aimed at the middle of all plates
  void setPreset(int preset);
  // Centres the camera on the visible models.
  void fitAll();

  void setTool(Tool t);
  Tool tool() const { return tool_; }
  void setXray(bool on);
  bool xray() const { return xray_; }
  void setOrtho(bool on);
  bool ortho() const { return ortho_; }
  // Axis scale handles scale all three axes together.
  void setUniformScale(bool on) { uniformScale_ = on; }
  // Hides everything above this height (mm) so the inside of the models can be looked at layer by layer;
  // a negative value shows the models whole.
  void setClipHeight(double zMm);
  float yawDeg() const { return yaw_; }
  float pitchDeg() const { return pitch_; }
  // Text of the 3D scene, drawn by the layer over the view: "Перед" on the front strip of the table and the
  // letters of the origin axes.
  void paintLabels(QPainter& p) const;

 signals:
  void cameraChanged(float yawDeg, float pitchDeg);
  void picked(int index);
  // Right click without turning the camera: plate under the cursor (-1 outside all plates).
  void plateMenuRequested(int plate, const QPoint& globalPos);
  // Live readout while a gizmo handle is dragged; empty when the drag ends.
  void gizmoInfo(const QString& text);

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  struct Gpu {
    std::unique_ptr<QOpenGLBuffer> vbo;
    int vertices = 0;
  };
  struct Ray {
    QVector3D origin, dir;
  };
  struct Part {
    QVector4D color;
    std::vector<float> v;
  };
  struct Drag {
    bool active = false, moved = false;
    int handle = -1;
    Tool tool = Tool::None;
    QVector3D anchor, pivot, axis, u, v, hit0;
    QPointF center2d;
    double s0 = 0, ang0 = 0, lastAng = 0, accum = 0, d0 = 1, len = 1, minZ = 0;
    // result so far
    QVector3D delta;
    double degrees = 0;
    QVector3D factors{1, 1, 1};
  };

  // The plates lie side by side as in OrcaSlicer, in rows of ceil(sqrt(n)). The camera works in the coordinates
  // of the current plate; plate p is drawn shifted by plateShift(p) = its place minus the current plate's place.
  QVector3D platePlace(int p) const;
  QVector3D plateShift(int p) const { return platePlace(p) - platePlace(scene_->currentPlate()); }
  int plateAt(const QPoint& pos) const;  // the plate under the cursor (on the ground), -1 outside all
  int plateAtPoint(const QVector3D& ground) const;
  QVector3D allPlatesCenter() const;      // in the current plate's coordinates
  float allPlatesDist() const;            // camera distance that frames all plates
  void platesChanged();                   // keeps the camera still when the current plate changes
  // Ends a move of the selection by `delta`: dropped on another plate it moves there.
  void commitMove(const QVector3D& delta);

  void rebuild();
  Gpu upload(const std::vector<float>& data);
  void draw(const Gpu& g, GLenum mode, const QVector4D& color, bool flat);
  QMatrix4x4 drawMatrix(const ModelItem& it) const;  // the placement to draw a model with, including a running drag
  QMatrix4x4 viewMatrix() const;
  QMatrix4x4 projMatrix() const;
  QVector3D eyePos() const;
  Ray rayAt(const QPoint& p) const;
  int pick(const QPoint& p) const;

  // gizmo
  bool gizmoAnchor(QVector3D& a) const;
  float gizmoLen(const QVector3D& anchor) const;
  QPointF project(const QMatrix4x4& vp, const QVector3D& w) const;
  int hitTest(const QPoint& p) const;
  void buildGizmo(std::vector<Part>& parts) const;
  void drawGizmo();
  void beginDrag(int handle, const QPoint& pos);
  void updateDrag(const QPoint& pos, Qt::KeyboardModifiers mods);
  void endDrag(bool commit);

  // Dragging a model itself over the platform (left button on a model) and the selection rectangle.
  struct ModelDrag {
    bool pending = false, active = false;
    QVector3D hit0, delta;
    double planeZ = 0;
  };
  int pickHit(const QPoint& p, QVector3D* hit) const;
  void updateModelDrag(const QPoint& pos, Qt::KeyboardModifiers mods);
  void endModelDrag(bool commit);
  void finishBand(Qt::KeyboardModifiers mods);
  bool previewOn() const { return (drag_.active && drag_.moved) || mdrag_.active; }

  ModelDrag mdrag_;
  QRubberBand* band_ = nullptr;
  bool banding_ = false;

  Scene* scene_;
  rs::PrinterProfile printer_;
  bool dirty_ = true;
  bool glReady_ = false;

  QOpenGLShaderProgram prog_;
  QOpenGLVertexArrayObject vao_;
  Gpu originAxis_[3];  // X, Y and Z arrows in the front left corner of the platform
  Gpu frame_, frameBorder_;  // the front strip of the table that carries the "Перед" label
  QWidget* labels_ = nullptr;  // transparent layer over the view that draws the text
  Gpu platform_, grid_, border_, volume_, cap_;  // cap_: a big flat quad that fills the section at the layer slider
  struct BaseGpu {
    std::weak_ptr<rs::Mesh> owner;  // detects a freed mesh whose address was reused
    Gpu gpu;
  };
  std::map<const rs::Mesh*, BaseGpu> baseGpu_;

  float yaw_ = -55.f, pitch_ = 32.f, dist_ = 900.f;
  QVector3D target_{0, 0, 0};
  QVector3D lastPlace_;  // the place of the current plate when the view last saw it
  int lastPlateCount_ = 1;
  QPoint lastPos_, pressPos_;
  bool moved_ = false;
  bool xray_ = false, ortho_ = false, uniformScale_ = true;
  float clipZ_ = 1e9f;

  Tool tool_ = Tool::None;
  int hover_ = -1;
  Drag drag_;
  QMatrix4x4 preview_;  // applied to the selected models while a gizmo drag is in progress
};
