#include "ViewCube.h"
#include "Lang.h"
#include "ThemeColors.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kScale = 25.0;  // pixels per half edge

struct V {
  double x, y, z;
};
double dot(const V& a, const V& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(const V& a, const V& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V norm(const V& a) {
  const double l = std::sqrt(dot(a, a));
  return {a.x / l, a.y / l, a.z / l};
}

const char* label(int preset) {
  switch (preset) {
    case 1: return "cube.top";
    case 2: return "cube.front";
    case 3: return "cube.left";
    case 4: return "cube.back";
    case 5: return "cube.right";
    default: return "cube.bottom";
  }
}

}  // namespace

ViewCube::ViewCube(QWidget* parent) : QWidget(parent) {
  setFixedSize(100, 100);
  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);
}

void ViewCube::setCamera(const QVector3D& eyeDir, const QVector3D& up) {
  eye_ = eyeDir;
  up_ = up;
  update();
}

std::vector<ViewCube::Face> ViewCube::visibleFaces() const {
  const V eye = norm(V{eye_.x(), eye_.y(), eye_.z()});  // towards the camera
  const V fwd{-eye.x, -eye.y, -eye.z};
  const V right = norm(cross(fwd, V{up_.x(), up_.y(), up_.z()}));
  const V up = cross(right, fwd);
  const double cx = width() / 2.0, cy = height() / 2.0;
  const double e[3] = {eye.x, eye.y, eye.z};

  std::vector<Face> faces;
  for (int a = 0; a < 3; ++a)
    for (int sgn : {-1, 1}) {
      if (sgn * e[a] <= 0.001) continue;  // back-facing
      Face f;
      // Viewport presets: top/bottom = +Z/-Z, front/back = -Y/+Y, left/right = -X/+X.
      f.preset = a == 2 ? (sgn > 0 ? 1 : 6) : a == 1 ? (sgn < 0 ? 2 : 4) : (sgn < 0 ? 3 : 5);
      f.depth = sgn * e[a];
      {
        // Label plane: up is world +Z on the side faces (+Y on the top, -Y on the bottom), right = up x outward normal.
        double nv[3] = {0, 0, 0};
        nv[a] = sgn;
        const V n{nv[0], nv[1], nv[2]};
        const V w = a == 2 ? V{0, static_cast<double>(sgn), 0} : V{0, 0, 1};
        const V u = cross(w, n);
        auto scr = [&](const V& d) { return QPointF(dot(d, right) * kScale, -dot(d, up) * kScale); };
        const QPointF pu = scr(u), pw = scr(w), pc = scr(n);
        f.text = QTransform(pu.x() / 50, pu.y() / 50, -pw.x() / 50, -pw.y() / 50, cx + pc.x(), cy + pc.y());
      }
      const int b = (a + 1) % 3, c = (a + 2) % 3;
      const double corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
      for (const auto& q : corners) {
        double p3[3];
        p3[a] = sgn;
        p3[b] = q[0];
        p3[c] = q[1];
        const V v{p3[0], p3[1], p3[2]};
        f.poly << QPointF(cx + dot(v, right) * kScale, cy - dot(v, up) * kScale);
      }
      faces.push_back(std::move(f));
    }
  return faces;
}

int ViewCube::faceAt(const QPointF& p) const {
  std::vector<Face> faces = visibleFaces();
  std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.depth > b.depth; });
  for (const Face& f : faces)
    if (f.poly.containsPoint(p, Qt::OddEvenFill)) return f.preset;
  return 0;
}

void ViewCube::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  std::vector<Face> faces = visibleFaces();
  std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.depth < b.depth; });
  QFont f = font();
  f.setPixelSize(26);  // in the face's own 100 x 100 units
  f.setBold(true);
  for (const Face& face : faces) {
    p.setPen(QPen(theme::neutral(QColor("#1d1f22")), 1.2));
    p.setBrush(face.preset == hover_ ? theme::color(theme::Accent) : theme::neutral(QColor("#4b4f55")));
    p.drawPolygon(face.poly);
    // The face area shrinks when it is seen edge-on: only label faces that are large enough.
    double area = 0;
    for (int i = 0; i < face.poly.size(); ++i) {
      const QPointF a = face.poly[i], b = face.poly[(i + 1) % face.poly.size()];
      area += a.x() * b.y() - b.x() * a.y();
    }
    if (std::fabs(area) / 2 < 150) continue;  // nearly edge-on: nothing readable
    QPainterPath path;
    path.addText(0, 0, f, lang::tr(label(face.preset)));
    const QRectF tb = path.boundingRect();
    const double fit = std::min(1.0, 78.0 / std::max(1.0, tb.width()));  // the label stays inside the face
    p.save();
    p.setTransform(face.text, true);
    p.scale(fit, fit);
    p.translate(-tb.center());
    p.setPen(Qt::NoPen);
    p.setBrush(face.preset == hover_ ? theme::onAccent() : theme::neutral(QColor("#f4f6f8")));
    p.drawPath(path);
    p.restore();
  }
}

void ViewCube::mouseMoveEvent(QMouseEvent* e) {
  const int h = faceAt(e->position());
  if (h != hover_) {
    hover_ = h;
    update();
  }
}

void ViewCube::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  const int h = faceAt(e->position());
  if (h) emit faceClicked(h);
}

void ViewCube::leaveEvent(QEvent*) {
  if (hover_ != 0) {
    hover_ = 0;
    update();
  }
}
