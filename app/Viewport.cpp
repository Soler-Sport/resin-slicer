#include "Viewport.h"

#include <QMouseEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

constexpr float kDeg = 3.14159265f / 180.f;

const char* kVert = R"(#version 330 core
layout(location=0) in vec3 pos;
layout(location=1) in vec3 nrm;
uniform mat4 mvp;
out vec3 vN;
void main() { vN = nrm; gl_Position = mvp * vec4(pos, 1.0); }
)";

const char* kFrag = R"(#version 330 core
in vec3 vN;
uniform vec4 color;
uniform int flatColor;
uniform vec3 lightDir;
out vec4 frag;
void main() {
  if (flatColor == 1) { frag = color; return; }
  float l = abs(dot(normalize(vN), normalize(lightDir)));
  frag = vec4(color.rgb * (0.28 + 0.72 * l), color.a);
}
)";

void pushV(std::vector<float>& v, float x, float y, float z, float nx = 0, float ny = 0, float nz = 1) {
  v.insert(v.end(), {x, y, z, nx, ny, nz});
}

}  // namespace

Viewport::Viewport(Scene* scene, QWidget* parent) : QOpenGLWidget(parent), scene_(scene) {
  setMinimumSize(320, 240);
  setFocusPolicy(Qt::StrongFocus);
  connect(scene_, &Scene::changed, this, [this] {
    dirty_ = true;
    update();
  });
  connect(scene_, &Scene::selectionChanged, this, [this] { update(); });
}

Viewport::~Viewport() {
  makeCurrent();
  platform_ = Gpu();
  grid_ = Gpu();
  volume_ = Gpu();
  models_.clear();
  doneCurrent();
}

void Viewport::setPrinter(const rs::PrinterProfile& p) {
  printer_ = p;
  dirty_ = true;
  dist_ = static_cast<float>(std::max(p.sizeX, p.sizeY) * 1.7);
  update();
}

void Viewport::setPreset(int preset) {
  switch (preset) {
    case 1: yaw_ = -90.f; pitch_ = 89.f; break;
    case 2: yaw_ = -90.f; pitch_ = 2.f; break;
    case 3: yaw_ = 180.f; pitch_ = 2.f; break;
    default: yaw_ = -55.f; pitch_ = 32.f; break;
  }
  update();
}

void Viewport::initializeGL() {
  initializeOpenGLFunctions();
  prog_.addShaderFromSourceCode(QOpenGLShader::Vertex, kVert);
  prog_.addShaderFromSourceCode(QOpenGLShader::Fragment, kFrag);
  prog_.link();
  vao_.create();
  glReady_ = true;
  dirty_ = true;
}

void Viewport::resizeGL(int, int) {}

Viewport::Gpu Viewport::upload(const std::vector<float>& data) {
  Gpu g;
  g.vbo = std::make_unique<QOpenGLBuffer>(QOpenGLBuffer::VertexBuffer);
  g.vbo->create();
  g.vbo->bind();
  g.vbo->allocate(data.data(), static_cast<int>(data.size() * sizeof(float)));
  g.vbo->release();
  g.vertices = static_cast<int>(data.size() / 6);
  return g;
}

void Viewport::rebuild() {
  dirty_ = false;
  const float W = static_cast<float>(printer_.sizeX), H = static_cast<float>(printer_.sizeY),
              Z = static_cast<float>(printer_.sizeZ);
  std::vector<float> d;
  pushV(d, -W / 2, -H / 2, 0); pushV(d, W / 2, -H / 2, 0); pushV(d, W / 2, H / 2, 0);
  pushV(d, -W / 2, -H / 2, 0); pushV(d, W / 2, H / 2, 0); pushV(d, -W / 2, H / 2, 0);
  platform_ = upload(d);

  d.clear();
  for (float x = -std::floor(W / 20) * 10; x <= W / 2 + 0.01f; x += 10) {
    pushV(d, x, -H / 2, 0.05f); pushV(d, x, H / 2, 0.05f);
  }
  for (float y = -std::floor(H / 20) * 10; y <= H / 2 + 0.01f; y += 10) {
    pushV(d, -W / 2, y, 0.05f); pushV(d, W / 2, y, 0.05f);
  }
  grid_ = upload(d);

  d.clear();
  const float xs[2] = {-W / 2, W / 2}, ys[2] = {-H / 2, H / 2};
  for (int i = 0; i < 2; ++i)
    for (int j = 0; j < 2; ++j) {
      pushV(d, xs[i], ys[j], 0); pushV(d, xs[i], ys[j], Z);
    }
  for (float z : {0.f, Z}) {
    pushV(d, xs[0], ys[0], z); pushV(d, xs[1], ys[0], z);
    pushV(d, xs[1], ys[0], z); pushV(d, xs[1], ys[1], z);
    pushV(d, xs[1], ys[1], z); pushV(d, xs[0], ys[1], z);
    pushV(d, xs[0], ys[1], z); pushV(d, xs[0], ys[0], z);
  }
  volume_ = upload(d);

  models_.clear();
  for (int i = 0; i < scene_->count(); ++i) {
    const rs::Mesh& m = scene_->at(i).world;
    std::vector<float> v;
    v.reserve(m.t.size() * 18);
    for (const rs::Tri& t : m.t) {
      const rs::Vec3 &a = m.v[t.a], &b = m.v[t.b], &c = m.v[t.c];
      rs::Vec3 n = rs::cross(b - a, c - a);
      const double l = rs::length(n);
      if (l > 0) n = n * (1.0 / l);
      for (const rs::Vec3* p : {&a, &b, &c})
        pushV(v, static_cast<float>(p->x), static_cast<float>(p->y), static_cast<float>(p->z), static_cast<float>(n.x),
              static_cast<float>(n.y), static_cast<float>(n.z));
    }
    models_.push_back(upload(v));
  }
}

QMatrix4x4 Viewport::viewMatrix() const {
  const float cy = std::cos(pitch_ * kDeg), sy = std::sin(pitch_ * kDeg);
  const QVector3D eye = target_ + dist_ * QVector3D(cy * std::cos(yaw_ * kDeg), cy * std::sin(yaw_ * kDeg), sy);
  QMatrix4x4 v;
  v.lookAt(eye, target_, QVector3D(0, 0, 1));
  return v;
}

QMatrix4x4 Viewport::projMatrix() const {
  QMatrix4x4 p;
  p.perspective(38.f, static_cast<float>(width()) / std::max(1, height()), 5.f, 8000.f);
  return p;
}

void Viewport::draw(const Gpu& g, GLenum mode, const QVector4D& color, bool flat) {
  if (!g.vbo || g.vertices == 0) return;
  g.vbo->bind();
  prog_.setUniformValue("color", color);
  prog_.setUniformValue("flatColor", flat ? 1 : 0);
  prog_.enableAttributeArray(0);
  prog_.enableAttributeArray(1);
  prog_.setAttributeBuffer(0, GL_FLOAT, 0, 3, 6 * sizeof(float));
  prog_.setAttributeBuffer(1, GL_FLOAT, 3 * sizeof(float), 3, 6 * sizeof(float));
  glDrawArrays(mode, 0, g.vertices);
  g.vbo->release();
}

void Viewport::paintGL() {
  if (!glReady_) return;
  if (dirty_) rebuild();
  glClearColor(0.07f, 0.08f, 0.10f, 1.f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  prog_.bind();
  vao_.bind();
  const QMatrix4x4 mvp = projMatrix() * viewMatrix();
  prog_.setUniformValue("mvp", mvp);
  prog_.setUniformValue("lightDir", QVector3D(-0.4f, -0.6f, 0.8f));

  draw(platform_, GL_TRIANGLES, QVector4D(0.105f, 0.13f, 0.17f, 1.f), true);
  draw(grid_, GL_LINES, QVector4D(0.20f, 0.24f, 0.30f, 1.f), true);
  draw(volume_, GL_LINES, QVector4D(0.30f, 0.35f, 0.43f, 0.45f), true);

  for (size_t i = 0; i < models_.size(); ++i) {
    const ModelItem& it = scene_->at(static_cast<int>(i));
    if (!it.visible) continue;
    const bool sel = static_cast<int>(i) == scene_->selected();
    const bool outside = it.box.mn.x < -printer_.sizeX / 2 || it.box.mx.x > printer_.sizeX / 2 ||
                         it.box.mn.y < -printer_.sizeY / 2 || it.box.mx.y > printer_.sizeY / 2 ||
                         it.box.mx.z > printer_.sizeZ;
    QVector4D col = sel ? QVector4D(0.95f, 0.64f, 0.23f, 1.f) : QVector4D(0.56f, 0.70f, 0.88f, 1.f);
    if (outside) col = QVector4D(0.90f, 0.35f, 0.35f, 1.f);
    draw(models_[i], GL_TRIANGLES, col, false);
  }
  vao_.release();
  prog_.release();
}

QVector3D unproj(const QMatrix4x4& inv, float x, float y, float z) {
  const QVector4D p = inv * QVector4D(x, y, z, 1.f);
  return QVector3D(p.x(), p.y(), p.z()) / p.w();
}

Viewport::Ray Viewport::rayAt(const QPoint& p) const {
  const QMatrix4x4 inv = (projMatrix() * viewMatrix()).inverted();
  const float nx = 2.f * p.x() / std::max(1, width()) - 1.f;
  const float ny = 1.f - 2.f * p.y() / std::max(1, height());
  const QVector3D a = unproj(inv, nx, ny, -1.f), b = unproj(inv, nx, ny, 1.f);
  return {a, (b - a).normalized()};
}

int Viewport::pick(const QPoint& p) const {
  const Ray r = rayAt(p);
  int best = -1;
  double bestT = 1e300;
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible) continue;
    for (const rs::Tri& t : it.world.t) {
      const rs::Vec3 &a = it.world.v[t.a], &b = it.world.v[t.b], &c = it.world.v[t.c];
      const rs::Vec3 e1 = b - a, e2 = c - a;
      const rs::Vec3 d{r.dir.x(), r.dir.y(), r.dir.z()};
      const rs::Vec3 pv = rs::cross(d, e2);
      const double det = rs::dot(e1, pv);
      if (std::fabs(det) < 1e-12) continue;
      const rs::Vec3 tv = rs::Vec3{r.origin.x(), r.origin.y(), r.origin.z()} - a;
      const double u = rs::dot(tv, pv) / det;
      if (u < 0 || u > 1) continue;
      const rs::Vec3 qv = rs::cross(tv, e1);
      const double v = rs::dot(d, qv) / det;
      if (v < 0 || u + v > 1) continue;
      const double tt = rs::dot(e2, qv) / det;
      if (tt > 0 && tt < bestT) {
        bestT = tt;
        best = i;
      }
    }
  }
  return best;
}

void Viewport::mousePressEvent(QMouseEvent* e) {
  lastPos_ = pressPos_ = e->pos();
  moved_ = false;
}

void Viewport::mouseMoveEvent(QMouseEvent* e) {
  const QPoint d = e->pos() - lastPos_;
  lastPos_ = e->pos();
  if ((e->pos() - pressPos_).manhattanLength() > 4) moved_ = true;
  if (e->buttons() & Qt::RightButton) {
    yaw_ -= d.x() * 0.4f;
    pitch_ = std::clamp(pitch_ + d.y() * 0.4f, -89.f, 89.f);
    update();
  } else if (e->buttons() & Qt::MiddleButton) {
    const float k = dist_ * 0.0016f;
    const float cy = std::cos(yaw_ * kDeg), sy = std::sin(yaw_ * kDeg);
    target_ += QVector3D(sy * d.x() * k, -cy * d.x() * k, 0) + QVector3D(cy * d.y() * k, sy * d.y() * k, 0);
    update();
  }
}

void Viewport::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && !moved_) {
    const int i = pick(e->pos());
    scene_->select(i);
    emit picked(i);
  }
}

void Viewport::wheelEvent(QWheelEvent* e) {
  const float f = std::pow(0.9992f, static_cast<float>(e->angleDelta().y()));
  dist_ = std::clamp(dist_ * f, 40.f, 4000.f);
  update();
}
