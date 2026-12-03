#include "rs/preview.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "rs/parallel.h"

namespace rs {

void renderPreviewRGB(const Mesh& mesh, int width, int height, std::vector<uint8_t>& rgb) {
  const int size = std::min(width, height);  // the model is fitted into the shorter side
  // black, as CHITUBOX draws it: a gradient breaks into coloured bands in the files' 15/16-bit colour
  rgb.assign(static_cast<size_t>(width) * height * 3, 0);
  if (mesh.empty()) return;

  const double yaw = 35.0 * 3.14159265358979 / 180.0, el = 38.0 * 3.14159265358979 / 180.0;
  const Mat3 rz = Mat3::rotationZ(yaw * 180.0 / 3.14159265358979);
  // camera basis (after yaw): right = +x, forward = (0, cos el, -sin el), up = (0, sin el, cos el)
  const Vec3 fwd{0, std::cos(el), -std::sin(el)}, up{0, std::sin(el), std::cos(el)};

  std::vector<Vec3> p(mesh.v.size());  // x,y = screen, z = depth
  parallelFor(mesh.v.size(), 50000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) {
      const Vec3 w = rz.apply(mesh.v[i]);
      p[i] = {w.x, dot(w, up), dot(w, fwd)};
    }
  });
  double minx = 1e300, maxx = -1e300, miny = 1e300, maxy = -1e300;
  for (size_t i = 0; i < mesh.v.size(); ++i) {
    minx = std::min(minx, p[i].x);
    maxx = std::max(maxx, p[i].x);
    miny = std::min(miny, p[i].y);
    maxy = std::max(maxy, p[i].y);
  }
  const double span = std::max({maxx - minx, maxy - miny, 1e-9});
  const double scale = 0.86 * size / span;
  const double cx = (minx + maxx) * 0.5, cy = (miny + maxy) * 0.5;
  auto sx = [&](double x) { return width * 0.5 + (x - cx) * scale; };
  auto sy = [&](double y) { return height * 0.5 - (y - cy) * scale; };

  std::vector<float> zbuf(static_cast<size_t>(width) * height, std::numeric_limits<float>::max());
  const Vec3 light = [] {
    Vec3 l{-0.45, -0.55, 0.70};
    return l * (1.0 / length(l));
  }();

  // The bands of rows a triangle covers, found on all cores; each band keeps the list of its triangles in their
  // order and is drawn by one thread, so the picture is the same whatever the number of threads, and a plate of
  // tens of millions of triangles is drawn whole (every triangle once per band it reaches, not once per band).
  constexpr int kBand = 4;
  const int bands = (height + kBand - 1) / kBand;
  std::vector<std::pair<int, int>> triBands(mesh.t.size());  // first and last band, first > last when off the picture
  parallelFor(mesh.t.size(), 50000, [&](size_t lo, size_t hi) {
    for (size_t i = lo; i < hi; ++i) {
      const double ya = sy(p[mesh.t[i].a].y), yb = sy(p[mesh.t[i].b].y), yc = sy(p[mesh.t[i].c].y);
      const double y0 = std::max(0.0, std::floor(std::min({ya, yb, yc}))), y1 = std::min(height - 1.0, std::ceil(std::max({ya, yb, yc})));
      triBands[i] = y0 > y1 ? std::pair<int, int>{1, 0} : std::pair<int, int>{static_cast<int>(y0) / kBand, static_cast<int>(y1) / kBand};
    }
  });
  std::vector<uint32_t> start(static_cast<size_t>(bands) + 1, 0);
  for (const auto& s : triBands)
    for (int b = s.first; b <= s.second; ++b) ++start[static_cast<size_t>(b) + 1];
  for (int b = 0; b < bands; ++b) start[static_cast<size_t>(b) + 1] += start[static_cast<size_t>(b)];
  std::vector<uint32_t> list(start.back()), fill(start.begin(), start.end() - 1);
  for (size_t i = 0; i < triBands.size(); ++i)
    for (int b = triBands[i].first; b <= triBands[i].second; ++b) list[fill[static_cast<size_t>(b)]++] = static_cast<uint32_t>(i);
  parallelFor(static_cast<size_t>(bands), 1, [&](size_t lo, size_t hi) {
  for (size_t band = lo; band < hi; ++band) {
  const int band0 = static_cast<int>(band) * kBand, band1 = std::min(height, band0 + kBand);
  for (uint32_t li = start[band]; li < start[band + 1]; ++li) {
    const Tri& t = mesh.t[list[li]];
    const Vec3 a = rz.apply(mesh.v[t.a]), b = rz.apply(mesh.v[t.b]), c = rz.apply(mesh.v[t.c]);
    Vec3 n = cross(b - a, c - a);
    const double nl = length(n);
    if (nl < 1e-12) continue;
    n = n * (1.0 / nl);
    if (dot(n, fwd) > 0) n = n * -1.0;  // face the camera
    const double lam = std::max(0.0, dot(n, light));
    const double k = 0.22 + 0.78 * lam;
    // the grey of CHITUBOX's pictures, a touch of green-blue
    const uint8_t col[3] = {static_cast<uint8_t>(std::min(255.0, 170 * k + 18)),
                            static_cast<uint8_t>(std::min(255.0, 184 * k + 18)),
                            static_cast<uint8_t>(std::min(255.0, 184 * k + 18))};

    const Vec3 &pa = p[t.a], &pb = p[t.b], &pc = p[t.c];
    const double ax = sx(pa.x), ay = sy(pa.y), bx = sx(pb.x), by = sy(pb.y), cx2 = sx(pc.x), cy2 = sy(pc.y);
    const double area = (bx - ax) * (cy2 - ay) - (by - ay) * (cx2 - ax);
    if (std::fabs(area) < 1e-12) continue;
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx2}))));
    const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx2}))));
    const int y0 = std::max(band0, static_cast<int>(std::floor(std::min({ay, by, cy2}))));
    const int y1 = std::min(band1 - 1, static_cast<int>(std::ceil(std::max({ay, by, cy2}))));
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        const double px = x + 0.5, py = y + 0.5;
        const double w0 = ((bx - px) * (cy2 - py) - (by - py) * (cx2 - px)) / area;
        const double w1 = ((cx2 - px) * (ay - py) - (cy2 - py) * (ax - px)) / area;
        const double w2 = 1.0 - w0 - w1;
        if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
        const float d = static_cast<float>(w0 * pa.z + w1 * pb.z + w2 * pc.z);
        float& zb = zbuf[static_cast<size_t>(y) * width + x];
        if (d < zb) {
          zb = d;
          uint8_t* o = &rgb[(static_cast<size_t>(y) * width + x) * 3];
          o[0] = col[0];
          o[1] = col[1];
          o[2] = col[2];
        }
      }
  }
  }
  });
}

std::vector<uint8_t> renderPreview565(const Mesh& mesh, int size) {
  std::vector<uint8_t> rgb;
  renderPreviewRGB(mesh, size, rgb);
  std::vector<uint8_t> out(static_cast<size_t>(size) * size * 2);
  for (size_t i = 0; i < static_cast<size_t>(size) * size; ++i) {
    const uint16_t v = static_cast<uint16_t>(((rgb[i * 3] >> 3) << 11) | ((rgb[i * 3 + 1] >> 2) << 5) | (rgb[i * 3 + 2] >> 3));
    out[i * 2] = static_cast<uint8_t>(v & 0xFF);
    out[i * 2 + 1] = static_cast<uint8_t>(v >> 8);
  }
  return out;
}

}  // namespace rs
