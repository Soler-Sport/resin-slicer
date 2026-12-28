#include "Viewport.h"
#include "Profile.h"
#include "Theme.h"
#include "ThemeColors.h"

#include <QApplication>
#include <QCursor>
#include <QLabel>
#include <QPointer>
#include "Lang.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QQuaternion>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>
#include <QWheelEvent>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

#include "rs/parallel.h"

namespace {

constexpr float kDeg = 3.14159265f / 180.f;
constexpr float kFov = 24.f;  // narrow field of view keeps verticals nearly parallel
constexpr double kPi = 3.14159265358979323846;
constexpr int kViewSamples = 4;  // MSAA of the 3D view's framebuffer
const QVector4D kHoleColor(0.95f, 0.55f, 0.15f, 1.f);  // drain holes are cut when slicing: the view marks them

using V3 = QVector3D;

std::vector<float> smoothVertices(const rs::Mesh& m);

// Whether the ray from o along d can reach the box closer than maxT (slab test, with a little room around the box).
bool rayMeetsBox(const rs::Vec3& o, const rs::Vec3& d, const rs::Box& b, double maxT) {
  if (!b.valid()) return false;
  constexpr double kRoom = 1e-3;
  double t0 = 0, t1 = maxT;
  const double origin[3] = {o.x, o.y, o.z}, dir[3] = {d.x, d.y, d.z};
  const double lo[3] = {b.mn.x - kRoom, b.mn.y - kRoom, b.mn.z - kRoom}, hi[3] = {b.mx.x + kRoom, b.mx.y + kRoom, b.mx.z + kRoom};
  for (int a = 0; a < 3; ++a) {
    if (std::fabs(dir[a]) < 1e-12) {
      if (origin[a] < lo[a] || origin[a] > hi[a]) return false;
      continue;
    }
    double enter = (lo[a] - origin[a]) / dir[a], leave = (hi[a] - origin[a]) / dir[a];
    if (enter > leave) std::swap(enter, leave);
    t0 = std::max(t0, enter);
    t1 = std::min(t1, leave);
    if (t0 > t1) return false;
  }
  return true;
}

const char* kVert = R"(#version 330 core
layout(location=0) in vec3 pos;
layout(location=1) in vec3 nrm;
uniform mat4 mvp;
uniform mat4 model;
uniform mat3 nmat;
out vec3 vN;
out vec3 vP;
out float vZ;
void main() {
  vec4 w = model * vec4(pos, 1.0);
  vN = nmat * nrm;
  vP = w.xyz;
  vZ = w.z;
  gl_Position = mvp * w;
}
)";

const char* kFrag = R"(#version 330 core
in vec3 vN;
in vec3 vP;
in float vZ;
uniform vec4 color;
uniform int flatColor;
uniform vec3 lightDir;
uniform float clipZ;
uniform int overhangs;
uniform float checkCell; // the side of a square of the overhang checker, mm
uniform int lit;         // 0 the plain light of gizmo parts, 1 Shadow, 2 Detail
uniform int orthoView;
uniform vec3 eye;
uniform vec3 viewDir;    // towards the eye
uniform vec3 keyDir;     // the main light: at the camera, a little to the right and up
uniform float layerH;    // > 0: the print layers show on the walls as thin dark lines
uniform int faceNormals; // 1: the facets as they are (Detail, wireframe, overhangs), not the smooth vertex normals
out vec4 frag;
// The border between two layers: a thin dark line while the layers are 2 px or more apart (on upright walls too,
// where there are no steps to show them).
float layerLines(vec3 n) {
  if (layerH <= 0.0 || abs(n.z) > 0.98) return 1.0;  // a flat top or bottom would turn dark as a whole
  float t = vZ / layerH;
  float w = fwidth(t);                                 // layers per pixel
  float d = 0.5 - abs(fract(t) - 0.5);                 // distance to the nearest layer border, in layers
  float line = 1.0 - smoothstep(0.0, max(w, 1e-4), d);
  return mix(1.0, 0.65, line * clamp(2.0 - 4.0 * w, 0.0, 1.0));
}
// How much of [0, x] (in layers) is riser, when each layer starts with a riser of `r` of its height.
float riserUpTo(float x, float r) { return floor(x) * r + min(fract(x), r); }
// A slope prints as a stair: in each layer an upright riser (normal `rn`, sideways) and a flat tread (`tn`, up or
// down), the riser's share of the slope growing with its steepness. Returns the share of this pixel that is riser:
// exact over the pixel's height, so the steps are sharp close up and their light averages out when layers get finer
// than a pixel (a terraced slope still looks unlike a smooth one), without moire.
float stair(vec3 n, out vec3 rn, out vec3 tn) {
  float t = vZ / max(layerH, 1e-6);
  float w = max(fwidth(t), 1e-4);                      // layers per pixel
  rn = n;
  tn = n;
  float hz = length(n.xy);
  if (layerH <= 0.0 || hz < 0.02 || hz > 0.98) return 0.0;  // flat or upright: no steps
  rn = vec3(n.xy / hz, 0.0);
  tn = vec3(0.0, 0.0, n.z > 0.0 ? 1.0 : -1.0);
  float r = hz / (hz + abs(n.z));
  return (riserUpTo(t + 0.5 * w, r) - riserUpTo(t - 0.5 * w, r)) / w;
}
void main() {
  if (vZ > clipZ) discard;
  if (flatColor == 1) { frag = color; return; }
  vec3 n = normalize(vN);
  if (faceNormals == 1) {  // the plane of the triangle, turned to the side its vertex normals are on
    vec3 f = normalize(cross(dFdx(vP), dFdy(vP)));
    n = dot(f, n) < 0.0 ? -f : f;
  }
  float layer = layerLines(n);
  float l = abs(dot(n, normalize(lightDir)));
  vec3 c = color.rgb;
  if (overhangs == 1) {  // the limits of the Default support preset: cos 50 and cos 80 degrees from straight down
    // a checker fixed on the model, seen from the plate below: every overhang looks down, so one projection fits all;
    // picking the plane per pixel flickered on meshes stepped finer than a pixel, where the normal jumps between pixels
    vec2 q = floor(vP.xy / checkCell);
    bool odd = mod(q.x + q.y, 2.0) >= 1.0;
    if (-n.z > 0.1736) c = odd ? vec3(0.98, 0.80, 0.20) : vec3(0.93, 0.55, 0.15);  // yellow and orange
    if (-n.z > 0.6428) c = odd ? vec3(0.93, 0.55, 0.15) : vec3(0.88, 0.24, 0.20);  // orange and red
  }
  if (lit != 0) {
    vec3 V = orthoView == 1 ? viewDir : normalize(eye - vP);
    if (dot(n, V) < 0.0) n = -n;  // the side seen: open meshes, and mirrored models keep their normals
    vec3 rn, tn;
    float riser = stair(n, rn, tn);    // matte, no highlight: fitted to the three faces of a cube in the reference (1.00, 0.92, 0.54 of the brightest)
    // the riser is the inner corner of its step and gets less light: the stripes show whichever way the camera looks
    float k = mix(max(dot(tn, keyDir), 0.0), 0.7 * max(dot(rn, keyDir), 0.0), riser);
    vec3 shade = c * (0.35 + 0.89 * k);
    if (lit == 2) shade *= vec3(0.96, 0.95, 0.97);  // the reference is a little darker and cooler here
    frag = vec4(shade * layer, color.a);
    return;
  }
  frag = vec4(c * (0.28 + 0.72 * l) * layer, color.a);
}
)";

void pushV(std::vector<float>& v, float x, float y, float z, float nx = 0, float ny = 0, float nz = 1) {
  v.insert(v.end(), {x, y, z, nx, ny, nz});
}

void pushTri(std::vector<float>& v, const V3& a, const V3& b, const V3& c) {
  for (const V3* p : {&a, &b, &c}) pushV(v, p->x(), p->y(), p->z());
}

// Two unit vectors perpendicular to `axis` (and to each other) with u x v = axis.
void basisFor(const V3& axis, V3& u, V3& v) {
  const V3 h = std::fabs(axis.z()) < 0.9f ? V3(0, 0, 1) : V3(1, 0, 0);
  u = V3::crossProduct(h, axis).normalized();
  v = V3::crossProduct(axis, u);
}

void addTube(std::vector<float>& out, const V3& a, const V3& b, float r, int sides = 8) {
  V3 axis = b - a;
  if (axis.length() < 1e-6f) return;
  axis.normalize();
  V3 u, v;
  basisFor(axis, u, v);
  for (int k = 0; k < sides; ++k) {
    const float t0 = 2.f * static_cast<float>(kPi) * k / sides, t1 = 2.f * static_cast<float>(kPi) * (k + 1) / sides;
    const V3 o0 = (std::cos(t0) * u + std::sin(t0) * v) * r, o1 = (std::cos(t1) * u + std::sin(t1) * v) * r;
    pushTri(out, a + o0, b + o0, b + o1);
    pushTri(out, a + o0, b + o1, a + o1);
  }
}

void addCone(std::vector<float>& out, const V3& base, const V3& tip, float r, int sides = 14) {
  V3 axis = (tip - base).normalized();
  V3 u, v;
  basisFor(axis, u, v);
  for (int k = 0; k < sides; ++k) {
    const float t0 = 2.f * static_cast<float>(kPi) * k / sides, t1 = 2.f * static_cast<float>(kPi) * (k + 1) / sides;
    const V3 o0 = (std::cos(t0) * u + std::sin(t0) * v) * r, o1 = (std::cos(t1) * u + std::sin(t1) * v) * r;
    pushTri(out, base + o0, base + o1, tip);
    pushTri(out, base, base + o1, base + o0);
  }
}

void addCube(std::vector<float>& out, const V3& c, float h) {
  const V3 p[8] = {c + V3(-h, -h, -h), c + V3(h, -h, -h), c + V3(h, h, -h), c + V3(-h, h, -h),
                   c + V3(-h, -h, h),  c + V3(h, -h, h),  c + V3(h, h, h),  c + V3(-h, h, h)};
  const int f[6][4] = {{0, 1, 2, 3}, {4, 7, 6, 5}, {0, 4, 5, 1}, {1, 5, 6, 2}, {2, 6, 7, 3}, {3, 7, 4, 0}};
  for (const auto& q : f) {
    pushTri(out, p[q[0]], p[q[1]], p[q[2]]);
    pushTri(out, p[q[0]], p[q[2]], p[q[3]]);
  }
}

void addSphere(std::vector<float>& out, const V3& c, float r, int rings = 8, int sectors = 12) {
  auto at = [&](int i, int j) {
    const float phi = static_cast<float>(kPi) * i / rings - static_cast<float>(kPi) / 2;
    const float t = 2.f * static_cast<float>(kPi) * j / sectors;
    return c + V3(std::cos(phi) * std::cos(t), std::cos(phi) * std::sin(t), std::sin(phi)) * r;
  };
  for (int i = 0; i < rings; ++i)
    for (int j = 0; j < sectors; ++j) {
      pushTri(out, at(i, j), at(i, j + 1), at(i + 1, j + 1));
      pushTri(out, at(i, j), at(i + 1, j + 1), at(i + 1, j));
    }
}

void addRing(std::vector<float>& out, const V3& center, const V3& axis, float radius, float tube, int n = 64) {
  V3 u, v;
  basisFor(axis, u, v);
  V3 prev = center + radius * u;
  for (int k = 1; k <= n; ++k) {
    const float t = 2.f * static_cast<float>(kPi) * k / n;
    const V3 cur = center + radius * (std::cos(t) * u + std::sin(t) * v);
    addTube(out, prev, cur, tube, 6);
    prev = cur;
  }
}

// A shade of the table and its lines, in the current theme.
QVector4D shade(const char* dark) {
  const QColor c = theme::neutral(QColor(dark));
  return QVector4D(c.redF(), c.greenF(), c.blueF(), 1.f);
}

QVector4D axisColor(int axis, bool hot) {
  static const QVector4D base[3] = {{0.92f, 0.32f, 0.32f, 1.f}, {0.36f, 0.78f, 0.38f, 1.f}, {0.33f, 0.55f, 0.95f, 1.f}};
  QVector4D c = base[axis];
  if (hot) c = QVector4D(c.x() * 0.4f + 0.6f, c.y() * 0.4f + 0.6f, c.z() * 0.4f + 0.6f, 1.f);
  return c;
}

V3 axisVec(int a) { return a == 0 ? V3(1, 0, 0) : (a == 1 ? V3(0, 1, 0) : V3(0, 0, 1)); }

double segDist(const QPointF& p, const QPointF& a, const QPointF& b) {
  const QPointF ab = b - a;
  const double l2 = ab.x() * ab.x() + ab.y() * ab.y();
  double t = l2 > 1e-9 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / l2 : 0.0;
  t = std::clamp(t, 0.0, 1.0);
  const QPointF q = a + ab * t;
  return std::hypot(p.x() - q.x(), p.y() - q.y());
}

// The plane handles of the move gizmo (white cubes between two arrows): 3 = XY, 5 = XZ, 6 = YZ.
constexpr int kPlaneHandles[] = {3, 5, 6};
void planeAxes(int handle, int& a, int& b) {
  a = handle == 6 ? 1 : 0;
  b = handle == 3 ? 1 : 2;
}

// Parameter s of the point on the line p0 + s*u (|u| = 1) that is closest to the ray.
double lineParam(const V3& rayOrigin, const V3& rayDir, const V3& p0, const V3& u) {
  const V3 w0 = p0 - rayOrigin;
  const double b = V3::dotProduct(u, rayDir), d = V3::dotProduct(u, w0), e = V3::dotProduct(rayDir, w0);
  const double den = 1.0 - b * b;
  if (std::fabs(den) < 1e-6) return 0;
  return (b * e - d) / den;
}

bool planeHit(const V3& rayOrigin, const V3& rayDir, const V3& point, const V3& normal, V3& out) {
  const double den = V3::dotProduct(normal, rayDir);
  if (std::fabs(den) < 1e-5) return false;
  const double t = V3::dotProduct(normal, point - rayOrigin) / den;
  if (t <= 0) return false;
  out = rayOrigin + rayDir * static_cast<float>(t);
  return true;
}

QString signedMm(double v) {
  const QString sign = v >= 0 ? QString("+") : QString::fromUtf8("−");
  return sign + QString::number(std::fabs(v), 'f', 1);
}

// The strip of the table in front of the platform that carries the "Перед" label, and the length of the origin axes.
float frameLip(const rs::PrinterProfile& p) { return std::clamp(static_cast<float>(p.sizeY) * 0.09f, 8.f, 16.f); }
float originLen(const rs::PrinterProfile& p) {
  return std::clamp(static_cast<float>(std::min(p.sizeX, p.sizeY)) * 0.12f, 15.f, 40.f);
}

// Transparent layer over the 3D view: the text is painted with QPainter on top of the finished picture.
class LabelLayer : public QWidget {
 public:
  explicit LabelLayer(Viewport* v) : QWidget(v), view_(v) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    view_->paintLabels(p);
  }

 private:
  Viewport* view_;
};

}  // namespace

Viewport::Viewport(Scene* scene, QWidget* parent) : QOpenGLWidget(parent), scene_(scene) {
  {  // 4x MSAA for the view's framebuffer only; the window's surface stays single-sampled (see main.cpp)
    QSurfaceFormat f = format();
    f.setSamples(kViewSamples);
    setFormat(f);
  }
  setAngles(-55.f, 32.f);
  setMinimumSize(320, 240);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  labels_ = new LabelLayer(this);
  connect(scene_, &Scene::changed, this, [this] {
    dirty_ = true;
    // picked supports that are gone (undo, another plate) leave the selection
    std::vector<std::pair<int, int>> keep;
    for (const auto& [m, k] : supSel_)
      if (m < scene_->count() && scene_->at(m).supports && k < static_cast<int>(scene_->at(m).supports->supports.size()))
        keep.push_back({m, k});
    if (keep.size() != supSel_.size()) {
      supSel_ = std::move(keep);
      emit supportSelectionChanged();
    }
    supSelDirty_ = true;
    update();
  });
  connect(scene_, &Scene::selectionChanged, this, [this] {
    if (drag_.active) endDrag(false);
    if (mdrag_.active) endModelDrag(false);
    update();
  });
  connect(scene_, &Scene::platesChanged, this, [this] {
    if (scene_->plateCount() != measurePlates_) {  // plates were added or removed: their models are numbered anew
      measurements_.clear();
      measureHaveA_ = false;
    }
    measurePlates_ = scene_->plateCount();
    emit platesChanged();
  });
}

// ------------------------------------------------------------------ plates

QVector3D Viewport::platePlace(int p) const {
  const int n = std::max(1, scene_->plateCount());
  const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
  const float stepX = static_cast<float>(printer_.sizeX) * 1.2f + 20.f;
  const float stepY = static_cast<float>(printer_.sizeY) * 1.2f + frameLip(printer_) + 20.f;
  return QVector3D(static_cast<float>(p % cols) * stepX, -static_cast<float>(p / cols) * stepY, 0.f);  // rows go to the front
}

int Viewport::plateAtPoint(const QVector3D& ground) const {
  const float hx = static_cast<float>(printer_.sizeX) / 2, hy = static_cast<float>(printer_.sizeY) / 2;
  for (int p = 0; p < scene_->plateCount(); ++p) {
    const V3 q = ground - plateShift(p);
    if (std::fabs(q.x()) <= hx && q.y() <= hy && q.y() >= -hy - frameLip(printer_)) return p;
  }
  return -1;
}

int Viewport::plateAt(const QPoint& pos) const {
  const Ray r = rayAt(pos);
  V3 hit;
  if (!planeHit(r.origin, r.dir, V3(0, 0, 0), V3(0, 0, 1), hit)) return -1;
  return plateAtPoint(hit);
}

QVector3D Viewport::allPlatesCenter() const {
  QVector3D lo = plateShift(0), hi = lo;
  for (int p = 1; p < scene_->plateCount(); ++p) {
    const QVector3D s = plateShift(p);
    lo = QVector3D(std::min(lo.x(), s.x()), std::min(lo.y(), s.y()), 0);
    hi = QVector3D(std::max(hi.x(), s.x()), std::max(hi.y(), s.y()), 0);
  }
  return (lo + hi) * 0.5f;
}

float Viewport::allPlatesDist() const {
  QVector3D lo = platePlace(0), hi = lo;
  for (int p = 1; p < scene_->plateCount(); ++p) {
    const QVector3D s = platePlace(p);
    lo = QVector3D(std::min(lo.x(), s.x()), std::min(lo.y(), s.y()), 0);
    hi = QVector3D(std::max(hi.x(), s.x()), std::max(hi.y(), s.y()), 0);
  }
  const float w = hi.x() - lo.x() + static_cast<float>(printer_.sizeX);
  const float h = hi.y() - lo.y() + static_cast<float>(printer_.sizeY);
  // half-extent / tan(fov/2), with margin for the isometric tilt
  return std::clamp(std::max(w, h) * 0.5f / std::tan(kFov * 0.5f * kDeg) * 1.15f, 40.f, 6000.f);
}

void Viewport::platesChanged() {
  if (drag_.active) endDrag(false);
  if (mdrag_.active || mdrag_.pending) endModelDrag(false);
  const QVector3D place = platePlace(scene_->currentPlate());
  if (scene_->plateCount() != lastPlateCount_) {  // a plate came or went: show them all
    lastPlateCount_ = scene_->plateCount();
    target_ = allPlatesCenter();
    dist_ = allPlatesDist();
  } else {
    target_ += lastPlace_ - place;  // another plate became current: the picture stays where it is
  }
  lastPlace_ = place;
  dirty_ = true;
  update();
}

void Viewport::setSupportView(int view) {
  SupportSet::view = view;
  dirty_ = supSelDirty_ = true;
  update();
}

void Viewport::commitMove(const QVector3D& delta) {
  const rs::Box b = scene_->selectionBox();
  if (b.valid()) {
    const rs::Vec3 c = b.center();
    const int p = plateAtPoint(V3(static_cast<float>(c.x), static_cast<float>(c.y), 0.f) + V3(delta.x(), delta.y(), 0.f));
    if (p >= 0 && p != scene_->currentPlate()) {  // dropped on another plate: moved there, same place on screen
      const QVector3D d = delta - plateShift(p);
      scene_->moveSelectedToPlate(p, d.x(), d.y());
      return;
    }
  }
  scene_->translateSelected({delta.x(), delta.y(), delta.z()});
}

Viewport::~Viewport() {
  makeCurrent();
  platform_ = Gpu();
  grid_ = Gpu();
  border_ = Gpu();
  for (Gpu& g : originAxis_) g = Gpu();
  frame_ = Gpu();
  frameBorder_ = Gpu();
  volume_ = Gpu();
  cap_ = Gpu();
  baseGpu_.clear();
  doneCurrent();
}

void Viewport::setPrinter(const rs::PrinterProfile& p) {
  printer_ = p;
  dirty_ = true;
  dist_ = allPlatesDist();
  target_ = allPlatesCenter();
  lastPlace_ = platePlace(scene_->currentPlate());
  lastPlateCount_ = scene_->plateCount();
  update();
}

void Viewport::setAngles(float yawDeg, float pitchDeg) {
  const float cp = std::cos(pitchDeg * kDeg), sp = std::sin(pitchDeg * kDeg);
  eyeDir_ = QVector3D(cp * std::cos(yawDeg * kDeg), cp * std::sin(yawDeg * kDeg), sp).normalized();
  // up: world Z as seen by the camera; straight from above or below, the far edge of the plate (yaw -90) is up
  up_ = QVector3D(-sp * std::cos(yawDeg * kDeg), -sp * std::sin(yawDeg * kDeg), cp).normalized();
}

void Viewport::setPreset(int preset) {
  switch (preset) {
    case 1: setAngles(-90.f, 90.f); break;   // top
    case 2: setAngles(-90.f, 2.f); break;    // front
    case 3: setAngles(180.f, 2.f); break;    // left
    case 4: setAngles(90.f, 2.f); break;     // back
    case 5: setAngles(0.f, 2.f); break;      // right
    case 6: setAngles(-90.f, -90.f); break;  // bottom
    case 7: setAngles(-45.f, 35.2644f); break;  // true isometric: every axis equally foreshortened
    default: setAngles(-55.f, 32.f); break;
  }
  target_ = allPlatesCenter();
  update();
  emit cameraChanged(eyeDir_, up_);
}

void Viewport::fitAll() {
  const rs::Box b = scene_->combinedBox();
  if (!b.valid()) {
    setPrinter(printer_);
    return;
  }
  const rs::Vec3 c = b.center(), s = b.size();
  target_ = V3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z));
  const float r = 0.5f * static_cast<float>(rs::length(s));
  dist_ = std::clamp(std::max(150.f, r / std::tan(kFov * 0.5f * kDeg) * 1.25f), 40.f, 4000.f);
  update();
}

void Viewport::setTool(Tool t) {
  if (drag_.active) endDrag(false);
  tool_ = t;
  hover_ = -1;
  update();
}

void Viewport::setXray(bool on) {
  xray_ = on;
  update();
}

void Viewport::setOrtho(bool on) {
  ortho_ = on;
  update();
}

void Viewport::setLight(Light l) {
  light_ = l;
  update();
}

void Viewport::setShading(Shading s) {
  shading_ = s;
  update();
}

QVector3D Viewport::limitMove(const QVector3D& wanted, const QVector3D& last) {
  if (freeOverlap_) return wanted;
  if (!guard_) {
    const profile::Scope guardNote("guard");
    guard_ = std::make_unique<OverlapGuard>(scene_->overlapGuard());
    guardStartsClear_ = !guard_->hits(0, 0);
  }
  if (!guardStartsClear_ || !guard_->hits(wanted.x(), wanted.y())) return wanted;
  if (!guard_->hits(wanted.x(), last.y())) return QVector3D(wanted.x(), last.y(), wanted.z());
  if (!guard_->hits(last.x(), wanted.y())) return QVector3D(last.x(), wanted.y(), wanted.z());
  return QVector3D(last.x(), last.y(), wanted.z());
}

void Viewport::initializeGL() {
  initializeOpenGLFunctions();
  polygonMode_ = reinterpret_cast<decltype(polygonMode_)>(context()->getProcAddress("glPolygonMode"));
  prog_.addShaderFromSourceCode(QOpenGLShader::Vertex, kVert);
  prog_.addShaderFromSourceCode(QOpenGLShader::Fragment, kFrag);
  prog_.link();
  vao_.create();
  glReady_ = true;
  dirty_ = true;
}

void Viewport::resizeGL(int, int) {
  if (advHint_ && advHint_->isVisible()) advHint_->move(16, height() - advHint_->height() - 16);
  if (labels_) labels_->setGeometry(rect());
}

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
  {
    const float R = 4000.f;
    pushV(d, -R, -R, 0); pushV(d, R, -R, 0); pushV(d, R, R, 0);
    pushV(d, -R, -R, 0); pushV(d, R, R, 0); pushV(d, -R, R, 0);
  }
  cap_ = upload(d);

  d.clear();
  for (float x = -std::floor(W / 20) * 10; x <= W / 2 + 0.01f; x += 10) {
    pushV(d, x, -H / 2, 0.05f); pushV(d, x, H / 2, 0.05f);
  }
  for (float y = -std::floor(H / 20) * 10; y <= H / 2 + 0.01f; y += 10) {
    pushV(d, -W / 2, y, 0.05f); pushV(d, W / 2, y, 0.05f);
  }
  grid_ = upload(d);

  d.clear();
  {
    const float c[4][2] = {{-W / 2, -H / 2}, {W / 2, -H / 2}, {W / 2, H / 2}, {-W / 2, H / 2}};
    for (int i = 0; i < 4; ++i) {
      pushV(d, c[i][0], c[i][1], 0.08f);
      pushV(d, c[(i + 1) % 4][0], c[(i + 1) % 4][1], 0.08f);
    }
  }
  border_ = upload(d);

  usable_ = Gpu();
  if (printer_.area.enabled) {  // the usable part of the plate: a dashed rectangle
    double x0, y0, x1, y1;
    printer_.usableArea(x0, y0, x1, y1);
    d.clear();
    auto dashes = [&](double ax, double ay, double bx, double by) {
      const double len = std::hypot(bx - ax, by - ay);
      for (double t = 0; t < len; t += 3.5) {
        const double e = std::min(len, t + 2.0);
        pushV(d, static_cast<float>(ax + (bx - ax) * t / len), static_cast<float>(ay + (by - ay) * t / len), 0.09f);
        pushV(d, static_cast<float>(ax + (bx - ax) * e / len), static_cast<float>(ay + (by - ay) * e / len), 0.09f);
      }
    };
    dashes(x0, y0, x1, y0);
    dashes(x1, y0, x1, y1);
    dashes(x1, y1, x0, y1);
    dashes(x0, y1, x0, y0);
    usable_ = upload(d);
  }

  for (int a = 0; a < 3; ++a) {
    d.clear();
    const float L = originLen(printer_);
    const V3 o(-W / 2, -H / 2, 0.3f), e = axisVec(a);
    addTube(d, o, o + e * (L * 0.82f), L * 0.028f, 8);
    addCone(d, o + e * (L * 0.78f), o + e * L, L * 0.08f, 12);
    originAxis_[a] = upload(d);
  }

  {
    const float lip = frameLip(printer_);
    d.clear();
    pushV(d, -W / 2, -H / 2, 0.02f); pushV(d, W / 2, -H / 2, 0.02f); pushV(d, W / 2, -H / 2 - lip, 0.02f);
    pushV(d, -W / 2, -H / 2, 0.02f); pushV(d, W / 2, -H / 2 - lip, 0.02f); pushV(d, -W / 2, -H / 2 - lip, 0.02f);
    frame_ = upload(d);
    d.clear();
    pushV(d, -W / 2, -H / 2, 0.06f); pushV(d, -W / 2, -H / 2 - lip, 0.06f);
    pushV(d, -W / 2, -H / 2 - lip, 0.06f); pushV(d, W / 2, -H / 2 - lip, 0.06f);
    pushV(d, W / 2, -H / 2 - lip, 0.06f); pushV(d, W / 2, -H / 2, 0.06f);
    frameBorder_ = upload(d);
  }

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

  // One GPU buffer per distinct mesh: copies of a model share it and only differ by their placement matrix, so
  // moving, copying or deleting models never re-uploads geometry.
  std::map<const rs::Mesh*, BaseGpu> next;
  std::vector<std::shared_ptr<rs::Mesh>> bases;  // of every plate: the others are drawn too
  for (int p = 0; p < scene_->plateCount(); ++p)
    for (const Scene::PlacedModel& m : scene_->plateModels(p)) {
      bases.push_back(m.base);
      if (m.supports) bases.push_back(m.supports);
      if (m.holes) bases.push_back(m.holes);
    }
  for (const std::shared_ptr<rs::Mesh>& base : bases) {
    if (!base || next.count(base.get())) continue;
    auto old = baseGpu_.find(base.get());
    if (old != baseGpu_.end() && !old->second.owner.expired()) {
      next[base.get()] = std::move(old->second);
      continue;
    }
    const rs::Mesh& m = *base;
    BaseGpu g;
    g.owner = base;
    if (m.t.size() < 300000) {  // supports, holes, small models: at once, so that an edit never blinks
      g.gpu = upload(smoothVertices(m));
    } else {  // the window stays responsive while a big model is prepared; it shows up when ready
      QPointer<Viewport> self(this);
      g.pending = std::async(std::launch::async, [base, self] {
        std::vector<float> p = smoothVertices(*base);
        QMetaObject::invokeMethod(qApp, [self] { if (self) self->update(); }, Qt::QueuedConnection);
        return p;
      });
    }
    next[base.get()] = std::move(g);
  }
  // a std::async future waits for its task when destroyed: entries dropped while still being made are parked
  for (auto& [mesh, b] : baseGpu_)
    if (b.pending.valid()) dropped_.push_back(std::move(b.pending));
  baseGpu_ = std::move(next);
  releaseDropped();

  // The faces of each model that lie on the plate (all three corners at z ~ 0, looking down), relative to its
  // position. Going over every triangle of every model after each change made a plate of copies lag: a copy takes
  // the buffer of the one it copies, and one that only moved keeps its own.
  std::map<QString, BottomGpu> nextBottom;
  std::vector<QString> keys(static_cast<size_t>(scene_->count()));
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.base || !it.box.valid() || it.box.mn.z >= 0.02) continue;
    const rs::Placement& pl = it.pl;
    const QString key = QString("%1 %2 %3 %4 %5 %6 %7 %8")
                            .arg(reinterpret_cast<quintptr>(it.base.get())).arg(pl.rotationDeg.x).arg(pl.rotationDeg.y)
                            .arg(pl.rotationDeg.z).arg(pl.scale.x).arg(pl.scale.y).arg(pl.scale.z).arg(pl.position.z, 0, 'g', 12);
    keys[static_cast<size_t>(i)] = key;
    if (nextBottom.count(key)) continue;
    if (auto old = bottomCache_.find(key); old != bottomCache_.end() && !old->second.owner.expired()) {
      nextBottom[key] = std::move(old->second);
      continue;
    }
    const rs::Mesh& w = *it.local;  // the shared mesh: its coordinates are the model's own, the plate at -position.z
    const double floor = 0.02 - pl.position.z;
    std::vector<uint8_t> down(w.t.size());  // found on all cores, gathered in order
    rs::parallelFor(w.t.size(), 50000, [&](size_t lo, size_t hi) {
      for (size_t j = lo; j < hi; ++j) {
        const rs::Vec3 &a = w.v[w.t[j].a], &b = w.v[w.t[j].b], &c = w.v[w.t[j].c];
        down[j] = a.z <= floor && b.z <= floor && c.z <= floor && rs::cross(b - a, c - a).z < 0;
      }
    });
    std::vector<float> v;
    for (size_t j = 0; j < w.t.size(); ++j)
      if (down[j])
        for (uint32_t k : {w.t[j].a, w.t[j].b, w.t[j].c})
          pushV(v, static_cast<float>(w.v[k].x), static_cast<float>(w.v[k].y), static_cast<float>(w.v[k].z), 0, 0, -1);
    BottomGpu b;
    b.owner = it.base;
    if (!v.empty()) b.gpu = upload(v);
    nextBottom[key] = std::move(b);
  }
  bottomCache_ = std::move(nextBottom);
  bottomGpu_.assign(static_cast<size_t>(scene_->count()), nullptr);
  for (size_t i = 0; i < keys.size(); ++i)
    if (!keys[i].isEmpty())
      if (const auto f = bottomCache_.find(keys[i]); f != bottomCache_.end() && f->second.gpu.vbo) bottomGpu_[i] = &f->second.gpu;
}

namespace {

// p' = R * (S * p) + position, with R = Rz * Ry * Rx (see rs::Mesh::placed).
QMatrix4x4 placementMatrix(const rs::Placement& pl) {
  QMatrix4x4 m;
  m.translate(static_cast<float>(pl.position.x), static_cast<float>(pl.position.y), static_cast<float>(pl.position.z));
  m.rotate(static_cast<float>(pl.rotationDeg.z), 0, 0, 1);
  m.rotate(static_cast<float>(pl.rotationDeg.y), 0, 1, 0);
  m.rotate(static_cast<float>(pl.rotationDeg.x), 1, 0, 0);
  m.scale(static_cast<float>(pl.scale.x), static_cast<float>(pl.scale.y), static_cast<float>(pl.scale.z));
  return m;
}

QMatrix4x4 itemMatrix(const ModelItem& it) { return placementMatrix(it.pl); }

}  // namespace

// What a selected model looks like while a gizmo drag is running. A scale is shown exactly as it will be applied
// (along the model's own axes, the position following the pivot); stretching the finished picture along the world
// axes would shear a model that is turned.
QMatrix4x4 Viewport::drawMatrix(const ModelItem& it) const {
  if (!previewOn() || !it.selected) return itemMatrix(it);
  if (drag_.active && drag_.tool == Tool::Scale) {
    rs::Placement pl = it.pl;
    const QVector3D f = drag_.factors, p = drag_.pivot;
    pl.scale = {pl.scale.x * f.x(), pl.scale.y * f.y(), pl.scale.z * f.z()};
    pl.position.x = p.x() + f.x() * (pl.position.x - p.x());
    pl.position.y = p.y() + f.y() * (pl.position.y - p.y());
    pl.position.z = p.z() + f.z() * (pl.position.z - p.z());
    return placementMatrix(pl);
  }
  return preview_ * itemMatrix(it);
}

const Viewport::Gpu* Viewport::supportGpu(const ModelItem& it) {
  if (!it.supports || !it.supports->mesh) return nullptr;
  const auto g = baseGpu_.find(it.supports->viewMesh().get());
  return g == baseGpu_.end() ? nullptr : &g->second.gpu;
}

// The supports are stored where they were made: shifted by the model's move since then, plus a running drag.
QMatrix4x4 Viewport::supportMatrix(const ModelItem& it) const {
  const rs::Vec3 d = Scene::supportShift(it);
  QMatrix4x4 m;
  m.translate(static_cast<float>(d.x), static_cast<float>(d.y), 0.f);
  if (previewOn() && it.selected && !(drag_.active && drag_.tool == Tool::Scale)) return preview_ * m;
  return m;
}

void Viewport::setClipHeight(double zMm) {
  const float z = zMm < 0 ? 1e9f : static_cast<float>(zMm);
  if (z == clipZ_) return;
  clipZ_ = z;
  pickMemo_.have = false;  // the same pixel may now see another face
  update();
}

void Viewport::setLayerHeight(double mm) {
  layerH_ = static_cast<float>(mm);
  update();
}

void Viewport::setShowLayers(bool on) {
  showLayers_ = on;
  update();
}

void Viewport::setAutoHideRaft(bool on) {
  autoHideRaft_ = on;
  update();
}

// The fade follows the height of the eye, not a switch: turning the camera back and forth at the edge of the plate
// moves it smoothly, nothing blinks. It runs over a few degrees of the turn at any zoom.
float Viewport::raftAlpha() const {
  if (!autoHideRaft_) return 1.f;
  const float fade = std::clamp(dist_ * 0.04f, 2.f, 40.f);  // mm under the plate where the rafts are gone
  const float t = std::clamp(1.f + eyePos().z() / fade, 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

void Viewport::setCopyGhosts(std::vector<rs::Vec3> offsets, int allowed) {
  if (offsets.empty() && copyGhosts_.empty()) return;
  copyGhosts_ = std::move(offsets);
  copyGhostsAllowed_ = allowed;
  update();
}

QVector3D Viewport::eyePos() const { return target_ + dist_ * eyeDir_; }

QMatrix4x4 Viewport::viewMatrix() const {
  QMatrix4x4 v;
  v.lookAt(eyePos(), target_, up_);
  return v;
}

QMatrix4x4 Viewport::projMatrix() const {
  QMatrix4x4 p;
  const float aspect = static_cast<float>(width()) / std::max(1, height());
  const float nearZ = std::min(10.f, dist_ * 0.2f);  // the close zoom must not cut away what is looked at
  if (ortho_) {
    const float hh = dist_ * std::tan(kFov * 0.5f * kDeg), hw = hh * aspect;
    p.ortho(-hw, hw, -hh, hh, nearZ, 10000.f);
  } else {
    p.perspective(kFov, aspect, nearZ, 10000.f);
  }
  return p;
}

void Viewport::draw(const Gpu& g, GLenum mode, const QVector4D& color, bool flat, int first, int count) {
  const int n = std::min(count < 0 ? g.vertices : count, g.vertices - first);
  if (!g.vbo || first < 0 || n <= 0) return;
  g.vbo->bind();
  prog_.setUniformValue("color", color);
  prog_.setUniformValue("flatColor", flat ? 1 : 0);
  prog_.enableAttributeArray(0);
  prog_.enableAttributeArray(1);
  prog_.setAttributeBuffer(0, GL_FLOAT, 0, 3, 6 * sizeof(float));
  prog_.setAttributeBuffer(1, GL_FLOAT, 3 * sizeof(float), 3, 6 * sizeof(float));
  glDrawArrays(mode, first, n);
  g.vbo->release();
}

namespace {

void putV(float* o, const rs::Vec3& p, const rs::Vec3& n) {
  o[0] = static_cast<float>(p.x), o[1] = static_cast<float>(p.y), o[2] = static_cast<float>(p.z);
  o[3] = static_cast<float>(n.x), o[4] = static_cast<float>(n.y), o[5] = static_cast<float>(n.z);
}

// Vertex data of a mesh with one normal per triangle corner: the faces around the vertex that turn less than 35 degrees
// from this one, by area. Curved surfaces come out smooth, the sharp edges of a box stay sharp.
std::vector<float> smoothVertices(const rs::Mesh& m) {
  std::vector<rs::Vec3> face(m.t.size());
  std::vector<double> len(m.t.size());
  rs::parallelFor(m.t.size(), 20000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) {
      const rs::Tri& t = m.t[i];
      face[i] = rs::cross(m.v[t.b] - m.v[t.a], m.v[t.c] - m.v[t.a]);
      len[i] = rs::length(face[i]);
    }
  });
  // the faces around every vertex, gathered on all cores, then put in rising order: as if gathered one by one
  const size_t nv = m.v.size();
  std::unique_ptr<std::atomic<uint32_t>[]> fill(new std::atomic<uint32_t>[nv + 1]);
  for (size_t v = 0; v <= nv; ++v) fill[v] = 0;
  rs::parallelFor(m.t.size(), 20000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i)
      for (uint32_t v : {m.t[i].a, m.t[i].b, m.t[i].c}) fill[v + 1].fetch_add(1, std::memory_order_relaxed);
  });
  std::vector<uint32_t> start(nv + 1, 0);
  for (size_t v = 0; v < nv; ++v) {
    start[v + 1] = start[v] + fill[v + 1].load(std::memory_order_relaxed);
    fill[v] = start[v];
  }
  std::vector<uint32_t> around(start.back());
  rs::parallelFor(m.t.size(), 20000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i)
      for (uint32_t v : {m.t[i].a, m.t[i].b, m.t[i].c})
        around[fill[v].fetch_add(1, std::memory_order_relaxed)] = static_cast<uint32_t>(i);
  });
  rs::parallelFor(nv, 20000, [&](size_t lo, size_t hi) {
    for (size_t v = lo; v < hi; ++v) std::sort(around.begin() + start[v], around.begin() + start[v + 1]);
  });
  const double creaseCos = std::cos(35.0 * 3.14159265358979 / 180.0);
  std::vector<float> out(m.t.size() * 18);
  rs::parallelFor(m.t.size(), 20000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) {
      const rs::Tri& t = m.t[i];
      const double li = len[i];
      float* o = out.data() + i * 18;
      for (uint32_t v : {t.a, t.b, t.c}) {
        rs::Vec3 n = face[i];
        for (uint32_t k = start[v]; k < start[v + 1]; ++k) {
          const uint32_t f = around[k];
          if (f == i) continue;
          if (li > 0 && len[f] > 0 && rs::dot(face[i], face[f]) >= creaseCos * li * len[f]) n = n + face[f];
        }
        const double l = rs::length(n);
        if (l > 0) n = n * (1.0 / l);
        putV(o, m.v[v], n);
        o += 6;
      }
    }
  });
  return out;
}

}  // namespace

void Viewport::drawSolid(const Gpu& g, const QVector4D& color, bool surface, int first, int count) {
  const bool lines = polygonMode_ && (shading_ == Shading::Edges || shading_ == Shading::Wire);
  if (shading_ == Shading::Wire && lines) {
    polygonMode_(GL_FRONT_AND_BACK, GL_LINE);
    // lines need more light than faces
    draw(g, GL_TRIANGLES, QVector4D(color.toVector3D() * 1.8f, color.w()), true, first, count);
    polygonMode_(GL_FRONT_AND_BACK, GL_FILL);
    return;
  }
  if (lines) {  // the faces a little behind their edges
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.f, 1.f);
  }
  if (shading_ == Shading::Overhangs && surface) prog_.setUniformValue("overhangs", 1);
  // the facets are what Detail, the wireframe and the overhang colours are about
  prog_.setUniformValue("faceNormals", light_ == Light::Detail || shading_ == Shading::Overhangs ? 1 : 0);
  prog_.setUniformValue("lit", static_cast<int>(light_));
  draw(g, GL_TRIANGLES, color, false, first, count);
  prog_.setUniformValue("lit", 0);
  prog_.setUniformValue("overhangs", 0);
  prog_.setUniformValue("faceNormals", 0);
  if (lines) {
    glDisable(GL_POLYGON_OFFSET_FILL);
    polygonMode_(GL_FRONT_AND_BACK, GL_LINE);
    draw(g, GL_TRIANGLES, QVector4D(0.08f, 0.09f, 0.10f, color.w()), true, first, count);
    polygonMode_(GL_FRONT_AND_BACK, GL_FILL);
  }
}

bool Viewport::preparing() const {
  for (const auto& [mesh, b] : baseGpu_)
    if (b.pending.valid() && b.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return true;
  return false;
}

void Viewport::releaseDropped() {
  dropped_.erase(std::remove_if(dropped_.begin(), dropped_.end(),
                                [](std::future<std::vector<float>>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }),
                 dropped_.end());
}

void Viewport::uploadPrepared() {
  releaseDropped();
  for (auto& [mesh, b] : baseGpu_) {
    if (!b.pending.valid() || b.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
    b.gpu = upload(b.pending.get());
  }
}

void Viewport::paintGL() {
  if (!glReady_) return;
  struct FrameNote {  // with RS_PROFILE: the whole frame, the GPU's part too
    Viewport* v;
    profile::Scope s{"frame"};
    ~FrameNote() {
      if (profile::on()) v->glFinish();
    }
  } frameNote{this};
  if (dirty_) rebuild();
  uploadPrepared();
  const QColor ground = theme::color(theme::View3d);
  glClearColor(ground.redF(), ground.greenF(), ground.blueF(), 1.f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  prog_.bind();
  vao_.bind();
  const QMatrix4x4 mvp = projMatrix() * viewMatrix();
  prog_.setUniformValue("mvp", mvp);
  prog_.setUniformValue("lightDir", QVector3D(-0.4f, -0.6f, 0.8f));
  {
    const QVector3D right = QVector3D::crossProduct(-eyeDir_, up_).normalized();
    prog_.setUniformValue("keyDir", (right * 0.30f + up_ * 0.25f + eyeDir_ * 0.92f).normalized());
    prog_.setUniformValue("viewDir", eyeDir_);
    prog_.setUniformValue("eye", eyePos());
    prog_.setUniformValue("orthoView", ortho_ ? 1 : 0);
    prog_.setUniformValue("lit", 0);
    // the overhang checker: the same cell on every model at every zoom
    constexpr float kCheckCellMm = 2.f;
    prog_.setUniformValue("checkCell", kCheckCellMm);
  }
  auto setModel = [this](const QMatrix4x4& m) {
    prog_.setUniformValue("model", m);
    prog_.setUniformValue("nmat", m.normalMatrix());
  };
  setModel(QMatrix4x4());
  prog_.setUniformValue("clipZ", 1e9f);
  prog_.setUniformValue("layerH", 0.f);

  // Seen from under the plate the rafts fade out (raftAlpha): the supports are drawn as always and what is left of
  // the rafts after all the models, see-through and writing no depth, so the bottoms behind them stay whole.
  const float raftA = raftAlpha();
  struct RaftDraw {
    const Gpu* gpu;
    QMatrix4x4 at;
    QVector4D color;
    int first;
    float clip;
  };
  std::vector<RaftDraw> rafts;
  auto raftVertex = [](const Gpu& g, size_t raftFrom) {  // the first vertex of the raft (triangles come in threes)
    return static_cast<int>(std::min(raftFrom * 3, static_cast<size_t>(std::max(g.vertices, 0))));
  };
  auto drawSupports = [&](const Gpu& g, const QMatrix4x4& at, const QVector4D& color, size_t raftFrom, float clip) {
    setModel(at);
    const int raftAt = raftVertex(g, raftFrom);
    if (raftA >= 1.f || raftAt >= g.vertices) {
      drawSolid(g, color, false);
      return;
    }
    drawSolid(g, color, false, 0, raftAt);
    if (raftA > 0.f) rafts.push_back({&g, at, QVector4D(color.toVector3D(), color.w() * raftA), raftAt, clip});
  };

  // every plate, the current one with a bright border; the models of the others are drawn lighter and can't be
  // picked until their plate is clicked
  const int cur = scene_->currentPlate();
  // Seen from below, the table is only a faint tint and hides nothing: the models and their bottoms stay visible.
  const bool below = eyePos().z() < 0;
  for (int p = 0; p < scene_->plateCount(); ++p) {
    if (below) glDepthMask(GL_FALSE);
    QMatrix4x4 shift;
    shift.translate(plateShift(p));
    setModel(shift);
    const bool here = p == cur;
    QVector4D plateCol = here ? shade("#494949") : shade("#3c3c3d");
    if (below) plateCol.setW(0.25f);
    draw(platform_, GL_TRIANGLES, plateCol, true);
    draw(grid_, GL_LINES, shade("#535353"), true);
    draw(border_, GL_LINES, here ? shade("#757575") : shade("#59595b"), true);
    draw(frame_, GL_TRIANGLES, shade("#474848"), true);
    draw(frameBorder_, GL_LINES, here ? shade("#666666") : shade("#525253"), true);
    draw(usable_, GL_LINES, here ? shade("#9e9e9e") : shade("#666666"), true);
    glDepthMask(GL_TRUE);  // the models of the plate hide each other as usual
    if (here) {
      for (int a = 0; a < 3; ++a) draw(originAxis_[a], GL_TRIANGLES, axisColor(a, false), true);
      continue;
    }
    for (const Scene::PlacedModel& m : scene_->plateModels(p)) {
      if (!m.visible) continue;
      const auto gpu = baseGpu_.find(m.base.get());
      if (gpu == baseGpu_.end()) continue;
      setModel(shift * placementMatrix(m.pl));
      drawSolid(gpu->second.gpu, QVector4D(0.24f, 0.26f, 0.27f, 1.f));
      if (m.holes) {
        const auto hole = baseGpu_.find(m.holes.get());
        if (hole != baseGpu_.end()) draw(hole->second.gpu, GL_TRIANGLES, kHoleColor, false);
      }
      const auto sup = m.supports ? baseGpu_.find(m.supports.get()) : baseGpu_.end();
      if (sup == baseGpu_.end()) continue;
      QMatrix4x4 at = shift;
      at.translate(static_cast<float>(m.supportShift.x), static_cast<float>(m.supportShift.y), 0.f);
      drawSupports(sup->second.gpu, at, QVector4D(0.33f, 0.36f, 0.38f, 1.f), m.supportRaftFrom, 1e9f);
    }
  }
  setModel(QMatrix4x4());
  // The full-height build volume is only shown when a model reaches near the height limit.
  bool nearTop = false;
  for (int i = 0; i < scene_->count(); ++i)
    if (scene_->at(i).visible && scene_->at(i).box.mx.z > printer_.sizeZ * 0.8) nearTop = true;
  if (nearTop) draw(volume_, GL_LINES, QVector4D(0.30f, 0.35f, 0.43f, 0.45f), true);

  const bool seeThrough = xray_;
  if (seeThrough) glDepthMask(GL_FALSE);
  prog_.setUniformValue("clipZ", clipZ_);
  const float layerH = showLayers_ ? layerH_ : 0.f;
  prog_.setUniformValue("layerH", layerH);
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible) continue;
    const auto gpu = baseGpu_.find(it.base.get());
    if (gpu == baseGpu_.end()) continue;
    const bool outside = !printer_.fitsArea(it.box.mn.x, it.box.mn.y, it.box.mx.x, it.box.mx.y) ||
                         it.box.mx.z > printer_.sizeZ;
    QVector4D col = it.selected ? QVector4D(0.05f, 0.48f, 0.82f, 1.f) : QVector4D(0.314f, 0.341f, 0.349f, 1.f);
    if (outside) col = QVector4D(0.90f, 0.35f, 0.35f, 1.f);
    if (xray_) col.setW(0.35f);
    setModel(drawMatrix(it));
    drawSolid(gpu->second.gpu, col);
    if (it.holeMesh) {
      const auto hole = baseGpu_.find(it.holeMesh.get());
      QVector4D hc = kHoleColor;
      if (seeThrough) hc.setW(0.45f);  // nothing writes depth in this view: an opaque cylinder would show its far side
      if (hole != baseGpu_.end()) draw(hole->second.gpu, GL_TRIANGLES, hc, false);
    }
    const LiveSupport* lv = liveOf(i);
    if (const Gpu* sup = lv ? (lv->gpu.vbo ? &lv->gpu : nullptr) : supportGpu(it); sup) {
      QVector4D sc = it.selected ? QVector4D(0.36f, 0.62f, 0.86f, 1.f) : QVector4D(0.42f, 0.46f, 0.48f, 1.f);
      if (xray_) sc.setW(0.35f);
      prog_.setUniformValue("layerH", 0.f);  // the layers are what the model is about, not the supports
      drawSupports(*sup, lv ? drawMatrix(it) * lv->toModel : supportMatrix(it), sc,
                   (lv ? *lv->set : *it.supports).viewRaftFrom(), clipZ_);
      prog_.setUniformValue("layerH", layerH);
    }
  }
  if (!rafts.empty()) {
    prog_.setUniformValue("layerH", 0.f);
    glDepthMask(GL_FALSE);
    for (const RaftDraw& r : rafts) {
      setModel(r.at);
      prog_.setUniformValue("clipZ", r.clip);
      drawSolid(*r.gpu, r.color, false, r.first);
    }
    prog_.setUniformValue("clipZ", clipZ_);
    prog_.setUniformValue("layerH", layerH);
    glDepthMask(seeThrough ? GL_FALSE : GL_TRUE);
  }
  if (seeThrough) glDepthMask(GL_TRUE);
  if (!copyGhosts_.empty()) {
    // see-through and writing no depth, so the ghosts hide neither each other nor the models
    constexpr float kGhostAlpha = 0.35f;
    const QVector4D okCol(0.05f, 0.48f, 0.82f, kGhostAlpha), overCol(0.90f, 0.35f, 0.35f, kGhostAlpha);
    glDepthMask(GL_FALSE);
    for (int i = 0; i < scene_->count(); ++i) {
      const ModelItem& it = scene_->at(i);
      if (!it.visible || !it.selected) continue;
      const auto gpu = baseGpu_.find(it.base.get());
      if (gpu == baseGpu_.end()) continue;
      for (size_t k = 0; k < copyGhosts_.size(); ++k) {
        QMatrix4x4 at;
        at.translate(static_cast<float>(copyGhosts_[k].x), static_cast<float>(copyGhosts_[k].y), 0.f);
        setModel(at * placementMatrix(it.pl));
        drawSolid(gpu->second.gpu, static_cast<int>(k) < copyGhostsAllowed_ ? okCol : overCol);
      }
    }
    glDepthMask(GL_TRUE);
  }
  // past the models: the supports drawn over them (picked, under the cursor, the ghost) have no layers either
  prog_.setUniformValue("layerH", 0.f);

  // What lies on the plate is green (pulled towards the eye so it wins over the model face under it).
  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(-1.f, -2.f);
  for (int i = 0; i < scene_->count() && i < static_cast<int>(bottomGpu_.size()); ++i) {
    const ModelItem& it = scene_->at(i);
    const Gpu* bottom = bottomGpu_[static_cast<size_t>(i)];
    if (!it.visible || !bottom) continue;
    const bool moving = previewOn() && it.selected && !(drag_.active && drag_.tool == Tool::Scale);
    QMatrix4x4 at = moving ? preview_ : QMatrix4x4();
    at.translate(static_cast<float>(it.pl.position.x), static_cast<float>(it.pl.position.y),
                 static_cast<float>(it.pl.position.z));
    setModel(at);
    draw(*bottom, GL_TRIANGLES, QVector4D(0.0f, 0.40f, 0.16f, 1.f), true);
  }
  glDisable(GL_POLYGON_OFFSET_FILL);

  // The edges of each selected model: its bounding box marked by corners (three strokes a quarter of the side
  // long in every corner), moving with a drag in progress.
  {
    std::vector<float> d;
    for (int i = 0; i < scene_->count(); ++i) {
      const ModelItem& it = scene_->at(i);
      if (!it.visible || !it.selected || !it.box.valid()) continue;
      const rs::Box& b = it.box;
      const QMatrix4x4 m = previewOn() && !(drag_.active && drag_.tool == Tool::Scale) ? preview_ : QMatrix4x4();
      const float len[3] = {static_cast<float>(b.mx.x - b.mn.x) * 0.25f, static_cast<float>(b.mx.y - b.mn.y) * 0.25f,
                            static_cast<float>(b.mx.z - b.mn.z) * 0.25f};
      for (int c = 0; c < 8; ++c) {
        const V3 p(static_cast<float>(c & 1 ? b.mx.x : b.mn.x), static_cast<float>(c & 2 ? b.mx.y : b.mn.y),
                   static_cast<float>(c & 4 ? b.mx.z : b.mn.z));
        for (int a = 0; a < 3; ++a) {
          V3 q = p;
          q[a] += ((c >> a) & 1 ? -len[a] : len[a]);  // along the side, towards the opposite corner
          const V3 pa = m.map(p), qa = m.map(q);
          pushV(d, pa.x(), pa.y(), pa.z());
          pushV(d, qa.x(), qa.y(), qa.z());
        }
      }
    }
    if (!d.empty()) {
      if (d != selBoxData_) {  // only when a box or the preview changed
        selBox_ = upload(d);
        selBoxData_ = std::move(d);
      }
      setModel(QMatrix4x4());
      draw(selBox_, GL_LINES, shade("#edf0f5"), true);
    }
  }
  // the picked supports, amber over everything
  if (supportEdit_ && !supSel_.empty()) {
    if (supSelDirty_) {
      supSelGpu_.clear();
      for (size_t a = 0; a < supSel_.size();) {
        const int model = supSel_[a].first;
        std::vector<rs::Support> list;
        for (; a < supSel_.size() && supSel_[a].first == model; ++a)
          list.push_back(scene_->at(model).supports->supports[static_cast<size_t>(supSel_[a].second)]);
        supSelGpu_.push_back({model, uploadMesh(rs::supportMesh(list, rs::kSupportViewSegments, supportViewParts(SupportSet::view)))});
      }
      supSelDirty_ = false;
    }
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.f, -2.f);
    glCullFace(GL_BACK);
    glEnable(GL_CULL_FACE);
    for (const auto& [model, gpu] : supSelGpu_) {
      if (model >= scene_->count() || !scene_->at(model).visible) continue;
      setModel(supportMatrix(scene_->at(model)));
      draw(gpu, GL_TRIANGLES, QVector4D(0.98f, 0.72f, 0.20f, 1.f), false);
    }
    glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthFunc(GL_LESS);
  }
  if (supPrevGpu_.vbo) {  // where the dragged support would stand, green over everything
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.f, -2.f);
    glCullFace(GL_BACK);
    glEnable(GL_CULL_FACE);
    setModel(QMatrix4x4());
    draw(supPrevGpu_, GL_TRIANGLES, supPrevGhost_ ? QVector4D(0.78f, 0.80f, 0.84f, 0.55f) : QVector4D(0.30f, 0.85f, 0.45f, 0.9f), false);
    glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthFunc(GL_LESS);
  }
  if (crossGpu_.vbo) {  // triangles crossing others, red and seen through the model: they are often inside it
    glDepthFunc(GL_ALWAYS);
    setModel(QMatrix4x4());
    draw(crossGpu_, GL_TRIANGLES, QVector4D(0.95f, 0.27f, 0.27f, 0.85f), false);
    glDepthFunc(GL_LESS);
  }
  setModel(QMatrix4x4());
  prog_.setUniformValue("clipZ", 1e9f);
  prog_.setUniformValue("layerH", 0.f);

  // Section: the models are open at the cut. Count, per pixel, the faces left behind the cut (back faces add,
  // front faces subtract); a non-zero count means the ray runs inside the solid, so the cut plane is painted there.
  if (!seeThrough && clipZ_ < 1e8f && cap_.vbo) {
    glClear(GL_STENCIL_BUFFER_BIT);
    glEnable(GL_STENCIL_TEST);
    glEnable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_ALWAYS, 0, 0xFF);
    prog_.setUniformValue("clipZ", clipZ_);
    for (int pass = 0; pass < 2; ++pass) {
      glCullFace(pass == 0 ? GL_FRONT : GL_BACK);
      glStencilOp(GL_KEEP, GL_KEEP, pass == 0 ? GL_INCR_WRAP : GL_DECR_WRAP);
      for (int i = 0; i < scene_->count(); ++i) {
        const ModelItem& it = scene_->at(i);
        if (!it.visible) continue;
        const auto gpu = baseGpu_.find(it.base.get());
        if (gpu == baseGpu_.end()) continue;
        setModel(drawMatrix(it));
        draw(gpu->second.gpu, GL_TRIANGLES, QVector4D(1, 1, 1, 1), true);
        const LiveSupport* lv = liveOf(i);
        if (const Gpu* sup = lv ? (lv->gpu.vbo ? &lv->gpu : nullptr) : supportGpu(it); sup) {
          setModel(lv ? drawMatrix(it) * lv->toModel : supportMatrix(it));
          // a raft faded more than half way has no section either
          const int n = raftA >= 0.5f ? -1 : raftVertex(*sup, (lv ? *lv->set : *it.supports).viewRaftFrom());
          draw(*sup, GL_TRIANGLES, QVector4D(1, 1, 1, 1), true, 0, n);
        }
      }
    }
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    prog_.setUniformValue("clipZ", 1e9f);
    QMatrix4x4 plane;
    plane.translate(0.f, 0.f, clipZ_ - 0.002f);
    setModel(plane);
    draw(cap_, GL_TRIANGLES, QVector4D(0.93f, 0.62f, 0.27f, 1.f), true);

    // the same count for the drain holes: where one crosses the cut, the section is open
    glClear(GL_STENCIL_BUFFER_BIT);
    glEnable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_ALWAYS, 0, 0xFF);
    prog_.setUniformValue("clipZ", clipZ_);
    for (int pass = 0; pass < 2; ++pass) {
      glCullFace(pass == 0 ? GL_FRONT : GL_BACK);
      glStencilOp(GL_KEEP, GL_KEEP, pass == 0 ? GL_INCR_WRAP : GL_DECR_WRAP);
      for (int i = 0; i < scene_->count(); ++i) {
        const ModelItem& it = scene_->at(i);
        if (!it.visible || !it.holeMesh) continue;
        const auto hole = baseGpu_.find(it.holeMesh.get());
        if (hole == baseGpu_.end()) continue;
        setModel(drawMatrix(it));
        draw(hole->second.gpu, GL_TRIANGLES, QVector4D(1, 1, 1, 1), true);
      }
    }
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    prog_.setUniformValue("clipZ", 1e9f);
    plane.setToIdentity();
    plane.translate(0.f, 0.f, clipZ_ - 0.001f);
    setModel(plane);
    draw(cap_, GL_TRIANGLES, QVector4D(0.16f, 0.16f, 0.17f, 1.f), true);
    glDisable(GL_STENCIL_TEST);
    setModel(QMatrix4x4());
  }

  drawGizmo();
  vao_.release();
  prog_.release();
  if (labels_) labels_->update();
}

void Viewport::paintLabels(QPainter& p) const {
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);
  const QMatrix4x4 vp = projMatrix() * viewMatrix();

  // "Перед" lies on the front strip of the table, so it is seen in perspective like the table itself and is
  // hidden when the table is looked at from below.
  QFont font(theme::uiFamily());
  font.setPixelSize(100);
  font.setWeight(QFont::DemiBold);
  QPainterPath path;
  path.addText(0, 0, font, lang::tr("viewport.front"));
  const QRectF br = path.boundingRect();
  const double lip = frameLip(printer_);
  const double s = lip * 0.5 / br.height();
  const double x0 = -br.width() * s / 2, yTop = -printer_.sizeY / 2 - lip * 0.25;
  // Sets a transform that lays the rectangle `src` (painter units, y down) on the floor of a plate, its top
  // left corner at (x, y) mm, `scale` mm per unit; false when that part of the floor is not seen from above.
  auto layOnFloor = [&](const QRectF& src, const V3& shift, double x, double y, double scale) {
    QPolygonF from, to;
    from << src.topLeft() << src.topRight() << src.bottomRight() << src.bottomLeft();
    std::vector<V3> corners;
    for (const QPointF& c : from) {
      corners.push_back(shift + V3(static_cast<float>(x + (c.x() - src.left()) * scale),
                                   static_cast<float>(y - (c.y() - src.top()) * scale), 0.f));
      to << project(vp, corners.back());
    }
    // drawn over the 3D picture: a label a model stands in front of (at a corner or the middle) is not shown
    corners.push_back((corners[0] + corners[2]) * 0.5f);
    for (const V3& w : corners) {
      QVector3D hit;
      const QPointF q = project(vp, w);
      if (std::fabs(q.x()) < 1e5 && pickHit(q.toPoint(), &hit, nullptr, nullptr, true) >= 0 &&
          (hit - eyePos()).length() < (w - eyePos()).length() - 0.5f)
        return false;
    }
    double area = 0;
    for (int i = 0; i < 4; ++i) {
      const QPointF &a = to[i], &b = to[(i + 1) % 4];
      if (std::fabs(a.x()) > 1e5 || std::fabs(a.y()) > 1e5) return false;
      area += a.x() * b.y() - b.x() * a.y();
    }
    QTransform t;
    if (area <= 0 || !QTransform::quadToQuad(from, to, t)) return false;
    p.setTransform(t);
    return true;
  };

  const int cur = scene_->currentPlate();
  p.setPen(Qt::NoPen);
  for (int plate = 0; plate < scene_->plateCount(); ++plate) {
    if (layOnFloor(br, plateShift(plate), x0, yTop, s)) {
      p.setBrush(theme::neutral(plate == cur ? QColor(150, 156, 164) : QColor(105, 110, 116)));
      p.drawPath(path);
      p.resetTransform();
    }
  }

  // The plate numbers lie on the floor in the back left corner of each plate (blue for the current one), as
  // in OrcaSlicer: they turn and shrink with the plate instead of hanging in front of the camera.
  if (scene_->plateCount() > 1) {
    const double side = std::clamp(std::min(printer_.sizeX, printer_.sizeY) * 0.11, 10.0, 28.0);
    const double margin = side * 0.3;
    const QRectF box(0, 0, 100, 100);
    for (int plate = 0; plate < scene_->plateCount(); ++plate) {
      QPainterPath digits;
      digits.addText(0, 0, font, QString::number(plate + 1));
      const QRectF db = digits.boundingRect();
      const double k = std::min(56.0 / db.height(), 76.0 / db.width());
      QTransform fit;
      fit.translate(50 - db.center().x() * k, 50 - db.center().y() * k);
      fit.scale(k, k);
      if (!layOnFloor(box, plateShift(plate), -printer_.sizeX / 2 + margin, printer_.sizeY / 2 - margin, side / 100))
        continue;
      p.setBrush(plate == cur ? theme::color(theme::Accent) : QColor(70, 72, 76));
      p.drawRoundedRect(box, 18, 18);
      p.setBrush(plate == cur ? theme::onAccent() : QColor(Qt::white));
      p.drawPath(fit.map(digits));
      p.resetTransform();
    }
  }

  // the letters of the origin axes, beyond the arrow tips
  QFont small(theme::uiFamily());
  small.setPixelSize(static_cast<int>(std::lround(11 * theme::fontScale())));
  small.setBold(true);
  p.setFont(small);
  static const char* names[3] = {"X", "Y", "Z"};
  for (int a = 0; a < 3; ++a) {
    const V3 at = V3(-static_cast<float>(printer_.sizeX) / 2, -static_cast<float>(printer_.sizeY) / 2, 0.3f) +
                  axisVec(a) * (originLen(printer_) * 1.2f);
    const QPointF pt = project(vp, at);
    if (std::fabs(pt.x()) > 1e5) continue;
    // drawn over the 3D picture: a letter a model stands in front of is not shown
    QVector3D hit;
    if (pickHit(pt.toPoint(), &hit, nullptr, nullptr, true) >= 0 && (hit - eyePos()).length() < (at - eyePos()).length())
      continue;
    const QVector4D c = axisColor(a, false);
    p.setPen(QColor::fromRgbF(c.x(), c.y(), c.z()));
    p.drawText(QRectF(pt.x() - 10, pt.y() - 8, 20, 16), Qt::AlignCenter, QString::fromLatin1(names[a]));
  }

  // a tag: the first line large, the others small, on a dark plate with a coloured edge
  std::vector<QRectF> placed;  // the tags drawn so far: a new one must not lie on them
  auto tag = [&](const QPointF& c, const QStringList& lines, const QColor& accent) {
    QFont big(theme::uiFamily()), sm(theme::uiFamily());
    big.setPixelSize(static_cast<int>(std::lround(13 * theme::fontScale())));
    big.setBold(true);
    sm.setPixelSize(static_cast<int>(std::lround(11 * theme::fontScale())));
    double w = 0, h = 6;
    for (int i = 0; i < lines.size(); ++i) {
      const QFontMetricsF fm(i == 0 ? big : sm);
      w = std::max(w, fm.horizontalAdvance(lines[i]));
      h += fm.height();
    }
    QRectF r(c.x() - w / 2 - 6, c.y() - h / 2, w + 12, h);
    for (int guard = 0; guard < 6; ++guard) {
      bool hit = false;
      for (const QRectF& q : placed) hit = hit || q.intersects(r);
      if (!hit) break;
      r.translate(0, r.height() + 2);
    }
    placed.push_back(r);
    p.setPen(accent);
    p.setBrush(QColor(22, 24, 28, 230));
    p.drawRoundedRect(r, 5, 5);
    double y = r.top() + 3;
    for (int i = 0; i < lines.size(); ++i) {
      p.setFont(i == 0 ? big : sm);
      p.setPen(i == 0 ? QColor(255, 255, 255) : QColor(190, 195, 205));
      const QFontMetricsF fm(i == 0 ? big : sm);
      p.drawText(QRectF(r.left(), y, r.width(), fm.height()), Qt::AlignCenter, lines[i]);
      y += fm.height();
    }
  };
  auto visible = [](const QPointF& q) { return std::fabs(q.x()) < 1e5 && std::fabs(q.y()) < 1e5; };
  const QColor amber(255, 196, 40), steel(120, 200, 255);
  auto line = [&](const rs::Vec3& a, const rs::Vec3& b, const QColor& color, bool dashed, bool ends) {
    const QPointF qa = project(vp, V3(static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)));
    const QPointF qb = project(vp, V3(static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z)));
    if (!visible(qa) || !visible(qb)) return QPointF(1e9, 1e9);
    QPen pen(color, 2);
    if (dashed) pen.setStyle(Qt::DashLine);
    p.setPen(pen);
    p.drawLine(qa, qb);
    if (ends) {
      p.setBrush(Qt::white);
      p.setPen(QPen(color, 2));
      p.drawEllipse(qa, 4, 4);
      p.drawEllipse(qb, 4, 4);
    }
    return (qa + qb) / 2;
  };
  auto text = [](double v) { return QString::number(v, 'f', 2); };

  // distances measured with the ruler, and the one being measured
  for (const Measurement& m : measurements_) {
    rs::Vec3 a, b;
    if (m.plate != scene_->currentPlate() || !scene_->endPosition(m.a, a) || !scene_->endPosition(m.b, b)) continue;
    const QPointF mid = line(a, b, amber, false, true);
    if (mid.x() > 1e8) continue;
    tag(mid, {lang::tr("unit.mmValue").arg(text(rs::length(b - a))),
              QString("ΔX %1 · ΔY %2 · ΔZ %3").arg(text(std::fabs(b.x - a.x)), text(std::fabs(b.y - a.y)), text(std::fabs(b.z - a.z)))},
        amber);
  }
  if (measure_ && measureHaveA_ && measureHoverOk_) {
    rs::Vec3 a;
    if (scene_->endPosition(measureA_, a)) {
      const QPointF mid = line(a, measureHover_, amber, true, true);
      if (mid.x() < 1e8) tag(mid, {lang::tr("unit.mmValue").arg(text(rs::length(measureHover_ - a)))}, amber);
    }
  }

  // the three sizes of the selected models along the edges of their box
  const rs::Box sb = scene_->selectionBox();
  if (showDims_ && sb.valid()) {
    const rs::Vec3 o = sb.mn;
    const rs::Vec3 ex{sb.mx.x, o.y, o.z}, ey{o.x, sb.mx.y, o.z}, ez{o.x, o.y, sb.mx.z};
    const rs::Vec3 ends[3] = {ex, ey, ez};
    const double size[3] = {sb.mx.x - o.x, sb.mx.y - o.y, sb.mx.z - o.z};
    for (int k = 0; k < 3; ++k) {
      const QPointF mid = line(o, ends[k], steel, true, false);
      if (mid.x() < 1e8) tag(mid, {QString("%1 %2").arg(QString::fromLatin1(names[k]), text(size[k]))}, steel);
    }
  }
}

QVector3D unprojPoint(const QMatrix4x4& inv, float x, float y, float z) {
  const QVector4D p = inv * QVector4D(x, y, z, 1.f);
  return QVector3D(p.x(), p.y(), p.z()) / p.w();
}

Viewport::Ray Viewport::rayAt(const QPoint& p) const {
  const QMatrix4x4 inv = (projMatrix() * viewMatrix()).inverted();
  const float nx = 2.f * p.x() / std::max(1, width()) - 1.f;
  const float ny = 1.f - 2.f * p.y() / std::max(1, height());
  const QVector3D a = unprojPoint(inv, nx, ny, -1.f), b = unprojPoint(inv, nx, ny, 1.f);
  return {a, (b - a).normalized()};
}

int Viewport::pick(const QPoint& p) const { return pickHit(p, nullptr); }

void Viewport::setSupportSelection(std::vector<std::pair<int, int>> sel) {
  std::sort(sel.begin(), sel.end());
  sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
  if (sel == supSel_) return;
  supPoint_ = 0;
  supSel_ = std::move(sel);
  supSelDirty_ = true;
  emit supportSelectionChanged();
  update();
}

void Viewport::clearSupportSelection() { setSupportSelection({}); }

Viewport::Gpu Viewport::uploadMesh(const rs::Mesh& m) {
  std::vector<float> v;
  for (const rs::Tri& t : m.t) {
    const rs::Vec3 &a = m.v[t.a], &b = m.v[t.b], &c = m.v[t.c];
    rs::Vec3 n = rs::cross(b - a, c - a);
    const double l = rs::length(n);
    if (l > 0) n = n * (1.0 / l);
    for (const rs::Vec3* q : {&a, &b, &c})
      pushV(v, static_cast<float>(q->x), static_cast<float>(q->y), static_cast<float>(q->z), static_cast<float>(n.x),
            static_cast<float>(n.y), static_cast<float>(n.z));
  }
  return upload(v);
}

void Viewport::setCrossingMarks(const rs::Mesh& m) {
  if (m.t.empty() && !crossGpu_.vbo) return;
  makeCurrent();
  crossGpu_ = m.t.empty() ? Gpu() : uploadMesh(m);
  doneCurrent();
  update();
}

void Viewport::setSupportPreview(const rs::Mesh& m, bool ghost) {
  if (m.t.empty() && !supPrevGpu_.vbo) return;
  supPrevGhost_ = ghost;
  makeCurrent();
  supPrevGpu_ = m.t.empty() ? Gpu() : uploadMesh(m);
  doneCurrent();
  update();
}

void Viewport::setSupportEdit(bool on) {
  if (on == supportEdit_) return;
  supportEdit_ = on;
  supDrag_ = SupDrag();
  setSupportPreview({});
  setAdvanced(false);
  if (!on) clearSupportSelection();
  setCursor(Qt::ArrowCursor);
  update();
}

void Viewport::setMeasure(bool on) {
  if (on == measure_) return;
  measure_ = on;
  measureHaveA_ = measureHoverOk_ = false;
  setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
  update();
  emit measureModeChanged(on);
}

void Viewport::clearMeasurements() {
  measurements_.clear();
  measureHaveA_ = false;
  update();
}

void Viewport::setShowDimensions(bool on) {
  showDims_ = on;
  update();
}

bool Viewport::measureTarget(const QPoint& pos, MeasureEnd& end, rs::Vec3& w) const {
  QVector3D hit, n;
  int tri = -1;
  const int i = pickHit(pos, &hit, &n, &tri);
  if (i >= 0) {
    w = {hit.x(), hit.y(), hit.z()};
    if (tri >= 0) {  // a corner of the triangle under the cursor, when it is within a few pixels
      const ModelItem& it = scene_->at(i);
      const rs::Tri& t = it.world().t[static_cast<size_t>(tri)];
      const QMatrix4x4 vp = projMatrix() * viewMatrix();
      double nearest = 12;
      for (uint32_t k : {t.a, t.b, t.c}) {
        const rs::Vec3& c = it.world().v[k];
        const QPointF q = project(vp, V3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)));
        const double d = std::hypot(q.x() - pos.x(), q.y() - pos.y());
        if (d < nearest) {
          nearest = d;
          w = c;
        }
      }
    }
    end = scene_->anchorEnd(i, w);
    return true;
  }
  V3 floor;
  const Ray r = rayAt(pos);
  if (planeHit(r.origin, r.dir, V3(0, 0, 0), V3(0, 0, 1), floor) && std::fabs(floor.x()) <= printer_.sizeX / 2 + 5 &&
      std::fabs(floor.y()) <= printer_.sizeY / 2 + 5) {
    w = {floor.x(), floor.y(), 0};
    end = scene_->anchorEnd(-1, w);
    return true;
  }
  return false;
}

void Viewport::setHoleEdit(bool on) {
  if (on == holeEdit_) return;
  holeEdit_ = on;
  setCursor(Qt::ArrowCursor);
}

bool Viewport::pickHole(const QPoint& p, int& model, int& index) const {
  const QMatrix4x4 vp = projMatrix() * viewMatrix();
  double best = 14;  // pixels
  model = index = -1;
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible) continue;
    for (int k = 0; k < static_cast<int>(it.holes.size()); ++k) {
      const rs::Vec3 c = scene_->holeCenterWorld(i, k);
      const QPointF q = project(vp, V3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)));
      const double d = std::hypot(q.x() - p.x(), q.y() - p.y());
      if (d < best) {
        best = d;
        model = i;
        index = k;
      }
    }
  }
  return model >= 0;
}

// The distance between the ray (o, unit d, forward only) and the segment ab; `t` is how far along the ray the closest point lies.
static double raySegment(const QVector3D& o, const QVector3D& d, const QVector3D& a, const QVector3D& b, double& t) {
  const QVector3D v = b - a, w = o - a;
  const double bb = QVector3D::dotProduct(d, v), cc = QVector3D::dotProduct(v, v), dd = QVector3D::dotProduct(d, w),
               ee = QVector3D::dotProduct(v, w);
  const double den = cc - bb * bb;  // |d| = 1
  double tc = den > 1e-9 ? (ee - bb * dd) / den : (cc > 1e-12 ? ee / cc : 0.0);
  tc = std::clamp(tc, 0.0, 1.0);
  t = -dd + tc * bb;
  if (t < 0) {  // behind the eye: the closest point of the segment to the eye
    t = 0;
    tc = cc > 1e-12 ? std::clamp(ee / cc, 0.0, 1.0) : 0.0;
  }
  return (o + d * static_cast<float>(t) - (a + v * static_cast<float>(tc))).length();
}

// The parts of a support the visibility leaves to pick: thin lines stand for all of it.
static unsigned pickableParts() {
  const unsigned parts = supportViewParts(SupportSet::view);
  return parts & rs::kPartLines ? rs::kPartSolid : parts;
}

// The pickable pieces of its axis: tip (tip..tipJoin), middle (tipJoin..knee..foot), base (foot..bottom).
static std::vector<std::pair<rs::Vec3, rs::Vec3>> pickablePieces(const rs::Support& s, unsigned parts) {
  const bool footed = !s.brace && !s.joined;  // a brace and a joined support end on a column: no base of their own
  const rs::Vec3 bottom = s.onModel || !footed ? s.base : rs::Vec3{s.knee.x, s.knee.y, 0};
  const double footLen = !footed ? 0 : s.onModel ? s.size.baseTipLength : s.size.baseH + s.size.coneH;
  const double up = length(s.knee - bottom);
  const rs::Vec3 foot = up > 1e-9 ? bottom + (s.knee - bottom) * (std::min(footLen, up) / up) : bottom;
  std::vector<std::pair<rs::Vec3, rs::Vec3>> r;
  if (parts & rs::kPartTips && !s.brace) r.push_back({s.tip, s.tipJoin});
  if (parts & rs::kPartMiddles) r.insert(r.end(), {{s.tipJoin, s.knee}, {s.knee, foot}});
  if (footed && (parts & rs::kPartBases || (parts & rs::kPartTips && s.onModel))) r.push_back({foot, bottom});
  if (parts & rs::kPartContacts && !s.brace) {
    r.push_back({s.tip, s.tip});
    if (footed && s.onModel) r.push_back({bottom, bottom});
  }
  return r;
}

// The support the ray from the cursor meets first, by its true thickness (plus a few pixels of slack): one behind
// another is not picked through it, nor by a part the support visibility hides.
bool Viewport::pickSupport(const QPoint& p, int& model, int& index, std::pair<int, int> skip) const {
  const Ray r = rayAt(p);
  const V3 d = r.dir.normalized();
  double best = 1e30;
  V3 modelHit;  // a support the model hides is not picked (its tip touches the model, hence the slack)
  const double modelAt = pickHit(p, &modelHit) >= 0 ? (modelHit - r.origin).length() + 1.5 : 1e30;
  const unsigned parts = pickableParts();
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible || !it.supports) continue;
    const rs::Vec3 sh = Scene::supportShift(it);
    for (size_t k = 0; k < it.supports->supports.size(); ++k) {
      if (std::make_pair(i, static_cast<int>(k)) == skip) continue;
      const rs::Support& s = it.supports->supports[k];
      for (const auto& [pa, pb] : pickablePieces(s, parts)) {
        const rs::Vec3 ga = pa + sh, gb = pb + sh;
        const V3 a(static_cast<float>(ga.x), static_cast<float>(ga.y), static_cast<float>(ga.z));
        const V3 b(static_cast<float>(gb.x), static_cast<float>(gb.y), static_cast<float>(gb.z));
        double t = 0;
        const double dist = raySegment(r.origin, d, a, b, t);
        const double wpp = 2.0 * (ortho_ ? dist_ : t) * std::tan(kFov * 0.5f * kDeg) / std::max(1, height());
        if (dist <= s.size.columnD / 2 + 5 * wpp && t < best && t < modelAt && (r.origin + d * static_cast<float>(t)).z() <= clipZ_) {
          best = t;
          model = i;
          index = static_cast<int>(k);
        }
      }
    }
  }
  return model >= 0;
}

constexpr size_t kPickChunk = 1024;  // triangles under one box

const Viewport::PickChunks& Viewport::pickChunksOf(const std::shared_ptr<const rs::Mesh>& mesh) const {
  // in the model's own coordinates: copies share the boxes, and a model that moves keeps them
  pickChunks_.erase(std::remove_if(pickChunks_.begin(), pickChunks_.end(), [](const PickChunks& c) { return c.local.expired(); }),
                    pickChunks_.end());
  for (const PickChunks& c : pickChunks_)
    if (c.local.lock() == mesh) return c;
  PickChunks c{mesh, {}, {}};
  const rs::Mesh& m = *mesh;
  c.boxes.resize((m.t.size() + kPickChunk - 1) / kPickChunk);
  rs::parallelFor(c.boxes.size(), 16, [&](size_t lo, size_t hi) {
    for (size_t b = lo; b < hi; ++b)
      for (size_t k = b * kPickChunk; k < std::min(m.t.size(), (b + 1) * kPickChunk); ++k) {
        c.boxes[b].add(m.v[m.t[k].a]);
        c.boxes[b].add(m.v[m.t[k].b]);
        c.boxes[b].add(m.v[m.t[k].c]);
      }
  });
  for (const rs::Box& b : c.boxes)
    if (b.valid()) {
      c.whole.add(b.mn);
      c.whole.add(b.mx);
    }
  pickChunks_.push_back(std::move(c));
  return pickChunks_.back();
}

int Viewport::pickHit(const QPoint& p, QVector3D* hit, QVector3D* normal, int* triangle, bool withSupports) const {
  PickMemo& memo = pickMemo_;
  if (memo.on && memo.have && memo.p == p && memo.withSupports == withSupports) {
    if (memo.model >= 0 && normal) *normal = memo.normal;
    if (memo.model >= 0 && hit) *hit = memo.hit;
    if (triangle) *triangle = memo.triangle;
    return memo.model;
  }
  const Ray r = rayAt(p);
  const rs::Vec3 o{r.origin.x(), r.origin.y(), r.origin.z()}, d{r.dir.x(), r.dir.y(), r.dir.z()};
  int best = -1, bestTri = -1;
  double bestT = 1e300;
  rs::Vec3 bestN;
  // the nearest face of m (the ray starts at org in its coordinates) nearer than tBest
  // with `chunks` (boxes around runs of kPickChunk triangles) a run the ray meets nowhere nearer is skipped whole
  auto scan = [&](const rs::Mesh& m, const rs::Vec3& org, double& tBest, rs::Vec3& nBest, int& triBest,
                  const std::vector<rs::Box>* chunks) {
    std::mutex found;
    const double t0 = tBest;
    const size_t runs = (m.t.size() + kPickChunk - 1) / kPickChunk;
    rs::parallelFor(runs, 128, [&](size_t runBegin, size_t runEnd) {
      double localT = t0;
      int localTri = -1;
      rs::Vec3 localN;
      for (size_t run = runBegin; run < runEnd; ++run) {
      if (chunks && !rayMeetsBox(org, d, (*chunks)[run], localT)) continue;
      for (size_t k = run * kPickChunk; k < std::min(m.t.size(), (run + 1) * kPickChunk); ++k) {
        const rs::Tri& t = m.t[k];
        const rs::Vec3 &a = m.v[t.a], &b = m.v[t.b], &c = m.v[t.c];
        const rs::Vec3 e1 = b - a, e2 = c - a;
        const rs::Vec3 pv = rs::cross(d, e2);
        const double det = rs::dot(e1, pv);
        if (std::fabs(det) < 1e-12) continue;
        const rs::Vec3 tv = org - a;
        const double u = rs::dot(tv, pv) / det;
        if (u < 0 || u > 1) continue;
        const rs::Vec3 qv = rs::cross(tv, e1);
        const double v = rs::dot(d, qv) / det;
        if (v < 0 || u + v > 1) continue;
        const double tt = rs::dot(e2, qv) / det;
        if (tt > 0 && tt < localT && o.z + d.z * tt <= clipZ_) {  // above the layer view the model is not drawn
          localT = tt;
          localN = rs::cross(e1, e2);
          localTri = static_cast<int>(k);
        }
      }
      }
      std::lock_guard<std::mutex> lock(found);
      if (localT < tBest) {
        tBest = localT;
        nBest = localN;
        triBest = localTri;
      }
    });
  };
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    const bool sup = withSupports && it.supports && it.supports->mesh;
    const bool boxHit = rayMeetsBox(o, d, it.box, bestT);  // this runs on every mouse move
    if (!it.visible || (!boxHit && !sup)) continue;
    double modelT = bestT;
    int modelTri = -1;
    rs::Vec3 modelN;
    // the shared mesh with the ray moved into its coordinates: the same hit, no moved copy of the model made
    if (boxHit && it.local) scan(*it.local, o - it.pl.position, modelT, modelN, modelTri, &pickChunksOf(it.local).boxes);
    if (sup) {
      const rs::Vec3 so = o - Scene::supportShift(it);
      const PickChunks& sc = pickChunksOf(it.supports->mesh);  // not touched again until the scan ends
      if (rayMeetsBox(so, d, sc.whole, modelT)) scan(*it.supports->mesh, so, modelT, modelN, modelTri, &sc.boxes);
    }
    if (modelT < bestT) {
      bestT = modelT;
      bestN = modelN;
      bestTri = modelTri;
      best = i;
    }
  }
  const QVector3D bestNormal = QVector3D(static_cast<float>(bestN.x), static_cast<float>(bestN.y), static_cast<float>(bestN.z)).normalized();
  const QVector3D bestHit = best >= 0 ? r.origin + r.dir * static_cast<float>(bestT) : QVector3D();
  if (best >= 0 && normal) *normal = bestNormal;
  if (best >= 0 && hit) *hit = bestHit;
  if (triangle) *triangle = bestTri;
  if (memo.on) memo = {true, true, withSupports, p, best, bestTri, bestHit, bestNormal};
  return best;
}

// ------------------------------------------------------------------ gizmo

std::vector<std::pair<int, QVector3D>> Viewport::supportPointsOf(int m, int k) const {
  std::vector<std::pair<int, QVector3D>> r;
  if (m < 0 || m >= scene_->count()) return r;
  const ModelItem& it = scene_->at(m);
  if (!it.visible || !it.supports || k < 0 || k >= static_cast<int>(it.supports->supports.size())) return r;
  const rs::Support& s = it.supports->supports[static_cast<size_t>(k)];
  if (s.brace) return r;
  const rs::Vec3 sh = Scene::supportShift(it);
  auto add = [&](int id, const rs::Vec3& p) {
    r.push_back({id, V3(static_cast<float>(p.x + sh.x), static_cast<float>(p.y + sh.y), static_cast<float>(p.z + sh.z))});
  };
  add(0, s.tip);
  add(1, s.tipJoin);
  if (rs::length(s.knee - s.tipJoin) > 1e-6) add(2, s.knee);
  add(3, s.onModel || s.joined ? s.base : rs::Vec3{s.knee.x, s.knee.y, 0});  // the foot: under the knee on the plate
  return r;
}

std::vector<std::pair<int, QVector3D>> Viewport::pickedSupportPoints() const {
  if (!supportEdit_ || !supAdvanced_ || supSel_.size() != 1) return {};
  return supportPointsOf(supSel_[0].first, supSel_[0].second);
}

std::vector<Viewport::SupPoint> Viewport::shownSupportPoints() const {
  std::vector<SupPoint> r;
  if (!supportEdit_ || !supAdvanced_) return r;
  const QMatrix4x4 vp = projMatrix() * viewMatrix();
  auto add = [&](int m, int k) {
    std::vector<QPointF> kept;  // points that would lie on one another on the screen show as one (the first stays)
    for (const auto& [id, w] : supportPointsOf(m, k)) {
      const QPointF q = project(vp, w);
      bool near = false;
      for (const QPointF& o : kept) near = near || std::hypot(q.x() - o.x(), q.y() - o.y()) < 10;
      if (near) continue;
      kept.push_back(q);
      r.push_back({m, k, id, w});
    }
  };
  if (supSel_.size() == 1) add(supSel_[0].first, supSel_[0].second);
  if (advModel_ >= 0 && !(supSel_.size() == 1 && supSel_[0] == std::make_pair(advModel_, advSup_))) add(advModel_, advSup_);
  return r;
}

bool Viewport::supportPointAt(const QPoint& p, int& model, int& index, int& id, double reach) const {
  const QMatrix4x4 vp = projMatrix() * viewMatrix();
  double bd = reach;
  bool found = false;
  for (const SupPoint& s : shownSupportPoints()) {
    const QPointF q = project(vp, s.w);
    const double d = std::hypot(q.x() - p.x(), q.y() - p.y());
    if (d < bd) {
      bd = d;
      model = s.model;
      index = s.index;
      id = s.id;
      found = true;
    }
  }
  return found;
}

int Viewport::supportPartAt(const QPoint& p, QVector3D& a, QVector3D& b, float& radius) const {
  if (!supportEdit_ || !supAdvanced_ || supSel_.size() != 1) return -1;
  const auto [m, k] = supSel_[0];
  if (m >= scene_->count()) return -1;
  const ModelItem& it = scene_->at(m);
  if (!it.visible || !it.supports || k >= static_cast<int>(it.supports->supports.size())) return -1;
  const rs::Support& s = it.supports->supports[static_cast<size_t>(k)];
  if (s.brace) return -1;
  const rs::Vec3 sh = Scene::supportShift(it);
  auto w = [&](const rs::Vec3& q) { return V3(static_cast<float>(q.x + sh.x), static_cast<float>(q.y + sh.y), static_cast<float>(q.z + sh.z)); };
  const bool bent = rs::length(s.knee - s.tipJoin) > 1e-6;
  struct Piece {
    V3 a, b;
    int joint;  // the joint the gizmo takes: the tip arm's end, the middle's end, the column's top
  };
  const unsigned parts = pickableParts();
  std::vector<Piece> pieces;
  if (parts & rs::kPartTips) pieces.push_back({w(s.tip), w(s.tipJoin), 1});
  if (bent && parts & rs::kPartMiddles) pieces.push_back({w(s.tipJoin), w(s.knee), 2});
  if (parts & rs::kPartMiddles) pieces.push_back({w(s.knee), w(s.onModel ? s.base : rs::Vec3{s.knee.x, s.knee.y, 0}), bent ? 2 : 1});
  const Ray r = rayAt(p);
  const V3 d = r.dir.normalized();
  int best = -1;
  double bestT = 1e30;
  for (const Piece& q : pieces) {
    if ((q.b - q.a).length() < 1e-6f) continue;
    double t = 0;
    const double dist = raySegment(r.origin, d, q.a, q.b, t);
    const double wpp = 2.0 * (ortho_ ? dist_ : t) * std::tan(kFov * 0.5f * kDeg) / std::max(1, height());
    if (dist <= s.size.columnD / 2 + 4 * wpp && t < bestT) {
      bestT = t;
      best = q.joint;
      a = q.a;
      b = q.b;
      radius = static_cast<float>(s.size.columnD / 2 * 1.3);
    }
  }
  return best;
}

void Viewport::setAdvanced(bool on) {
  supAdvanced_ = on;
  advModel_ = advSup_ = -1;
  advPartId_ = -1;
  if (on && !advHint_) {
    advHint_ = new QLabel(this);
    advHint_->setWordWrap(true);
    advHint_->setFixedWidth(360);
    advHint_->setAttribute(Qt::WA_TransparentForMouseEvents);
    advHint_->setStyleSheet("background: rgba(38, 40, 46, 235); color: #d8dbe0; border-radius: 6px; padding: 8px 12px;");
    advHint_->setText("<b>" + lang::tr("support.edit.title") + "</b><br>" +
                      lang::tr("support.edit.tip"));
  }
  if (advHint_) {
    advHint_->setVisible(on);
    if (on) {
      advHint_->adjustSize();
      advHint_->move(16, height() - advHint_->height() - 16);
    }
  }
  update();
}

bool Viewport::supportGizmoAnchor(QVector3D& a) const {
  const auto pts = pickedSupportPoints();
  if (pts.empty()) return false;
  a = pts[0].second;
  for (const auto& [id, w] : pts)
    if (id == supPoint_) a = w;
  if (drag_.active && drag_.support) a += drag_.delta;
  return true;
}

bool Viewport::gizmoAnchor(QVector3D& a) const {
  if (supportGizmoAnchor(a)) return true;
  if (tool_ == Tool::None) return false;
  const rs::Box b = scene_->selectionBox();
  if (!b.valid()) return false;
  const rs::Vec3 c = b.center();
  a = V3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z));
  if (drag_.active && drag_.tool == Tool::Move) a += drag_.delta;
  if (mdrag_.active) a += mdrag_.delta;  // the gizmo follows a dragged model
  return true;
}

// The gizmo keeps a constant size on screen, whatever the zoom or the size of the model.
float Viewport::gizmoLen(const QVector3D& anchor) const {
  constexpr float kGizmoPixels = 110.f;  // big enough to grab and to see on a picked (blue) model
  const float d = ortho_ ? dist_ : (eyePos() - anchor).length();
  const float worldPerPixel = 2.f * d * std::tan(kFov * 0.5f * kDeg) / static_cast<float>(std::max(1, height()));
  return std::max(0.5f, kGizmoPixels * worldPerPixel);
}

QPointF Viewport::project(const QMatrix4x4& vp, const QVector3D& w) const {
  const QVector4D c = vp * QVector4D(w, 1.f);
  if (c.w() < 1e-4f) return QPointF(-1e6, -1e6);
  return QPointF((c.x() / c.w() * 0.5 + 0.5) * width(), (0.5 - c.y() / c.w() * 0.5) * height());
}

// Handle ids: 0..2 = X/Y/Z axis (arrow, ring or scale handle), 3 = XY plane (move), 4 = centre (scale).
int Viewport::hitTest(const QPoint& p) const {
  V3 A;
  if (!gizmoAnchor(A)) return -1;
  const Tool tool = gizmoTool();
  const float L = gizmoLen(A);
  const QMatrix4x4 vp = projMatrix() * viewMatrix();
  const QPointF m(p), a2 = project(vp, A);
  double best = 1e9;
  int bestH = -1;
  auto consider = [&](int h, double d, double limit) {
    if (d < limit && d < best) {
      best = d;
      bestH = h;
    }
  };
  if (tool == Tool::Move) {
    for (int i = 0; i < 3; ++i) consider(i, segDist(m, a2, project(vp, A + axisVec(i) * L)), 12.0);
    if (bestH < 0)
      for (int h : kPlaneHandles) {
        int a, b;
        planeAxes(h, a, b);
        const QPointF c = project(vp, A + (axisVec(a) + axisVec(b)) * (0.32f * L));
        consider(h, std::hypot(m.x() - c.x(), m.y() - c.y()), 10.0);
      }
  } else if (tool == Tool::Rotate) {
    for (int i = 0; i < 3; ++i) {
      V3 u, v;
      basisFor(axisVec(i), u, v);
      QPointF prev = project(vp, A + 0.9f * L * u);
      for (int k = 1; k <= 48; ++k) {
        const float t = 2.f * static_cast<float>(kPi) * k / 48;
        const QPointF cur = project(vp, A + 0.9f * L * (std::cos(t) * u + std::sin(t) * v));
        consider(i, segDist(m, prev, cur), 8.0);
        prev = cur;
      }
    }
  } else if (tool == Tool::Scale) {
    if (std::hypot(m.x() - a2.x(), m.y() - a2.y()) < 11.0) return 4;
    for (int i = 0; i < 3; ++i) consider(i, segDist(m, a2, project(vp, A + axisVec(i) * (0.9f * L))), 9.0);
  }
  return bestH;
}

void Viewport::buildGizmo(std::vector<Part>& parts) const {
  if (advPartId_ >= 0) {  // the part of the picked support under the cursor
    Part pt;
    pt.color = QVector4D(0.98f, 0.9f, 0.15f, 0.9f);
    addTube(pt.v, advPartA_, advPartB_, advPartR_, 12);
    parts.push_back(std::move(pt));
  }
  for (const SupPoint& sp : shownSupportPoints()) {  // advanced mode: the joints of a support as balls, the gizmo's one lit
    const bool lit = supSel_.size() == 1 && supSel_[0] == std::make_pair(sp.model, sp.index) && sp.id == supPoint_;
    Part pt;
    pt.color = lit ? QVector4D(1.f, 0.9f, 0.4f, 1.f) : QVector4D(0.12f, 0.2f, 0.95f, 1.f);
    addSphere(pt.v, sp.w, gizmoLen(sp.w) * 0.07f);
    parts.push_back(std::move(pt));
  }
  V3 A;
  if (!gizmoAnchor(A)) return;
  const Tool tool = gizmoTool();
  const float L = gizmoLen(A);
  const int active = drag_.active ? drag_.handle : hover_;
  auto hot = [&](int h) { return h == active; };

  if (tool == Tool::Move) {
    for (int i = 0; i < 3; ++i) {
      Part pt;
      pt.color = axisColor(i, hot(i));
      const V3 e = axisVec(i);
      addTube(pt.v, A, A + e * (0.82f * L), L * (hot(i) ? 0.024f : 0.016f), 10);
      addCone(pt.v, A + e * (0.78f * L), A + e * L, L * (hot(i) ? 0.085f : 0.07f), 16);
      parts.push_back(std::move(pt));
    }
    for (int h : kPlaneHandles) {
      int a, b;
      planeAxes(h, a, b);
      Part c;
      c.color = hot(h) ? QVector4D(1.f, 0.9f, 0.4f, 1.f) : QVector4D(0.92f, 0.94f, 0.97f, 1.f);
      addCube(c.v, A + (axisVec(a) + axisVec(b)) * (0.32f * L), L * (hot(h) ? 0.07f : 0.055f));
      parts.push_back(std::move(c));
    }
  } else if (tool == Tool::Rotate) {
    for (int i = 0; i < 3; ++i) {
      Part pt;
      pt.color = axisColor(i, hot(i));
      addRing(pt.v, A, axisVec(i), 0.9f * L, L * (hot(i) ? 0.022f : 0.014f));
      parts.push_back(std::move(pt));
    }
  } else if (tool == Tool::Scale) {
    for (int i = 0; i < 3; ++i) {
      Part pt;
      pt.color = axisColor(i, hot(i));
      const V3 e = axisVec(i);
      addTube(pt.v, A, A + e * (0.9f * L), L * (hot(i) ? 0.024f : 0.016f), 10);
      addCube(pt.v, A + e * (0.9f * L), L * (hot(i) ? 0.07f : 0.055f));
      parts.push_back(std::move(pt));
    }
    Part c;
    c.color = hot(4) ? QVector4D(1.f, 1.f, 1.f, 1.f) : QVector4D(0.85f, 0.88f, 0.92f, 1.f);
    addCube(c.v, A, L * 0.075f);
    parts.push_back(std::move(c));
  }
}

void Viewport::drawGizmo() {
  std::vector<Part> parts;
  buildGizmo(parts);
  if (parts.empty()) return;
  glDisable(GL_DEPTH_TEST);
  // A dark rim first under every part (the part pushed out along its normals), so the handles stand out on any
  // model, the blue of a picked one too; then the parts themselves over the rims.
  V3 A;
  const float rim = (gizmoAnchor(A) ? gizmoLen(A) : 1.f) * 0.02f;
  for (const Part& p : parts) {
    std::vector<float> out = p.v;
    for (size_t k = 0; k + 5 < out.size(); k += 6)
      for (int c = 0; c < 3; ++c) out[k + c] += out[k + 3 + c] * rim;
    draw(upload(out), GL_TRIANGLES, QVector4D(0.04f, 0.05f, 0.06f, 0.85f * p.color.w()), true);
  }
  for (const Part& p : parts) draw(upload(p.v), GL_TRIANGLES, p.color, true);
  glEnable(GL_DEPTH_TEST);
}

void Viewport::beginDrag(int handle, const QPoint& pos) {
  V3 A;
  if (!gizmoAnchor(A)) return;
  const Tool tool = gizmoTool();
  const rs::Box b = scene_->selectionBox();
  drag_ = Drag();
  drag_.active = true;
  drag_.handle = handle;
  drag_.tool = tool;
  drag_.anchor = A;
  drag_.pivot = V3(A.x(), A.y(), static_cast<float>(b.mn.z));
  drag_.minZ = b.mn.z;
  if (QVector3D unused; supportGizmoAnchor(unused)) {  // the tip may go anywhere: no floor
    drag_.support = true;
    drag_.supModel = supSel_[0].first;
    drag_.supIndex = supSel_[0].second;
    drag_.supPoint = supPoint_;
    drag_.minZ = 1e9;
  }
  drag_.len = gizmoLen(A);
  const Ray r = rayAt(pos);
  if (tool == Tool::Move) {
    if (handle < 3) {
      drag_.axis = axisVec(handle);
      drag_.s0 = lineParam(r.origin, r.dir, A, drag_.axis);
    } else {
      int pa, pb;
      planeAxes(handle, pa, pb);
      drag_.axis = axisVec(3 - pa - pb);  // the normal of the plane it moves in
      if (!planeHit(r.origin, r.dir, A, drag_.axis, drag_.hit0)) {
        drag_ = Drag();
        return;
      }
    }
  } else if (tool == Tool::Rotate) {
    drag_.axis = axisVec(handle);
    basisFor(drag_.axis, drag_.u, drag_.v);
    V3 hit;
    if (!planeHit(r.origin, r.dir, A, drag_.axis, hit)) {
      drag_ = Drag();
      return;
    }
    drag_.ang0 = drag_.lastAng = std::atan2(V3::dotProduct(hit - A, drag_.v), V3::dotProduct(hit - A, drag_.u));
  } else if (tool == Tool::Scale) {
    if (handle < 3) {
      drag_.axis = axisVec(handle);
      drag_.s0 = lineParam(r.origin, r.dir, A, drag_.axis);
    } else {
      drag_.center2d = project(projMatrix() * viewMatrix(), A);
      drag_.d0 = std::hypot(pos.x() - drag_.center2d.x(), pos.y() - drag_.center2d.y());
    }
  }
  update();
}

void Viewport::updateDrag(const QPoint& pos, Qt::KeyboardModifiers mods) {
  Drag& d = drag_;
  const Ray r = rayAt(pos);
  QString info;
  if (d.tool == Tool::Move) {
    V3 delta;
    if (d.handle < 3) {
      double s = lineParam(r.origin, r.dir, d.anchor, d.axis) - d.s0;
      if (mods & Qt::ControlModifier) s = std::round(s);
      if (d.handle == 2) s = std::max(s, -d.minZ);
      delta = d.axis * static_cast<float>(s);
    } else {
      V3 hit;
      if (!planeHit(r.origin, r.dir, d.anchor, d.axis, hit)) return;
      delta = hit - d.hit0;
      delta -= d.axis * V3::dotProduct(delta, d.axis);
      if (mods & Qt::ControlModifier) delta = V3(std::round(delta.x()), std::round(delta.y()), std::round(delta.z()));
      delta.setZ(std::max(delta.z(), static_cast<float>(-d.minZ)));
    }
    if (d.support) {  // the tip: the window works out where on the surface it lands, and shows it
      d.delta = delta;
      d.moved = true;
      emit supportTipRequested(d.supModel, d.supIndex, d.supPoint, d.anchor + delta, d.handle, false);
      emit gizmoInfo(lang::tr("viewport.footPoint")
                         .arg(signedMm(delta.x()), signedMm(delta.y()), signedMm(delta.z())));
      update();
      return;
    }
    delta = limitMove(delta, d.delta);
    d.delta = delta;
    preview_ = QMatrix4x4();
    preview_.translate(delta);
    info = lang::tr("viewport.move")
               .arg(signedMm(delta.x()), signedMm(delta.y()), signedMm(delta.z()));
  } else if (d.tool == Tool::Rotate) {
    V3 hit;
    if (!planeHit(r.origin, r.dir, d.anchor, d.axis, hit)) return;
    const double ang = std::atan2(V3::dotProduct(hit - d.anchor, d.v), V3::dotProduct(hit - d.anchor, d.u));
    double da = ang - d.lastAng;
    while (da > kPi) da -= 2 * kPi;
    while (da < -kPi) da += 2 * kPi;
    d.accum += da;
    d.lastAng = ang;
    double deg = d.accum * 180.0 / kPi;
    if (mods & Qt::ShiftModifier) deg = std::round(deg / 15.0) * 15.0;
    d.degrees = deg;
    preview_ = QMatrix4x4();
    preview_.translate(d.anchor);
    preview_.rotate(static_cast<float>(deg), d.axis);
    preview_.translate(-d.anchor);
    info = lang::tr("viewport.rotate")
               .arg(d.handle == 0 ? "X" : (d.handle == 1 ? "Y" : "Z"))
               .arg(deg, 0, 'f', 1);
  } else if (d.tool == Tool::Scale) {
    double f;
    if (d.handle < 3) {
      const double s = lineParam(r.origin, r.dir, d.anchor, d.axis);
      f = std::clamp(1.0 + (s - d.s0) / d.len, 0.05, 20.0);
    } else {
      const double dist = std::hypot(pos.x() - d.center2d.x(), pos.y() - d.center2d.y());
      f = std::clamp(1.0 + (dist - d.d0) / 150.0, 0.05, 20.0);  // +100 % per 150 px away from the centre
    }
    V3 fac(1, 1, 1);
    if (d.handle >= 3 || uniformScale_) fac = V3(static_cast<float>(f), static_cast<float>(f), static_cast<float>(f));
    else if (d.handle == 0) fac.setX(static_cast<float>(f));
    else if (d.handle == 1) fac.setY(static_cast<float>(f));
    else fac.setZ(static_cast<float>(f));
    d.factors = fac;
    preview_ = QMatrix4x4();
    preview_.translate(d.pivot);
    preview_.scale(fac);
    preview_.translate(-d.pivot);
    info = lang::tr("viewport.scale")
               .arg(fac.x() * 100, 0, 'f', 1)
               .arg(fac.y() * 100, 0, 'f', 1)
               .arg(fac.z() * 100, 0, 'f', 1);
  }
  d.moved = true;
  liveSupports();
  emit gizmoInfo(info);
  update();
}

void Viewport::liveClear() {
  ++liveGen_;
  liveAgain_ = false;
  if (live_.empty()) return;
  makeCurrent();  // the buffers go with the context they belong to
  live_.clear();
  doneCurrent();
}

const Viewport::LiveSupport* Viewport::liveOf(int model) const {
  if (!drag_.active) return nullptr;
  for (const LiveSupport& l : live_)
    if (l.model == model) return &l;
  return nullptr;
}

void Viewport::liveSupports() {
  const Drag& d = drag_;
  if (!d.active || d.support ||
      !(d.tool == Tool::Rotate || d.tool == Tool::Scale || (d.tool == Tool::Move && std::fabs(d.delta.z()) > 1e-6)))
    return;
  if (liveFut_.valid()) {  // one at a time: the latest state is made when this one is done
    liveAgain_ = true;
    return;
  }
  std::vector<std::pair<int, ModelItem>> items;
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.selected || !it.visible || !it.supports) continue;
    ModelItem c;  // what placing it needs, without its world mesh: that is made anew
    c.base = it.base;
    c.pl = it.pl;
    c.lift = it.lift;
    c.supports = it.supports;
    items.push_back({i, std::move(c)});
  }
  if (items.empty()) return;
  if (!liveTick_) {
    liveTick_ = new QTimer(this);
    liveTick_->setInterval(30);
    connect(liveTick_, &QTimer::timeout, this, &Viewport::liveHarvest);
  }
  liveFutGen_ = liveGen_;
  liveFut_ = std::async(std::launch::async, [items = std::move(items), d]() mutable {
    std::vector<LiveSupport> out;
    for (auto& [i, c] : items) {
      if (d.tool == Tool::Rotate) {
        const rs::Mat3 r = d.handle == 0   ? rs::Mat3::rotationX(d.degrees)
                           : d.handle == 1 ? rs::Mat3::rotationY(d.degrees)
                                           : rs::Mat3::rotationZ(d.degrees);
        Scene::rotateItem(c, r, {d.anchor.x(), d.anchor.y(), d.anchor.z()});
      } else if (d.tool == Tool::Scale) {
        Scene::scaleItem(c, {d.factors.x(), d.factors.y(), d.factors.z()}, {d.pivot.x(), d.pivot.y(), d.pivot.z()});
      } else {
        Scene::translateItem(c, {d.delta.x(), d.delta.y(), d.delta.z()});
      }
      LiveSupport l;
      l.model = i;
      l.set = c.supports;
      if (l.set) {
        (void)l.set->viewMesh();  // made here, not on the screen thread
        const rs::Vec3 sh = Scene::supportShift(c);
        QMatrix4x4 t;
        t.translate(static_cast<float>(sh.x), static_cast<float>(sh.y), 0.f);
        l.toModel = itemMatrix(c).inverted() * t;
      }
      out.push_back(std::move(l));
    }
    return out;
  });
  liveTick_->start();
}

void Viewport::liveHarvest() {
  if (!liveFut_.valid() || liveFut_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  std::vector<LiveSupport> got = liveFut_.get();
  if (liveFutGen_ == liveGen_ && drag_.active) {
    makeCurrent();
    for (LiveSupport& l : got)
      if (l.set && l.set->viewMesh()) l.gpu = uploadMesh(*l.set->viewMesh());
    live_ = std::move(got);
    doneCurrent();
    update();
  }
  if (liveAgain_ && drag_.active) {
    liveAgain_ = false;
    liveSupports();
  } else {
    liveTick_->stop();
  }
}

void Viewport::endDrag(bool commit) {
  guard_.reset();
  liveClear();
  const Drag d = drag_;
  drag_ = Drag();
  preview_ = QMatrix4x4();
  emit gizmoInfo(QString());
  if (d.support) {
    setSupportPreview({});
    if (commit && d.moved) emit supportTipRequested(d.supModel, d.supIndex, d.supPoint, d.anchor + d.delta, d.handle, true);
    update();
    return;
  }
  if (commit && d.active && d.moved) {
    if (d.tool == Tool::Move) {
      commitMove(d.delta);
    } else if (d.tool == Tool::Rotate && std::fabs(d.degrees) > 1e-6) {
      const rs::Mat3 m = d.handle == 0   ? rs::Mat3::rotationX(d.degrees)
                         : d.handle == 1 ? rs::Mat3::rotationY(d.degrees)
                                         : rs::Mat3::rotationZ(d.degrees);
      scene_->rotateSelected(m, {d.anchor.x(), d.anchor.y(), d.anchor.z()});
    } else if (d.tool == Tool::Scale) {
      scene_->scaleSelected({d.factors.x(), d.factors.y(), d.factors.z()}, {d.pivot.x(), d.pivot.y(), d.pivot.z()});
    }
  }
  update();
}

// ------------------------------------------------------------------ input

void Viewport::mousePressEvent(QMouseEvent* e) {
  const profile::Scope pressNote("press");
  setFocus();
  lastPos_ = pressPos_ = e->pos();
  moved_ = false;
  if (e->button() == Qt::RightButton) {  // the camera will turn around the model point under the cursor
    QVector3D hit;
    pivot_ = pickHit(e->pos(), &hit) >= 0 ? hit : target_;
    return;
  }
  if (e->button() != Qt::LeftButton) return;
  if (measure_) {  // the ruler takes the clicks: the first one starts, the second one ends a distance
    MeasureEnd end;
    rs::Vec3 w;
    if (!measureTarget(e->pos(), end, w)) return;
    if (!measureHaveA_) {
      measureA_ = end;
      measureHaveA_ = true;
    } else {
      Measurement m;
      m.a = measureA_;
      m.b = end;
      m.plate = scene_->currentPlate();
      measurements_.push_back(m);
      measureHaveA_ = false;
      rs::Vec3 a, b;
      if (scene_->endPosition(m.a, a) && scene_->endPosition(m.b, b))
        emit measured(lang::tr("viewport.measure")
                          .arg(rs::length(b - a), 0, 'f', 2)
                          .arg(std::fabs(b.x - a.x), 0, 'f', 2)
                          .arg(std::fabs(b.y - a.y), 0, 'f', 2)
                          .arg(std::fabs(b.z - a.z), 0, 'f', 2));
    }
    update();
    return;
  }
  if (holeEdit_) {
    int m = -1, k = -1;
    if (e->modifiers() & Qt::ControlModifier) {
      if (pickHole(e->pos(), m, k)) emit holeRemoveRequested(m, k);
      return;
    }
    QVector3D hit, n;
    const int i = pickHit(e->pos(), &hit, &n);
    if (i >= 0) {
      emit holeAddRequested(i, hit, n);
      return;
    }
  }
  if (supportEdit_) {
    int m = -1, k = -1;
    if (QVector3D ga; supportGizmoAnchor(ga) && !(e->modifiers() & Qt::ControlModifier)) {
      if (const int h = hitTest(e->pos()); h >= 0) {  // the gizmo of the picked support's point
        beginDrag(h, e->pos());
        return;
      }
    }
    if (supAdvanced_ && !(e->modifiers() & Qt::ControlModifier)) {
      const bool alt = e->modifiers() & Qt::AltModifier;
      int pm = -1, pk = -1, pi = -1;
      if (alt && !supportPointAt(e->pos(), pm, pk, pi) && pickSupport(e->pos(), pm, pk)) {  // Alt: no need to pick it first
        advModel_ = pm;
        advSup_ = pk;
        if (!supportPointAt(e->pos(), pm, pk, pi, 1e9)) pm = -1;  // the nearest of its points
      } else if (!alt) {
        advModel_ = advSup_ = -1;
        if (!supportPointAt(e->pos(), pm, pk, pi)) pm = -1;
      }
      if (pm >= 0) {  // a point of a support: the support is picked and the gizmo takes the point
        if (supSel_ != std::vector<std::pair<int, int>>{{pm, pk}}) setSupportSelection({{pm, pk}});
        supPoint_ = pi;
        if (alt) beginDrag(3, e->pos());  // with Alt it is dragged at once, over the horizontal plane
        else update();
        return;
      }
      QVector3D pa, pb;
      float pr = 0;
      if (const int part = alt ? -1 : supportPartAt(e->pos(), pa, pb, pr); part >= 0) {  // a click on a part: its joint
        supPoint_ = part;
        update();
        return;
      }
    }
    const bool alt = e->modifiers() & Qt::AltModifier, ctrl = e->modifiers() & Qt::ControlModifier;
    // a support under the cursor is picked (Shift: added to the picked ones or taken out), and dragging it moves
    // its tip over the model
    if (!alt && pickSupport(e->pos(), m, k)) {
      std::vector<std::pair<int, int>> sel = supSel_;
      const auto at = std::find(sel.begin(), sel.end(), std::make_pair(m, k));
      if (e->modifiers() & Qt::ShiftModifier) {
        if (at != sel.end()) sel.erase(at);
        else sel.push_back({m, k});
      } else if (at == sel.end()) {
        sel = {{m, k}};
      }
      setSupportSelection(sel);
      if (!(e->modifiers() & Qt::ShiftModifier) && !ctrl && !supAdvanced_) {  // (advanced: the gizmo moves it)
        supDrag_.pending = true;
        supDrag_.model = m;
        supDrag_.index = k;
      }
      return;
    }
    // Alt (Ctrl+Alt: a thin one) on a support: a click puts a support on it (or the foot of the one waiting), a drag
    // moves its foot, or the end of a brace
    if (alt && !(e->modifiers() & Qt::ShiftModifier) && !supAdvanced_ && pickSupport(e->pos(), m, k)) {
      supDrag_ = SupDrag();
      supDrag_.pending = supDrag_.base = true;
      supDrag_.drag = true;
      supDrag_.model = m;
      supDrag_.index = k;
      pickHit(e->pos(), &supDrag_.at, &supDrag_.normal, nullptr, true);
      return;
    }
    QVector3D hit, n;
    const int i = pickHit(e->pos(), &hit, &n, nullptr, alt);
    if (i >= 0) {
      if (!(alt && (e->modifiers() & Qt::ShiftModifier))) clearSupportSelection();  // Alt+Shift copies the picked one
      ghostModel_ = -1;
      setSupportPreview({});
      if (!supAdvanced_) emit supportAddRequested(i, hit, n, ctrl, alt);  // advanced editing adds none
      return;
    }
    const Ray r = rayAt(e->pos());
    V3 floor;
    if (alt && !supAdvanced_ && planeHit(r.origin, r.dir, V3(0, 0, 0), V3(0, 0, 1), floor)) {
      emit supportFootRequested(floor, false);  // after an Alt+click on the model: where that support stands
      return;
    }
    clearSupportSelection();
  }
  const int h = hitTest(e->pos());
  if (h >= 0) {
    beginDrag(h, e->pos());
    return;
  }
  QVector3D hit;
  int i = pickHit(e->pos(), &hit);
  if (i < 0) {  // a click on another plate makes it the current one, and picks its model under the cursor
    const int p = plateAt(e->pos());
    if (p >= 0 && p != scene_->currentPlate()) {
      scene_->setCurrentPlate(p);
      i = pickHit(e->pos(), &hit);
      if (i < 0) {
        scene_->select(-1);
        return;
      }
    }
  }
  const bool additive = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
  if (i >= 0) {
    // Pressing a model selects it at once, and holding the button drags the selected models over the platform.
    if (additive) scene_->toggleSelect(i);
    else if (!scene_->at(i).selected) scene_->select(i);
    emit picked(i);
    if (scene_->at(i).selected) {
      mdrag_ = ModelDrag();
      mdrag_.pending = true;
      mdrag_.hit0 = hit;
      mdrag_.planeZ = hit.z();
    }
    return;
  }
  banding_ = true;  // empty space: selection rectangle; a plain click clears the selection on release
}

void Viewport::updateModelDrag(const QPoint& pos, Qt::KeyboardModifiers mods) {
  const Ray r = rayAt(pos);
  V3 hit;
  if (!planeHit(r.origin, r.dir, V3(0, 0, static_cast<float>(mdrag_.planeZ)), V3(0, 0, 1), hit)) return;
  V3 delta = hit - mdrag_.hit0;
  delta.setZ(0);
  if (mods & Qt::ControlModifier) delta = V3(std::round(delta.x()), std::round(delta.y()), 0);
  delta = limitMove(delta, mdrag_.delta);
  mdrag_.active = true;
  mdrag_.delta = delta;
  preview_ = QMatrix4x4();
  preview_.translate(delta);
  emit gizmoInfo(lang::tr("viewport.moveXY")
                     .arg(signedMm(delta.x()), signedMm(delta.y())));
  update();
}

void Viewport::endModelDrag(bool commit) {
  guard_.reset();
  const ModelDrag d = mdrag_;
  mdrag_ = ModelDrag();
  preview_ = QMatrix4x4();
  emit gizmoInfo(QString());
  if (commit && d.active && (d.delta.x() != 0 || d.delta.y() != 0)) commitMove(QVector3D(d.delta.x(), d.delta.y(), 0));
  update();
}

void Viewport::finishBand(Qt::KeyboardModifiers mods) {
  const QRect rect = QRect(pressPos_, lastPos_).normalized();
  const QMatrix4x4 vp = projMatrix() * viewMatrix();
  if (supportEdit_) {  // supports with an end of a shown part in the rectangle (Shift/Ctrl: added to the picked)
    std::vector<std::pair<int, int>> sel;
    const unsigned parts = pickableParts();
    if (mods & (Qt::ControlModifier | Qt::ShiftModifier)) sel = supSel_;
    for (int m = 0; m < scene_->count(); ++m) {
      const ModelItem& it = scene_->at(m);
      if (!it.visible || !it.supports) continue;
      const rs::Vec3 sh = Scene::supportShift(it);
      for (size_t k = 0; k < it.supports->supports.size(); ++k) {
        const rs::Support& s = it.supports->supports[k];
        auto inRect = [&](const rs::Vec3& p) {
          return rect.contains(project(vp, V3(static_cast<float>(p.x + sh.x), static_cast<float>(p.y + sh.y),
                                              static_cast<float>(p.z + sh.z))).toPoint());
        };
        const auto pieces = pickablePieces(s, parts);
        if (std::any_of(pieces.begin(), pieces.end(), [&](const auto& q) { return inRect(q.first) || inRect(q.second); }))
          sel.push_back({m, static_cast<int>(k)});
      }
    }
    setSupportSelection(sel);
    return;
  }
  std::vector<int> rows;
  if (mods & (Qt::ControlModifier | Qt::ShiftModifier)) rows = scene_->selection();
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible || !it.box.valid()) continue;
    // screen-space bounds of the model's box (QRectF::united ignores empty rectangles, so min / max by hand)
    double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
    for (int c = 0; c < 8; ++c) {
      const QPointF p = project(vp, V3(static_cast<float>(c & 1 ? it.box.mx.x : it.box.mn.x),
                                       static_cast<float>(c & 2 ? it.box.mx.y : it.box.mn.y),
                                       static_cast<float>(c & 4 ? it.box.mx.z : it.box.mn.z)));
      x0 = std::min(x0, p.x());
      y0 = std::min(y0, p.y());
      x1 = std::max(x1, p.x());
      y1 = std::max(y1, p.y());
    }
    const bool hit = x0 <= rect.right() && x1 >= rect.left() && y0 <= rect.bottom() && y1 >= rect.top();
    if (hit && std::find(rows.begin(), rows.end(), i) == rows.end()) rows.push_back(i);
  }
  scene_->setSelection(rows);
}

void Viewport::mouseMoveEvent(QMouseEvent* e) {
  const profile::Scope moveNote("move");
  pickMemo_ = PickMemo{};
  pickMemo_.on = !e->buttons();  // a hover changes neither the scene nor the camera until it is handled
  struct MemoOff {
    PickMemo& m;
    ~MemoOff() { m.on = false; }
  } memoOff{pickMemo_};
  const QPoint d = e->pos() - lastPos_;
  lastPos_ = e->pos();
  if ((e->pos() - pressPos_).manhattanLength() > 4) moved_ = true;
  if (drag_.active && (e->buttons() & Qt::LeftButton)) {
    if ((e->pos() - pressPos_).manhattanLength() > 2) updateDrag(e->pos(), e->modifiers());
    return;
  }
  if ((e->buttons() & Qt::LeftButton) && supDrag_.pending && supDrag_.base) {
    if (moved_ && supDrag_.drag) {
      QVector3D at;
      bool onSupport = false;
      if (baseTarget(e->pos(), at, onSupport))
        emit supportBaseRequested(supDrag_.model, supDrag_.index, supDrag_.at, at, onSupport, false);
      else setSupportPreview({});
      emit gizmoInfo(lang::tr("viewport.baseDrag"));
    }
    return;
  }
  if ((e->buttons() & Qt::LeftButton) && supDrag_.pending) {
    if (moved_) {
      QVector3D hit, n;
      const bool over = pickHit(e->pos(), &hit, &n) == supDrag_.model;
      setCursor(over ? Qt::CrossCursor : Qt::ForbiddenCursor);
      if (over) emit supportPreviewRequested(supDrag_.model, supDrag_.index, hit, n);
      else setSupportPreview({});
      emit gizmoInfo(lang::tr("viewport.supportDrag"));
    }
    return;
  }
  if ((e->buttons() & Qt::LeftButton) && mdrag_.pending) {
    if (moved_) updateModelDrag(e->pos(), e->modifiers());
    return;
  }
  if ((e->buttons() & Qt::LeftButton) && banding_ && moved_) {
    if (!band_) band_ = new QRubberBand(QRubberBand::Rectangle, this);
    band_->setGeometry(QRect(pressPos_, e->pos()).normalized());
    band_->show();
    return;
  }
  if (e->buttons() & Qt::RightButton) {
    // A sideways drag turns around the vertical of the world (the horizon stays level; upside down the direction
    // flips so the scene still follows the mouse), an up-down drag around the screen's horizontal axis with no stop
    // at the top or the bottom, so the camera can go over the top and under the plate. The pivot stays put on screen.
    const QVector3D right = QVector3D::crossProduct(-eyeDir_, up_).normalized();
    const float side = up_.z() < 0 ? -1.f : 1.f;
    const QQuaternion q = QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), -d.x() * 0.4f * side) *
                          QQuaternion::fromAxisAndAngle(right, -d.y() * 0.4f);
    const QVector3D eye = pivot_ + q.rotatedVector(eyePos() - pivot_);
    target_ = pivot_ + q.rotatedVector(target_ - pivot_);
    eyeDir_ = (eye - target_).normalized();
    up_ = q.rotatedVector(up_);
    up_ = (up_ - QVector3D::dotProduct(up_, eyeDir_) * eyeDir_).normalized();  // keep the frame square
    update();
    emit cameraChanged(eyeDir_, up_);
  } else if (e->buttons() & Qt::MiddleButton) {
    // Dragging moves the scene with the cursor, in the plane of the screen.
    const float k = dist_ * 0.0016f;
    const QVector3D right = QVector3D::crossProduct(-eyeDir_, up_).normalized();
    target_ += -right * (d.x() * k) + up_ * (d.y() * k);
    update();
  } else if (!e->buttons() && measure_) {
    if (measureHaveA_) {  // the distance so far follows the cursor
      MeasureEnd end;
      measureHoverOk_ = measureTarget(e->pos(), end, measureHover_);
      update();
    }
    setCursor(Qt::CrossCursor);
  } else if (!e->buttons() && holeEdit_) {
    int m = -1, k = -1;
    if (e->modifiers() & Qt::ControlModifier) setCursor(pickHole(e->pos(), m, k) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    else setCursor(pick(e->pos()) >= 0 ? Qt::CrossCursor : Qt::ArrowCursor);
  } else if (!e->buttons() && supportEdit_) {
    int pm = -1, pk = -1, pi = -1;
    if (supAdvanced_) {  // with Alt held the points of the support under the cursor show up: Alt+drag takes one
      if (!(e->modifiers() & Qt::AltModifier)) pm = pk = -1;
      else if (!supportPointAt(e->pos(), pm, pk, pi) && !pickSupport(e->pos(), pm, pk)) pm = pk = -1;
      if (pm != advModel_ || pk != advSup_) {
        advModel_ = pm;
        advSup_ = pk;
        update();
      }
      QVector3D pa, pb;
      float pr = 0;
      const int part = (e->modifiers() & Qt::AltModifier) ? -1 : supportPartAt(e->pos(), pa, pb, pr);
      if (part != advPartId_ || (part >= 0 && pa != advPartA_)) {
        advPartId_ = part;
        advPartA_ = pa;
        advPartB_ = pb;
        advPartR_ = pr;
        update();
      }
    }
    if (QVector3D ga; supportGizmoAnchor(ga)) {
      const int h = hitTest(e->pos());
      if (h != hover_) {
        hover_ = h;
        update();
      }
      if (h >= 0) {
        setCursor(Qt::PointingHandCursor);
        return;
      }
    }
    if (int qm, qk, qi; supportPointAt(e->pos(), qm, qk, qi)) {
      setCursor(Qt::PointingHandCursor);
      return;
    }
    if (!supAdvanced_) {  // the ghost of the support a click would put here
      const bool gAlt = e->modifiers() & Qt::AltModifier, gCtrl = e->modifiers() & Qt::ControlModifier;
      int gm = -1, gk = -1;
      QVector3D gh, gn;
      // Alt over a support or the plate: where the foot of the support just put would go (the window shows it,
      // if there is such a support)
      bool foot = false;
      if (gAlt) {
        const Ray r = rayAt(e->pos());
        V3 floor;
        if (pickSupport(e->pos(), gm, gk) && pickHit(e->pos(), &gh, nullptr, nullptr, true) >= 0) {
          foot = true;
          emit supportFootGhostRequested(gh, true);
        } else if (pickHit(e->pos(), nullptr, nullptr, nullptr, true) < 0 &&
                   planeHit(r.origin, r.dir, V3(0, 0, 0), V3(0, 0, 1), floor)) {
          foot = true;
          emit supportFootGhostRequested(floor, false);
        }
        if (foot) ghostModel_ = -1;  // back over the model, its ghost comes again
      }
      const bool onSupport = foot || (!gAlt && pickSupport(e->pos(), gm, gk));
      const int gi = onSupport ? -1 : pickHit(e->pos(), &gh, &gn, nullptr, gAlt);
      if (gi >= 0) {
        if (gi != ghostModel_ || gh != ghostHit_) {  // any move: the ghost stands where the click would put it
          ghostModel_ = gi;
          ghostHit_ = gh;
          emit supportGhostRequested(gi, gh, gn, gCtrl, gAlt);
        }
      } else if (ghostModel_ >= 0 && !foot) {
        ghostModel_ = -1;
        setSupportPreview({});
      }
    }
    setCursor(pick(e->pos()) >= 0 ? Qt::CrossCursor : Qt::ArrowCursor);
  } else if (!e->buttons()) {
    const int h = hitTest(e->pos());
    if (h != hover_) {
      hover_ = h;
      setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
      update();
    }
  }
}

void Viewport::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() == Qt::RightButton && !moved_ && supPending_) {  // it cancels the support waiting for its foot
    emit supportPendingCancelled();
    return;
  }
  if (e->button() == Qt::RightButton && !moved_) {  // a right click that did not turn the camera
    emit plateMenuRequested(plateAt(e->pos()), e->globalPosition().toPoint());
    return;
  }
  if (e->button() != Qt::LeftButton) return;
  if (drag_.active) {
    endDrag(true);
    return;
  }
  if (supDrag_.pending) {
    const SupDrag d = supDrag_;
    supDrag_ = SupDrag();
    setSupportPreview({});
    emit gizmoInfo(QString());
    setCursor(Qt::ArrowCursor);
    if (d.base && (!moved_ || !d.drag)) {
      emit supportAltClicked(d.model, d.index, d.at, d.normal);
    } else if (d.base) {
      QVector3D at;
      bool onSupport = false;
      if (baseTarget(e->pos(), at, onSupport)) emit supportBaseRequested(d.model, d.index, d.at, at, onSupport, true);
    } else if (moved_) {
      QVector3D hit, n;
      if (pickHit(e->pos(), &hit, &n) == d.model) emit supportMoveRequested(d.model, d.index, hit, n);
    }
    return;
  }
  if (mdrag_.pending || mdrag_.active) {
    const bool commit = mdrag_.active;
    mdrag_.pending = false;
    endModelDrag(commit);
    return;
  }
  if (banding_) {
    banding_ = false;
    if (band_) band_->hide();
    if (moved_) {
      finishBand(e->modifiers());
    } else if (!(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
      scene_->select(-1);
      emit picked(-1);
    }
  }
}

void Viewport::wheelEvent(QWheelEvent* e) {
  const float f = std::pow(0.9992f, static_cast<float>(e->angleDelta().y()));
  dist_ = std::clamp(dist_ * f, 5.f, 4000.f);  // close enough to see single 0.05 mm layers
  update();
}

void Viewport::selectAllSupports() {
  std::vector<std::pair<int, int>> sel;
  for (int i = 0; i < scene_->count(); ++i) {
    const ModelItem& it = scene_->at(i);
    if (!it.visible || !it.supports) continue;
    for (size_t k = 0; k < it.supports->supports.size(); ++k)
      if (!it.supports->supports[k].brace) sel.push_back({i, static_cast<int>(k)});
  }
  setSupportSelection(sel);
}

// Where the foot of the support dragged with Alt would go: another support under the cursor, else the plate (the end
// of a brace: only a column).
bool Viewport::baseTarget(const QPoint& p, QVector3D& at, bool& onSupport) const {
  int m = -1, k = -1;
  onSupport = pickSupport(p, m, k, {supDrag_.model, supDrag_.index}) && pickHit(p, &at, nullptr, nullptr, true) >= 0;
  if (onSupport) return true;
  const ModelItem& it = scene_->at(supDrag_.model);
  if (it.supports && supDrag_.index < static_cast<int>(it.supports->supports.size()) &&
      it.supports->supports[static_cast<size_t>(supDrag_.index)].brace)
    return false;
  const Ray r = rayAt(p);
  V3 floor;
  if (!planeHit(r.origin, r.dir, V3(0, 0, 0), V3(0, 0, 1), floor)) return false;
  at = floor;
  return true;
}

// The ghost and the highlight under the cursor made again for the modifiers held now (they change what a click does).
void Viewport::refreshHover() {
  const QPoint p = mapFromGlobal(QCursor::pos());
  if (!supportEdit_ || !rect().contains(p)) return;
  ghostModel_ = -1;
  QMouseEvent ev(QEvent::MouseMove, QPointF(p), QPointF(QCursor::pos()), Qt::NoButton, QGuiApplication::mouseButtons(),
                 QGuiApplication::queryKeyboardModifiers());
  mouseMoveEvent(&ev);
}

static bool isModifierKey(int key) {
  return key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift;
}

void Viewport::keyReleaseEvent(QKeyEvent* e) {
  if (isModifierKey(e->key()) && !e->isAutoRepeat()) refreshHover();
  if (supPending_ && e->key() == Qt::Key_Alt && !e->isAutoRepeat()) emit supportPendingCancelled();
  QOpenGLWidget::keyReleaseEvent(e);
}

void Viewport::keyPressEvent(QKeyEvent* e) {
  if (isModifierKey(e->key()) && !e->isAutoRepeat()) refreshHover();
  if (supPending_ && e->key() == Qt::Key_Escape) {
    emit supportPendingCancelled();
    return;
  }
  if (supportEdit_ && e->key() == Qt::Key_Space && !e->isAutoRepeat()) {  // advanced editing of supports on and off
    setAdvanced(!supAdvanced_);
    return;
  }
  if (measure_ && e->key() == Qt::Key_Escape) {
    if (measureHaveA_) {
      measureHaveA_ = false;
      update();
    } else {
      setMeasure(false);
    }
    return;
  }
  if (measure_ && (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !measurements_.empty()) {
    measurements_.pop_back();
    update();
    return;
  }
  if (supportEdit_ && !drag_.active && e->key() == Qt::Key_Escape && (supDrag_.pending || !supSel_.empty())) {
    if (supDrag_.pending) {
      supDrag_ = SupDrag();
      setSupportPreview({});
      emit gizmoInfo(QString());
      setCursor(Qt::ArrowCursor);
    } else {
      clearSupportSelection();
    }
    return;
  }
  if (supportEdit_ && (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !supSel_.empty()) {
    emit supportDeleteRequested();
    return;
  }
  if (e->key() == Qt::Key_Escape && drag_.active) {
    endDrag(false);
    return;
  }
  if (e->key() == Qt::Key_Escape && (mdrag_.pending || mdrag_.active)) {
    mdrag_.pending = false;
    endModelDrag(false);
    return;
  }
  QOpenGLWidget::keyPressEvent(e);
}

void Viewport::leaveEvent(QEvent* e) {
  if (ghostModel_ >= 0) {
    ghostModel_ = -1;
    setSupportPreview({});
  }
  if (hover_ != -1) {
    hover_ = -1;
    update();
  }
  QOpenGLWidget::leaveEvent(e);
}
