#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "inflate.h"
#include "rs/goo_reader.h"
#include "rs/job.h"
#include "rs/md5.h"
#include "rs/mesh_io.h"
#include "rs/raster.h"
#include "rs/slicer.h"
#include "rs/vuf.h"
#include "test_main.h"

using namespace rs;

namespace {

std::string tempPath(const char* name) {
  const char* t = std::getenv("TEMP");
  if (!t) t = std::getenv("TMPDIR");
  return std::string(t ? t : ".") + "/rs_test_" + name;
}

// Small printer so that end-to-end tests stay fast (same geometry ratios as the real one).
PrinterProfile smallPrinter() {
  PrinterProfile p = jupiter2Printer();
  p.xres = 1512;
  p.yres = 623;
  return p;
}

std::vector<uint8_t> hex(const char* s) {
  std::vector<uint8_t> v;
  for (; s[0] && s[1]; s += 2) {
    char b[3] = {s[0], s[1], 0};
    v.push_back(static_cast<uint8_t>(std::strtoul(b, nullptr, 16)));
  }
  return v;
}

}  // namespace

TEST(md5_known_vectors) {
  Md5 a;
  a.update("abc", 3);
  CHECK(a.hexDigest() == "900150983cd24fb0d6963f7d28e17f72");
  Md5 e;
  CHECK(e.hexDigest() == "d41d8cd98f00b204e9800998ecf8427e");
  Md5 c;  // chunked input must equal one-shot input
  std::string s(1000, 'x');
  c.update(s.data(), 7);
  c.update(s.data() + 7, 993);
  Md5 d;
  d.update(s.data(), s.size());
  CHECK(c.hexDigest() == d.hexDigest());
}

TEST(mesh_box_basics) {
  Mesh m = Mesh::makeBox(20, 20, 20);
  CHECK(std::fabs(m.volume() - 8000.0) < 1e-6);
  CHECK(std::fabs(m.surfaceArea() - 2400.0) < 1e-6);
  Box b = m.bounds();
  CHECK(b.mn.z == 0 && b.mx.z == 20 && b.mn.x == -10);
  Placement p;
  p.scale = {-1, 1, 1};  // mirror keeps the volume positive
  CHECK(m.placed(p).volume() > 0);
}

TEST(stl_roundtrip) {
  Mesh m = Mesh::makeBox(5, 6, 7);
  std::string path = tempPath("box.stl"), err;
  CHECK(saveSTL(path, m, err));
  Mesh r;
  CHECK(loadMesh(path, r, err));
  CHECK(r.t.size() == 12 && r.v.size() == 8);
  CHECK(std::fabs(r.volume() - 210.0) < 1e-4);
}

TEST(obj_and_ply_load) {
  std::string err;
  std::string obj = tempPath("q.obj");
  std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 1\nv 1 0 1\nv 1 1 1\nv 0 1 1\n"
                        "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\nf 1 2 6\nf 1 6 5\nf 2 3 7\nf 2 7 6\n"
                        "f 3 4 8\nf 3 8 7\nf 4 1 5\nf 4 5 8\n";
  Mesh m;
  CHECK(loadMesh(obj, m, err));
  CHECK(std::fabs(m.volume() - 1.0) < 1e-9);
  std::string ply = tempPath("q.ply");
  std::ofstream(ply) << "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
                        "element face 4\nproperty list uchar int vertex_indices\nend_header\n"
                        "0 0 0\n1 0 0\n0 1 0\n0 0 1\n3 0 2 1\n3 0 1 3\n3 1 2 3\n3 0 3 2\n";
  Mesh t;
  CHECK(loadMesh(ply, t, err));
  CHECK(t.t.size() == 4);
  CHECK(std::fabs(std::fabs(t.volume()) - 1.0 / 6.0) < 1e-9);
}

TEST(inflate_and_3mf) {
  std::vector<uint8_t> out;
  const auto abc = hex("4b4c4a0600");  // raw deflate of "abc" (fixed Huffman)
  CHECK(inflateRaw(abc.data(), abc.size(), out));
  CHECK(std::string(out.begin(), out.end()) == "abc");

  // Hand-built zip with one stored entry holding a minimal 3MF model (a tetrahedron).
  const std::string xml =
      "<?xml version=\"1.0\"?><model unit=\"millimeter\"><resources><object id=\"1\" type=\"model\"><mesh>"
      "<vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"10\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"10\" z=\"0\"/>"
      "<vertex x=\"0\" y=\"0\" z=\"10\"/></vertices><triangles><triangle v1=\"0\" v2=\"2\" v3=\"1\"/>"
      "<triangle v1=\"0\" v2=\"1\" v3=\"3\"/><triangle v1=\"1\" v2=\"2\" v3=\"3\"/><triangle v1=\"0\" v2=\"3\" v3=\"2\"/>"
      "</triangles></mesh></object></resources><build><item objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 5 5 0\"/>"
      "</build></model>";
  const std::string name = "3D/3dmodel.model";
  std::vector<uint8_t> z;
  auto le16 = [&](uint32_t v) { z.push_back(v & 255); z.push_back((v >> 8) & 255); };
  auto le32 = [&](uint32_t v) { le16(v & 0xFFFF); le16(v >> 16); };
  le32(0x04034b50); le16(20); le16(0); le16(0); le16(0); le16(0); le32(0);
  le32(static_cast<uint32_t>(xml.size())); le32(static_cast<uint32_t>(xml.size()));
  le16(static_cast<uint32_t>(name.size())); le16(0);
  z.insert(z.end(), name.begin(), name.end());
  z.insert(z.end(), xml.begin(), xml.end());
  const uint32_t cdStart = static_cast<uint32_t>(z.size());
  le32(0x02014b50); le16(20); le16(20); le16(0); le16(0); le16(0); le16(0); le32(0);
  le32(static_cast<uint32_t>(xml.size())); le32(static_cast<uint32_t>(xml.size()));
  le16(static_cast<uint32_t>(name.size())); le16(0); le16(0); le16(0); le16(0); le32(0); le32(0);
  z.insert(z.end(), name.begin(), name.end());
  const uint32_t cdSize = static_cast<uint32_t>(z.size()) - cdStart;
  le32(0x06054b50); le16(0); le16(0); le16(1); le16(1); le32(cdSize); le32(cdStart); le16(0);
  std::string path = tempPath("t.3mf"), err;
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size()));
  Mesh m;
  CHECK(loadMesh(path, m, err));
  CHECK(m.t.size() == 4);
  CHECK(std::fabs(std::fabs(m.volume()) - 1000.0 / 6.0) < 1e-6);
  CHECK(std::fabs(m.bounds().mn.x - 5.0) < 1e-9);  // build item transform applied
}

TEST(vuf_matches_native_byte_patterns) {
  // Bytes observed in a file written by the printer vendor's own slicer (binary layer):
  // 20 645 860 black px, then 500 white px, 7 060 black, 500 white ...
  VufEncoder e(3);
  e.put(0, 20645860);
  e.put(7, 500);
  e.put(0, 7060);
  e.put(7, 500);
  e.put(0, 100);
  auto blk = e.finish();
  const auto want = hex("55737eb013a7521f9962b901a7521f");
  CHECK(blk.size() > want.size());
  CHECK(std::memcmp(blk.data(), want.data(), want.size()) == 0);
  CHECK(blk[blk.size() - 2] == 0x0D && blk[blk.size() - 1] == 0x0A);
}

TEST(vuf_roundtrip_all_levels) {
  const uint64_t n = 5000;
  std::vector<uint8_t> src(n);
  uint32_t s = 12345;
  for (uint64_t i = 0; i < n;) {
    s = s * 1664525u + 1013904223u;
    uint8_t lv = static_cast<uint8_t>((s >> 24) & 7);
    uint64_t run = 1 + ((s >> 8) & 31);
    for (uint64_t k = 0; k < run && i < n; ++k) src[i++] = lv;
  }
  VufEncoder e(3);
  for (uint64_t i = 0; i < n;) {
    uint64_t j = i;
    while (j < n && src[j] == src[i]) ++j;
    e.put(src[i], j - i);
    i = j;
  }
  auto blk = e.finish();
  std::vector<uint8_t> back(n);
  std::string err;
  CHECK(vufDecode(blk.data(), blk.size(), 3, back.data(), n, &err));
  CHECK(back == src);
  blk[3] ^= 0x10;  // corrupt: checksum must catch it
  CHECK(!vufDecode(blk.data(), blk.size(), 3, back.data(), n, &err));
  VufEncoder big(3);
  big.put(5, 40000000);  // multi-byte run length
  auto bb = big.finish();
  std::vector<uint8_t> out(40000000);
  CHECK(vufDecode(bb.data(), bb.size(), 3, out.data(), out.size(), &err));
  CHECK(out.front() == 5 && out.back() == 5);
}

TEST(slice_box_contours_and_raster) {
  Mesh box = Mesh::makeBox(20, 20, 2);
  const int n = MeshSlicer::layerCountFor(2.0, 0.05);
  CHECK(n == 40);
  MeshSlicer sl(box, 0.05, n);
  std::vector<Contour> cs;
  SliceStats st;
  sl.slice(10, cs, &st);
  CHECK(cs.size() == 1 && cs[0].size() >= 4 && st.openChains == 0);
  double a = 0;
  for (size_t i = 0; i < cs[0].size(); ++i) {
    const Vec2 &p = cs[0][i], &q = cs[0][(i + 1) % cs[0].size()];
    a += p.x * q.y - q.x * p.y;
  }
  CHECK(std::fabs(std::fabs(a) / 2 - 400.0) < 1e-6);

  RasterSpec spec;
  spec.width = 400;
  spec.height = 300;
  spec.partitions = 2;
  spec.maxLevel = 7;
  spec.pxPerMmX = 10;
  spec.pxPerMmY = 10;
  std::vector<uint8_t> bmp;
  uint64_t area = rasterizeToBitmap(cs, spec, bmp);
  CHECK(area == 200ull * 200ull * 7ull);  // 20 mm * 10 px/mm squared, binary
  CHECK(bmp[150 * 400 + 200] == 7 && bmp[10 * 400 + 10] == 0);

  spec.aa = 4;
  Contour sq = {{-2.5, -2.5}, {2.5, -2.5}, {2.5, 2.5}, {-2.5, 2.5}};  // 5 mm, half-pixel edges at 1 px/mm
  spec.width = 20;
  spec.height = 20;
  spec.pxPerMmX = spec.pxPerMmY = 1;
  spec.partitions = 1;
  uint64_t aaArea = rasterizeToBitmap({sq}, spec, bmp);
  CHECK(std::fabs(static_cast<double>(aaArea) / 7.0 - 25.0) < 1.5);

  // The same shape through the encoder path must produce a stream that decodes to the bitmap.
  std::vector<VufEncoder> enc;
  enc.emplace_back(3);
  rasterizeToEncoders({sq}, spec, enc);
  CHECK(enc[0].pixels() == 400);
  auto blk = enc[0].finish();
  std::vector<uint8_t> dec(400);
  std::string err;
  CHECK(vufDecode(blk.data(), blk.size(), 3, dec.data(), 400, &err));
  CHECK(dec == bmp);
}

TEST(hole_is_preserved) {
  // A 20x20x4 block with a 6x6 through hole: build as outer box plus inverted inner box.
  Mesh outer = Mesh::makeBox(20, 20, 4);
  Mesh inner = Mesh::makeBox(6, 6, 4);
  inner.flipWinding();
  outer.append(inner);
  MeshSlicer sl(outer, 0.05, 80);
  std::vector<Contour> cs;
  sl.slice(10, cs);
  CHECK(cs.size() == 2);
  RasterSpec spec;
  spec.width = 200;
  spec.height = 200;
  spec.partitions = 1;
  spec.pxPerMmX = spec.pxPerMmY = 5;
  std::vector<uint8_t> bmp;
  uint64_t area = rasterizeToBitmap(cs, spec, bmp);
  CHECK(area == (100ull * 100ull - 30ull * 30ull) * 7ull);
  CHECK(bmp[100 * 200 + 100] == 0);  // hole centre
}

TEST(end_to_end_goo) {
  Mesh box = Mesh::makeBox(20, 20, 2);
  SliceJobInput in;
  in.mesh = box;
  in.printer = smallPrinter();
  in.print = defaultPrintProfile();
  in.resin = defaultResin();
  std::string path = tempPath("e2e.goo"), err;
  SliceReport rep;
  CHECK(sliceToGoo(in, path, nullptr, &rep, err));
  CHECK(rep.layerCount == 40);
  CHECK(std::fabs(rep.volumeMm3 - 800.0) < 20.0);

  GooInfo g;
  CHECK(readGooInfo(path, g, err));
  CHECK(g.version == "V5.1" && g.md5Ok);
  CHECK(g.layerCount == 40 && g.partitions == 2 && g.pixelBitWidth == 3);
  CHECK(g.xres == 1512 && g.yres == 623);
  CHECK(g.images.size() == 80 && g.resinCount == 1 && g.resin.size == 142);
  CHECK(std::fabs(g.layerHeight - 0.05) < 1e-6 && std::fabs(g.bottomExposure - 36.0) < 1e-6);

  double z;
  LayerParams lp;
  CHECK(readGooLayerParams(path, g, 0, z, lp, err));
  CHECK(std::fabs(z - 0.05) < 1e-6 && std::fabs(lp.exposure - 36.0) < 1e-6);
  CHECK(readGooLayerParams(path, g, 4, z, lp, err));
  CHECK(std::fabs(lp.exposure - 32.7) < 1e-4);  // first transition layer
  CHECK(readGooLayerParams(path, g, 39, z, lp, err));
  CHECK(std::fabs(lp.exposure - 3.0) < 1e-6 && std::fabs(z - 2.0) < 1e-6);

  std::vector<uint8_t> lv;
  CHECK(readGooLayer(path, g, 20, lv, err));
  int on = 0, minx = 9999, maxx = -1;
  for (int y = 0; y < g.yres; ++y)
    for (int x = 0; x < g.xres; ++x)
      if (lv[static_cast<size_t>(y) * g.xres + x] == 7) {
        ++on;
        minx = std::min(minx, x);
        maxx = std::max(maxx, x);
      }
  CHECK(maxx - minx + 1 == 100);  // 20 mm at 5 px/mm
  CHECK(on >= 100 * 76 && on <= 100 * 78);
}

TEST(native_sample_regression) {
  const std::string path = std::string(RS_SAMPLE_DIR) + "/jup_v5_satelite.goo";
  std::ifstream probe(path, std::ios::binary);
  if (!probe) {
    std::printf("    (skipped: %s not found)\n", path.c_str());
    return;
  }
  probe.close();
  GooInfo g;
  std::string err;
  CHECK(readGooInfo(path, g, err));
  CHECK(g.md5Ok && g.layerCount == 400 && g.partitions == 2 && g.xres == 15120);
  CHECK(g.resin.size == 142);
  for (uint32_t layer : {0u, 123u, 399u}) {
    std::vector<std::vector<uint8_t>> blocks;
    CHECK(readGooLayerBlocks(path, g, layer, blocks, err));
    for (auto& blk : blocks) {
      const uint64_t px = static_cast<uint64_t>(g.xres / g.partitions) * g.yres;
      std::vector<uint8_t> dec(px);
      CHECK(vufDecode(blk.data(), blk.size(), g.pixelBitWidth, dec.data(), px, &err));
      VufEncoder e(g.pixelBitWidth);
      for (uint64_t i = 0; i < px;) {
        uint64_t j = i;
        while (j < px && dec[j] == dec[i]) ++j;
        e.put(dec[i], j - i);
        i = j;
      }
      CHECK(e.finish() == blk);  // byte-identical to the vendor's encoder output
    }
  }
}

int main() {
  int ran = 0;
  for (const TestCase& t : testRegistry()) {
    const int before = testFailures();
    std::printf("[ RUN  ] %s\n", t.name);
    t.fn();
    std::printf("[ %s ] %s\n", testFailures() == before ? " OK " : "FAIL", t.name);
    ++ran;
  }
  std::printf("%d tests, %d failed check(s)\n", ran, testFailures());
  return testFailures() ? 1 : 0;
}
