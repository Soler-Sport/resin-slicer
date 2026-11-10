// Triangle mesh and the small amount of linear algebra the slicer needs.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace rs {

struct Vec2 {
  double x = 0, y = 0;
};

struct Vec3 {
  double x = 0, y = 0, z = 0;
};

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(const Vec3& a) { return std::sqrt(dot(a, a)); }

struct Tri {
  uint32_t a = 0, b = 0, c = 0;
};

struct Box {
  Vec3 mn{1e300, 1e300, 1e300};
  Vec3 mx{-1e300, -1e300, -1e300};
  void add(const Vec3& p);
  void add(const Box& o);
  bool valid() const { return mn.x <= mx.x; }
  Vec3 size() const { return valid() ? mx - mn : Vec3{}; }
  Vec3 center() const { return valid() ? (mn + mx) * 0.5 : Vec3{}; }
};

// Row-major 3x3 matrix.
struct Mat3 {
  double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  Vec3 apply(const Vec3& p) const;
  Mat3 operator*(const Mat3& o) const;
  static Mat3 rotationX(double deg);
  static Mat3 rotationY(double deg);
  static Mat3 rotationZ(double deg);
  // Rotates about X, then Y, then Z (angles in degrees).
  static Mat3 rotationXYZ(double rxDeg, double ryDeg, double rzDeg);
  double determinant() const;
};

// Position, rotation (degrees) and scale of a model on the build platform.
// p' = R * (S * p) + position
struct Placement {
  Vec3 position;
  Vec3 rotationDeg;
  Vec3 scale{1, 1, 1};
};

// Where a point of a mesh goes under a placement (p' = R * (S * p) + position, as Mesh::placed does), and back.
Vec3 placePoint(const Placement& p, const Vec3& local);
Vec3 unplacePoint(const Placement& p, const Vec3& world);

struct Mesh {
  std::vector<Vec3> v;
  std::vector<Tri> t;

  bool empty() const { return t.empty(); }
  Box bounds() const;
  // Signed volume in mm^3 (positive for outward-facing windings).
  double volume() const;
  double surfaceArea() const;

  void translate(const Vec3& d);
  void transform(const Mat3& m);
  void flipWinding();
  void append(const Mesh& other);
  Mesh placed(const Placement& p) const;

  // Builds an indexed mesh from a triangle soup (3 vertices per triangle),
  // merging vertices closer than `weld` and dropping degenerate triangles.
  static Mesh fromSoup(const std::vector<Vec3>& soup, double weld = 1e-5);
  // Axis-aligned box centred on the origin in XY, spanning z in [0, sz].
  static Mesh makeBox(double sx, double sy, double sz);
};

}  // namespace rs
