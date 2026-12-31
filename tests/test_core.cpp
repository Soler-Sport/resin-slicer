#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>

#include "fs_path.h"
#include "inflate.h"
#include "rs/goo_reader.h"
#include "rs/goo_writer.h"
#include "rs/catalog.h"
#include "rs/crypto.h"
#include "rs/ctb.h"
#include "rs/islands.h"
#include "rs/job.h"
#include "rs/md5.h"
#include "rs/mesh_io.h"
#include "rs/meshtools.h"
#include "rs/parallel.h"
#include "rs/preview.h"
#include "rs/primitives.h"
#include "rs/raster.h"
#include "rs/slicer.h"
#include "rs/supports.h"
#include "rs/chitubox_machines.h"
#include "rs/calibration.h"
#include "rs/chitubox_project.h"
#include "rs/lychee_project.h"
#include "rs/boolean.h"
#include "rs/meshcut.h"
#include "rs/orient.h"
#include "rs/vuf.h"
#include "test_main.h"

#ifdef RS_WITH_OCCT
#include <BRepPrimAPI_MakeBox.hxx>
#include <STEPControl_Writer.hxx>
#endif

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

// The printer list is data, not code: the tests read the shipped files from the source tree.
Catalog shippedCatalog() {
  Catalog c;
  std::string err;
  if (!c.loadDirectory(std::string(RS_DATA_DIR) + "/printers", err)) std::printf("    catalog: %s\n", err.c_str());
  return c;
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

// Every directed edge of a closed, consistently oriented mesh appears exactly once and so does its reverse.
static bool closedAndOriented(const Mesh& m) {
  std::map<std::pair<uint32_t, uint32_t>, int> e;
  for (const Tri& t : m.t)
    for (auto ab : {std::make_pair(t.a, t.b), std::make_pair(t.b, t.c), std::make_pair(t.c, t.a)}) ++e[ab];
  for (const auto& kv : e)
    if (kv.second != 1 || e.count({kv.first.second, kv.first.first}) != 1) return false;
  return true;
}

// A point of a mesh under a placement, and back: the same as Mesh::placed does to every vertex.
TEST(points_go_through_a_placement_and_back) {
  Placement pl;
  pl.rotationDeg = {10, 20, 30};
  pl.scale = {1.5, 2, 0.5};
  pl.position = {1, 2, 3};
  const Mesh box = Mesh::makeBox(10, 20, 30);
  const Mesh placed = box.placed(pl);
  for (size_t i = 0; i < box.v.size(); ++i) {
    const Vec3 w = placePoint(pl, box.v[i]), back = unplacePoint(pl, w);
    CHECK(length(w - placed.v[i]) < 1e-9);
    CHECK(length(back - box.v[i]) < 1e-9);
  }
  pl.rotationDeg = {-90, 0, 180};
  const Vec3 p{1, -2, 3};
  CHECK(length(unplacePoint(pl, placePoint(pl, p)) - p) < 1e-9);
}

TEST(primitives_are_closed_with_the_right_volume) {
  const double pi = 3.14159265358979323846;
  struct Case {
    PrimitiveKind kind;
    double sx, sy, sz, volume, tol;
  };
  const double R = 20, r = 5;  // torus: outer diameter 50 = 2 * (R + r), tube diameter 10
  const Case cases[] = {
      {PrimitiveKind::Cube, 20, 30, 40, 20.0 * 30 * 40, 1e-9},
      {PrimitiveKind::Cylinder, 20, 20, 30, pi * 100 * 30, 0.001},
      {PrimitiveKind::Cone, 20, 20, 30, pi * 100 * 30 / 3, 0.001},
      {PrimitiveKind::Pyramid, 20, 30, 40, 20.0 * 30 * 40 / 3, 1e-9},
      {PrimitiveKind::Sphere, 20, 20, 20, 4.0 / 3 * pi * 1000, 0.004},
      {PrimitiveKind::Torus, 2 * (R + r), 2 * (R + r), 2 * r, 2 * pi * pi * R * r * r, 0.004},
  };
  for (const Case& c : cases) {
    const Mesh m = makePrimitive(c.kind, c.sx, c.sy, c.sz);
    CHECK(closedAndOriented(m));
    CHECK(std::fabs(m.volume() - c.volume) <= c.volume * c.tol + 1e-9);
    const Box b = m.bounds();
    CHECK(std::fabs(b.mn.z) < 1e-9 && std::fabs(b.size().x - c.sx) < 1e-6 && std::fabs(b.size().z - c.sz) < 1e-6);
    CHECK(std::fabs(b.center().x) < 1e-6 && std::fabs(b.center().y) < 1e-6);
  }
  // sizes are clamped instead of producing degenerate meshes
  CHECK(makePrimitive(PrimitiveKind::Sphere, 0, -5, 0).volume() > 0);
}

// Flat outlines extruded: holes, parts inside holes, concave shapes, either direction of the outlines.
TEST(outlines_are_extruded_with_their_holes) {
  auto rect = [](double x0, double y0, double x1, double y1, bool ccw = true) {
    Outline r{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    if (!ccw) std::reverse(r.begin(), r.end());
    return r;
  };
  auto closed = [](const Mesh& m) {  // every edge used once each way
    std::map<std::pair<uint32_t, uint32_t>, int> use;
    for (const Tri& t : m.t)
      for (auto e : {std::make_pair(t.a, t.b), std::make_pair(t.b, t.c), std::make_pair(t.c, t.a)}) ++use[e];
    for (const auto& kv : use)
      if (kv.second != 1 || use.count({kv.first.second, kv.first.first}) != 1) return false;
    return true;
  };
  // a plate with a hole: (100 - 16) * 3
  Mesh m = extrudeOutlines({rect(0, 0, 10, 10), rect(3, 3, 7, 7)}, 3);
  CHECK(std::fabs(m.volume() - 252) < 1e-9 && closed(m));
  CHECK(std::fabs(m.bounds().mn.z) < 1e-12 && std::fabs(m.bounds().center().x) < 1e-12 && std::fabs(m.bounds().mx.z - 3) < 1e-12);
  // the same given the other way round, and the hole first
  m = extrudeOutlines({rect(3, 3, 7, 7, false), rect(0, 0, 10, 10, false)}, 3);
  CHECK(std::fabs(m.volume() - 252) < 1e-9 && closed(m));
  // a frame with a part inside its hole, and a second hole in the part (even-odd)
  m = extrudeOutlines({rect(0, 0, 10, 10), rect(1, 1, 9, 9), rect(2, 2, 8, 8), rect(4, 4, 6, 6)}, 2);
  CHECK(std::fabs(m.volume() - ((100 - 64) + (36 - 4)) * 2) < 1e-9 && closed(m));
  // three holes in one plate
  m = extrudeOutlines({rect(0, 0, 30, 10), rect(2, 2, 8, 8), rect(12, 2, 18, 8), rect(22, 2, 28, 8)}, 1);
  CHECK(std::fabs(m.volume() - (300 - 108)) < 1e-9 && closed(m));
  // a U (concave): area 6 * 5 - 2 * 3 = 24
  Outline u{{0, 0}, {6, 0}, {6, 5}, {4, 5}, {4, 2}, {2, 2}, {2, 5}, {0, 5}};
  m = extrudeOutlines({u}, 2);
  CHECK(std::fabs(m.volume() - 48) < 1e-9 && closed(m));
  // two separate parts
  m = extrudeOutlines({rect(0, 0, 2, 2), rect(5, 0, 8, 3)}, 1);
  CHECK(std::fabs(m.volume() - 13) < 1e-9 && closed(m));
  // a round letter: a ring of 64-gons
  Outline outer, inner;
  for (int i = 0; i < 64; ++i) {
    const double ang = 2 * 3.14159265358979323846 * i / 64;
    outer.push_back({5 * std::cos(ang), 5 * std::sin(ang)});
    inner.push_back({3 * std::cos(ang), 3 * std::sin(ang)});
  }
  m = extrudeOutlines({outer, inner}, 1);
  CHECK(std::fabs(m.volume() - 0.5 * 64 * std::sin(2 * 3.14159265358979323846 / 64) * 16) < 1e-9 && closed(m));
  // nothing to extrude
  CHECK(extrudeOutlines({}, 1).empty() && extrudeOutlines({rect(0, 0, 1, 1)}, 0).empty());
  CHECK(extrudeOutlines({Outline{{0, 0}, {1, 1}}, Outline{{0, 0}, {1, 1}, {2, 2}}}, 1).empty());  // no area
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

// Paths are UTF-8: a Cyrillic file name reaches the disk as itself, not as mojibake of the ANSI code page.
TEST(utf8_file_names) {
  const std::string path = tempPath("\xD0\x9F\xD0\xBB\xD0\xB8\xD1\x82\xD0\xB0.stl");  // "Плита.stl"
  std::string err;
  CHECK(saveSTL(path, Mesh::makeBox(5, 6, 7), err));
  CHECK(std::filesystem::exists(fsPath(path)));
  Mesh r;
  CHECK(loadMesh(path, r, err) && r.t.size() == 12);
  std::filesystem::remove(fsPath(path));
}

// A STEP file in inches comes in at its size in millimetres; a build without OpenCASCADE refuses .step plainly.
TEST(step_load_in_millimetres) {
  const std::string path = tempPath("box.step");
  std::string err;
  Mesh m;
#ifdef RS_WITH_OCCT
  STEPControl_Writer w;
  DESTEP_Parameters params;
  params.WriteUnit = UnitsMethods_LengthUnit_Inch;
  CHECK(w.Transfer(BRepPrimAPI_MakeBox(10, 20, 30).Shape(), STEPControl_AsIs, params) == IFSelect_RetDone);
  CHECK(w.Write(path.c_str()) == IFSelect_RetDone);
  CHECK(loadMesh(path, m, err));
  const Vec3 s = m.bounds().size();
  CHECK(std::fabs(s.x - 10) < 1e-4 && std::fabs(s.y - 20) < 1e-4 && std::fabs(s.z - 30) < 1e-4);
  CHECK(std::fabs(m.volume() - 6000) < 1e-3);  // closed and facing outwards
  CHECK(!loadMesh(tempPath("missing.stp"), m, err));
#else
  std::ofstream(path) << "ISO-10303-21;\n";
  CHECK(!loadMesh(path, m, err) && err.find("unsupported") != std::string::npos);
#endif
  std::remove(path.c_str());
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

// Bambu Studio / Orca: the mesh in a part of its own, the main part pointing at it with p:path (and a scale)
TEST(threemf_with_objects_in_their_own_parts) {
  const std::string object =
      "<model unit=\"millimeter\"><resources><object id=\"1\"><mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/>"
      "<vertex x=\"10\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"10\" z=\"0\"/><vertex x=\"0\" y=\"0\" z=\"10\"/></vertices>"
      "<triangles><triangle v1=\"0\" v2=\"2\" v3=\"1\"/><triangle v1=\"0\" v2=\"1\" v3=\"3\"/>"
      "<triangle v1=\"1\" v2=\"2\" v3=\"3\"/><triangle v1=\"0\" v2=\"3\" v3=\"2\"/></triangles></mesh></object></resources></model>";
  const std::string main =
      "<model unit=\"millimeter\" xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\">"
      "<resources><object id=\"2\"><components><component p:path=\"/3D/Objects/object_1.model\" objectid=\"1\" "
      "transform=\"2 0 0 0 2 0 0 0 2 0 0 0\"/></components></object></resources>"
      "<build><item objectid=\"2\" transform=\"1 0 0 0 1 0 0 0 1 100 0 0\"/></build></model>";
  // stored zip, the object's part first (the main part is not the first .model in the archive)
  const std::vector<std::pair<std::string, std::string>> parts = {{"3D/Objects/object_1.model", object}, {"3D/3dmodel.model", main}};
  std::vector<uint8_t> z, cd;
  auto le16 = [](std::vector<uint8_t>& b, uint32_t v) { b.push_back(v & 255); b.push_back((v >> 8) & 255); };
  auto le32 = [&](std::vector<uint8_t>& b, uint32_t v) { le16(b, v & 0xFFFF); le16(b, v >> 16); };
  for (const auto& [name, xml] : parts) {
    const uint32_t at = static_cast<uint32_t>(z.size()), n = static_cast<uint32_t>(xml.size());
    le32(z, 0x04034b50); le16(z, 20); le16(z, 0); le16(z, 0); le16(z, 0); le16(z, 0); le32(z, 0); le32(z, n); le32(z, n);
    le16(z, static_cast<uint32_t>(name.size())); le16(z, 0);
    z.insert(z.end(), name.begin(), name.end());
    z.insert(z.end(), xml.begin(), xml.end());
    le32(cd, 0x02014b50); le16(cd, 20); le16(cd, 20); le16(cd, 0); le16(cd, 0); le16(cd, 0); le16(cd, 0); le32(cd, 0);
    le32(cd, n); le32(cd, n); le16(cd, static_cast<uint32_t>(name.size())); le16(cd, 0); le16(cd, 0); le16(cd, 0);
    le16(cd, 0); le32(cd, 0); le32(cd, at);
    cd.insert(cd.end(), name.begin(), name.end());
  }
  const uint32_t cdStart = static_cast<uint32_t>(z.size());
  z.insert(z.end(), cd.begin(), cd.end());
  le32(z, 0x06054b50); le16(z, 0); le16(z, 0); le16(z, 2); le16(z, 2); le32(z, static_cast<uint32_t>(cd.size()));
  le32(z, cdStart); le16(z, 0);
  const std::string path = tempPath("parts.3mf");
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size()));
  Mesh m;
  std::string err;
  CHECK(loadMesh(path, m, err));
  CHECK(m.t.size() == 4);                                                 // the object once, from its own part
  CHECK(std::fabs(std::fabs(m.volume()) - 8 * 1000.0 / 6.0) < 1e-6);      // scaled twice by the component
  CHECK(std::fabs(m.bounds().mn.x - 100) < 1e-9 && std::fabs(m.bounds().mx.x - 120) < 1e-9);  // placed by the item
}

// Files made to exhaust memory or time are refused quickly.
TEST(hostile_model_files_are_refused) {
  std::string err;
  std::vector<uint8_t> out;
  const auto abc = hex("4b4c4a0600");
  CHECK(!inflateRaw(abc.data(), abc.size(), out, 2));  // more than the archive declares
  const auto stored = hex("010a00f5ff30313233343536373839");  // one stored block of 10 bytes
  CHECK(inflateRaw(stored.data(), stored.size(), out, 10) && out.size() == 10);
  CHECK(!inflateRaw(stored.data(), stored.size(), out, 5));

  // 3MF whose objects use each other ten times over, eight levels deep: 10^8 copies of a tetrahedron
  std::string xml = "<model><resources><object id=\"1\"><mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/>"
                    "<vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"1\" z=\"0\"/><vertex x=\"0\" y=\"0\" z=\"1\"/>"
                    "</vertices><triangles><triangle v1=\"0\" v2=\"2\" v3=\"1\"/><triangle v1=\"0\" v2=\"1\" v3=\"3\"/>"
                    "<triangle v1=\"1\" v2=\"2\" v3=\"3\"/><triangle v1=\"0\" v2=\"3\" v3=\"2\"/></triangles></mesh></object>";
  for (int id = 2; id <= 9; ++id) {
    xml += "<object id=\"" + std::to_string(id) + "\"><components>";
    for (int k = 0; k < 10; ++k) xml += "<component objectid=\"" + std::to_string(id - 1) + "\"/>";
    xml += "</components></object>";
  }
  xml += "</resources><build><item objectid=\"9\"/></build></model>";
  std::vector<uint8_t> z;
  auto le16 = [&](uint32_t v) { z.push_back(v & 255); z.push_back((v >> 8) & 255); };
  auto le32 = [&](uint32_t v) { le16(v & 0xFFFF); le16(v >> 16); };
  const std::string name = "3D/3dmodel.model";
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
  const std::string bomb = tempPath("bomb.3mf");
  std::ofstream(bomb, std::ios::binary).write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size()));
  Mesh m;
  CHECK(!loadMesh(bomb, m, err) && err.find("too many") != std::string::npos);

  // PLY with absurd counts and types
  const std::string ply = tempPath("bad.ply");
  std::ofstream(ply) << "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                        "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
                        "0 0 0\n1 0 0\n0 1 0\n4000000000 0 1 2\n";
  CHECK(!loadMesh(ply, m, err));
  std::ofstream(ply) << "ply\nformat ascii 1.0\nelement vertex 1000000000000\nproperty float x\nend_header\n1\n";
  CHECK(!loadMesh(ply, m, err));
  std::ofstream(ply) << "ply\nformat binary_little_endian 1.0\nelement vertex 1000000000\nproperty blob x\nend_header\n";
  CHECK(!loadMesh(ply, m, err) && err.find("type") != std::string::npos);
  {
    std::ofstream b(ply, std::ios::binary);
    b << "ply\nformat binary_little_endian 1.0\nelement face 1\nproperty list uint int vertex_indices\nend_header\n";
    const uint32_t huge = 0xFFFFFFF0u;
    b.write(reinterpret_cast<const char*>(&huge), 4);
  }
  CHECK(!loadMesh(ply, m, err));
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

TEST(slice_vertex_on_the_plane) {
  // a cube whose side -x has a vertex in its middle, exactly on the plane of layer 0 (z 0.5): the triangle under it
  // crosses the plane in a point, and the contour must still close (it was dropped, and the layer came out empty)
  Mesh m = Mesh::makeBox(1, 1, 1);
  m.v.push_back({-0.5, 0, 0.5});
  m.t.resize(10);
  for (const Tri& t : {Tri{3, 0, 8}, Tri{0, 4, 8}, Tri{4, 7, 8}, Tri{7, 3, 8}}) m.t.push_back(t);
  MeshSlicer sl(m, 1.0, 1);
  std::vector<Contour> cs;
  SliceStats st;
  sl.slice(0, cs, &st);
  CHECK(cs.size() == 1 && st.openChains == 0);
  double a = 0;
  for (size_t i = 0; !cs.empty() && i < cs[0].size(); ++i) {
    const Vec2 &p = cs[0][i], &q = cs[0][(i + 1) % cs[0].size()];
    a += p.x * q.y - q.x * p.y;
  }
  CHECK(std::fabs(a / 2 - 1.0) < 1e-9);  // counter-clockwise: the solid on the left, as before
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
  // Exact coverage: the 5 mm square at 1 px/mm covers the middle 4x4 fully and the rim at half.
  spec.maxLevel = 127;
  rasterizeToBitmap({sq}, spec, bmp);
  CHECK(bmp[10 * 20 + 10] == 127);          // interior
  CHECK(bmp[7 * 20 + 10] == 64);            // top rim: half covered, 63.5 rounds up
  CHECK(bmp[7 * 20 + 7] == 32);             // corner: a quarter, 31.75 rounds up
  CHECK(bmp[5 * 20 + 10] == 0);             // outside
  // Four gray levels: coverage rounds to 0, 1/3, 2/3 or full of the 127 the format has.
  spec.grayLevels = 4;
  rasterizeToBitmap({sq}, spec, bmp);
  CHECK(bmp[10 * 20 + 10] == 127);
  CHECK(bmp[7 * 20 + 10] == 85);            // half -> 2/3
  CHECK(bmp[7 * 20 + 7] == 42);             // quarter -> 1/3
  CHECK(bmp[5 * 20 + 10] == 0);
  spec.grayLevels = 16;                     // finer than a 3-bit format can hold: its own 8 levels stay
  spec.maxLevel = 7;
  rasterizeToBitmap({sq}, spec, bmp);
  CHECK(bmp[7 * 20 + 10] == 4);
  spec.grayLevels = 0;
  spec.maxLevel = 7;
  rasterizeToBitmap({sq}, spec, bmp);       // back to the 3-bit image the encoder test compares against

  // The same shape through the encoder path must produce a stream that decodes to the bitmap.
  VufEncoder venc(3);
  const std::vector<RunEncoder*> enc = {&venc};
  rasterizeToEncoders({sq}, spec, enc);
  CHECK(venc.pixels() == 400);
  auto blk = venc.finish();
  std::vector<uint8_t> dec(400);
  std::string err;
  CHECK(vufDecode(blk.data(), blk.size(), 3, dec.data(), 400, &err));
  CHECK(dec == bmp);
}

// Moving the edge of a layer: grow and shrink, holes the other way, the same for either direction of the outlines.
TEST(contours_are_offset_by_the_compensation) {
  auto area = [](const std::vector<Contour>& cs) {  // what a non-zero fill covers here: outer minus holes
    double sum = 0;
    for (const Contour& c : cs) {
      double a = 0;
      for (size_t i = 0; i < c.size(); ++i) a += c[i].x * c[(i + 1) % c.size()].y - c[(i + 1) % c.size()].x * c[i].y;
      sum += a / 2;
    }
    return sum;
  };
  auto rect = [](double x0, double y0, double x1, double y1, bool ccw) {
    Contour c{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    if (!ccw) std::reverse(c.begin(), c.end());
    return c;
  };
  for (bool ccw : {true, false}) {  // outer boundaries counter-clockwise or the other way round: the same result
    std::vector<Contour> plate{rect(0, 0, 10, 10, ccw), rect(3, 3, 7, 7, !ccw)};  // 100 - 16
    const double sign = ccw ? 1 : -1;
    CHECK(std::fabs(sign * area(plate) - 84) < 1e-9);
    std::vector<Contour> grown = plate;
    offsetContours(grown, 0.5);  // 11 x 11 with a 3 x 3 hole
    CHECK(grown.size() == 2 && std::fabs(sign * area(grown) - (121 - 9)) < 1e-9);
    std::vector<Contour> shrunk = plate;
    offsetContours(shrunk, -0.5);  // 9 x 9 with a 5 x 5 hole
    CHECK(shrunk.size() == 2 && std::fabs(sign * area(shrunk) - (81 - 25)) < 1e-9);
    std::vector<Contour> same = plate;
    offsetContours(same, 0);
    CHECK(same.size() == 2 && area(same) == area(plate));  // a zero offset leaves the layer alone
    // a hole closes up when it is grown over, and the plate goes (hole and all) when it is shrunk past half its width
    std::vector<Contour> closed = plate;
    offsetContours(closed, 2.5);
    CHECK(closed.size() == 1 && std::fabs(sign * area(closed) - 15 * 15) < 1e-9);
    std::vector<Contour> gone = plate;
    offsetContours(gone, -5.5);
    CHECK(gone.empty());
  }
  // a concave L (area 27): arms 3 wide, shrunk by 0.5 they are 2 wide (area 16), grown by 0.5 they are 4 wide (40)
  Contour l{{0, 0}, {6, 0}, {6, 3}, {3, 3}, {3, 6}, {0, 6}};
  std::vector<Contour> shape{l};
  offsetContours(shape, -0.5);
  CHECK(shape.size() == 1 && std::fabs(area(shape) - 16) < 1e-9);
  shape = {l};
  offsetContours(shape, 0.5);
  CHECK(shape.size() == 1 && std::fabs(area(shape) - 40) < 1e-9);
  // a thin strip, 1 mm wide, vanishes when shrunk by 0.6 and stays when shrunk by 0.4
  std::vector<Contour> strip{rect(0, 0, 20, 1, true)};
  offsetContours(strip, -0.4);
  CHECK(strip.size() == 1 && std::fabs(area(strip) - 19.2 * 0.2) < 1e-9);
  strip = {rect(0, 0, 20, 1, true)};
  offsetContours(strip, -0.6);
  CHECK(strip.empty());
  // a sharp spike does not run away: every point stays within a few offsets of the original
  Contour spike{{0, 0}, {10, 0}, {5, 0.01}, {10, 5}, {0, 5}};
  std::vector<Contour> sp{spike};
  offsetContours(sp, 0.2);
  for (const Contour& c : sp)
    for (const Vec2& v : c) CHECK(std::isfinite(v.x) && std::isfinite(v.y) && v.x > -1 && v.x < 11 && v.y > -1 && v.y < 6);
  // on a sliced box: 10 x 10 shrunk by 0.25 is 9.5 x 9.5, wherever the layer is
  const Mesh box = Mesh::makeBox(10, 10, 2);
  MeshSlicer slicer(box, 0.05, MeshSlicer::layerCountFor(2, 0.05));
  std::vector<Contour> cs;
  slicer.slice(3, cs);
  CHECK(std::fabs(std::fabs(area(cs)) - 100) < 1e-6);
  offsetContours(cs, -0.25);
  CHECK(std::fabs(std::fabs(area(cs)) - 90.25) < 1e-6);

  // the offset of a layer: the compensation for all, less the shrink of the bottom layers, fading out after them
  PrintProfile pr;
  pr.bottomLayers = 3;
  pr.contourOffset = 0.04;
  pr.footShrink = 0.2;
  pr.footFade = 4;
  CHECK(std::fabs(layerOffset(pr, 0) - (0.04 - 0.2)) < 1e-12 && std::fabs(layerOffset(pr, 2) - (0.04 - 0.2)) < 1e-12);
  CHECK(std::fabs(layerOffset(pr, 3) - (0.04 - 0.2 * 0.8)) < 1e-12 && std::fabs(layerOffset(pr, 6) - (0.04 - 0.2 * 0.2)) < 1e-12);
  CHECK(std::fabs(layerOffset(pr, 7) - 0.04) < 1e-12 && std::fabs(layerOffset(pr, 500) - 0.04) < 1e-12);
  pr.footFade = 0;
  CHECK(std::fabs(layerOffset(pr, 3) - 0.04) < 1e-12);
  pr.footShrink = 0;
  CHECK(std::fabs(layerOffset(pr, 0) - 0.04) < 1e-12);
}

// The compensation reaches the file: a 20 x 20 box sliced with the edge pulled in has less area in the layers asked for.
TEST(compensation_changes_the_layers_it_is_asked_for) {
  auto cured = [](const PrintProfile& print, std::vector<double>& perLayer) {
    SliceJobInput in;
    in.mesh = Mesh::makeBox(20, 20, 1);
    in.printer = smallPrinter();
    in.print = print;
    in.print.antiAlias = 4;
    in.resin = defaultResin();
    const std::string path = tempPath("offset.goo");
    std::string err;
    SliceReport rep;
    CHECK(sliceToGoo(in, path, nullptr, &rep, err));
    GooInfo g;
    CHECK(readGooInfo(path, g, err));
    for (uint32_t i = 0; i < g.layerCount; ++i) {
      std::vector<uint8_t> lv;
      CHECK(readGooLayer(path, g, i, lv, err));
      double sum = 0;
      for (uint8_t v : lv) sum += v;
      perLayer.push_back(sum / ((1 << g.pixelBitWidth) - 1) * (in.printer.sizeX / in.printer.xres) *
                         (in.printer.sizeY / in.printer.yres));
    }
  };
  PrintProfile base = defaultPrintProfile();
  base.layerHeight = 0.1;
  base.bottomLayers = 2;
  std::vector<double> plain, comp, grown;
  cured(base, plain);
  PrintProfile p = base;
  p.footShrink = 0.2;
  p.footFade = 2;
  cured(p, comp);
  CHECK(plain.size() == comp.size() && plain.size() >= 8);
  CHECK(std::fabs(plain[0] - 400) < 1 && std::fabs(plain[5] - 400) < 1);
  CHECK(std::fabs(comp[0] - 19.6 * 19.6) < 1 && std::fabs(comp[1] - 19.6 * 19.6) < 1);  // bottom layers: 0.2 in each side
  CHECK(comp[2] > comp[1] && comp[3] > comp[2] && comp[3] < plain[3]);                    // then the shrink fades out
  CHECK(std::fabs(comp[5] - plain[5]) < 1e-6);
  p = base;
  p.contourOffset = 0.1;  // grows every layer by 0.1 each side
  cured(p, grown);
  CHECK(std::fabs(grown[0] - 20.2 * 20.2) < 1 && std::fabs(grown[5] - 20.2 * 20.2) < 1);
}

// The exposure matrix: every brick gets its own time, from repeated exposures of the same height.
TEST(exposure_matrix_gives_every_brick_its_time) {
  CHECK(exposureLabel(2) == "2" && exposureLabel(2.5) == "2.5" && exposureLabel(2.55) == "2.55" && exposureLabel(10) == "10");

  // a brick: the square, four holes, and the time written as holes that do not overlap
  auto area = [](const std::vector<Contour>& cs) {
    double sum = 0;
    for (const Contour& c : cs) {
      double a = 0;
      for (size_t i = 0; i < c.size(); ++i) a += c[i].x * c[(i + 1) % c.size()].y - c[(i + 1) % c.size()].x * c[i].y;
      sum += a / 2;
    }
    return sum;
  };
  const std::vector<Contour> brick = exposureBrick(14, "2.5", false);
  CHECK(brick.size() == 1 + 4 + 5 + 1 + 5);
  double circles = 0;
  for (double d : {0.4, 0.6, 0.8, 1.0}) circles += 0.5 * 24 * (d / 2) * (d / 2) * std::sin(2 * 3.14159265358979323846 / 24);
  CHECK(std::fabs(area(brick) - (196 - circles - (4.05 + 0.25 + 4.05))) < 1e-9);
  CHECK(std::fabs(area(exposureBrick(14, "2.5", true)) - 196) < 1e-9);
  CHECK(exposureBrick(14, "2.5", true).size() == 1);

  Catalog cat = shippedCatalog();
  PrinterProfile pr = cat.find("elegoo-saturn-4-ultra")->printer;
  pr.xres = 1152;  // a tenth of the panel keeps the test quick
  pr.yres = 512;
  PrintProfile print = cat.find("elegoo-saturn-4-ultra")->print;
  print.layerHeight = 0.1;
  print.bottomLayers = 2;
  print.bottomExposure = 20;
  print.transitionLayers = 5;  // the matrix leaves them out
  print.antiAlias = 1;
  ExposureMatrixSpec spec;
  spec.columns = 2;
  spec.rows = 2;
  spec.firstExposure = 2;
  spec.step = 1;  // 2, 3, 4, 5 s
  spec.height = 1;
  const std::string path = tempPath("matrix.ctb");
  std::string err;
  SliceReport rep;
  CHECK(sliceExposureMatrix(spec, pr, print, cat.find("elegoo-saturn-4-ultra")->resin, path, &rep, err));
  CtbInfo info;
  CHECK(readCtbInfo(path, info, err) && info.crcOk && info.signatureOk);
  CHECK(info.layerCount == 2 + 10 * 4 && info.bottomLayers == 2 && rep.layerCount == 42);
  CHECK(std::fabs(info.layers[0].exposure - 20) < 1e-6 && std::fabs(info.layers[1].exposure - 20) < 1e-6);
  const double sums[4] = {2, 1, 1, 1};
  double lit[4] = {};
  for (int g = 0; g < 10; ++g) {
    double total = 0;
    for (int j = 0; j < 4; ++j) {
      const CtbInfo::Layer& L = info.layers[static_cast<size_t>(2 + g * 4 + j)];
      CHECK(std::fabs(L.z - (3 + g) * 0.1) < 1e-4);  // the four exposures of a height are at the same height
      CHECK(std::fabs(L.exposure - sums[j]) < 1e-6);
      total += L.exposure;
      if (g == 3) lit[j] = L.areaMm2;
    }
    CHECK(std::fabs(total - 5) < 1e-6);  // the longest brick gets the longest time
  }
  CHECK(lit[0] > lit[1] && lit[1] > lit[2] && lit[2] > lit[3]);  // a brick drops out after each exposure
  CHECK(lit[3] > 0.2 * lit[0] && lit[3] < 0.3 * lit[0]);         // four bricks, then one
  std::vector<uint8_t> level;
  CHECK(readCtbLayer(path, info, 2, level, err));
  size_t any = 0;
  for (uint8_t v : level) any += v != 0;
  CHECK(any > 0);

  // a matrix that does not fit, or is not valid, is refused
  ExposureMatrixSpec big = spec;
  big.columns = 30;
  CHECK(!sliceExposureMatrix(big, pr, print, ResinProfile{}, path, nullptr, err) && err.find("fit") != std::string::npos);
  big = spec;
  big.firstExposure = 0;
  CHECK(!sliceExposureMatrix(big, pr, print, ResinProfile{}, path, nullptr, err));

  // the Goo format, with image sections
  PrinterProfile gp = smallPrinter();
  PrintProfile gprint = defaultPrintProfile();
  gprint.layerHeight = 0.1;
  gprint.bottomLayers = 2;
  CHECK(sliceExposureMatrix(spec, gp, gprint, defaultResin(), tempPath("matrix.goo"), &rep, err));
  GooInfo g;
  CHECK(readGooInfo(tempPath("matrix.goo"), g, err) && g.md5Ok && g.layerCount == 42);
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

// A slice file is written to a .part and moved over the final name: a failed write leaves nothing, a good one replaces the old file.
TEST(slice_file_is_written_through_a_part_file) {
  SliceJobInput in;
  in.mesh = Mesh::makeBox(20, 20, 2);
  in.printer = smallPrinter();
  in.print = defaultPrintProfile();
  in.resin = defaultResin();
  std::string bad = tempPath("no_such_dir/x.goo"), err;
  CHECK(!sliceToGoo(in, bad, nullptr, nullptr, err) && !err.empty());
  CHECK(!std::filesystem::exists(rs::fsPath(bad)) && !std::filesystem::exists(rs::fsPath(bad + ".part")));
  err.clear();
  CHECK(!sliceToFile(in, tempPath("no_such_dir/x.ctb"), nullptr, nullptr, err) && !err.empty());

  std::string path = tempPath("replace.goo");
  { std::ofstream(rs::fsPath(path), std::ios::binary) << "old"; }
  CHECK(sliceToGoo(in, path, nullptr, nullptr, err));
  GooInfo g;
  CHECK(readGooInfo(path, g, err) && g.md5Ok);
  CHECK(!std::filesystem::exists(rs::fsPath(path + ".part")));
}

// A slice file that cannot be written or moved over its name fails, both formats, and leaves what was there.
TEST(failed_slice_write_keeps_the_old_file) {
  SliceJobInput goo;
  goo.mesh = Mesh::makeBox(20, 20, 2);
  goo.printer = smallPrinter();
  goo.print = defaultPrintProfile();
  goo.resin = defaultResin();
  Catalog cat = shippedCatalog();
  SliceJobInput ctb = goo;
  ctb.printer = cat.find("elegoo-saturn-4-ultra")->printer;
  ctb.printer.xres = 1152;  // a tenth of the panel keeps the test quick
  ctb.printer.yres = 512;
  ctb.print = cat.find("elegoo-saturn-4-ultra")->print;
  for (const SliceJobInput* in : {&goo, &ctb}) {
    const std::string ext = in == &goo ? ".goo" : ".ctb", path = tempPath(("keep_old" + ext).c_str());
    std::string err;
    // the .part cannot be created: the old file stays as it was
    std::filesystem::remove_all(rs::fsPath(path));
    std::filesystem::create_directories(rs::fsPath(path + ".part"));
    { std::ofstream(rs::fsPath(path), std::ios::binary) << "old"; }
    CHECK(!sliceToFile(*in, path, nullptr, nullptr, err) && !err.empty());
    std::string kept;
    { std::ifstream(rs::fsPath(path), std::ios::binary) >> kept; }
    CHECK(kept == "old");
    std::filesystem::remove_all(rs::fsPath(path + ".part"));
    // the .part cannot be moved over the name (a folder holds it): the folder stays, the .part goes
    std::filesystem::remove(rs::fsPath(path));
    std::filesystem::create_directories(rs::fsPath(path + "/inside"));
    err.clear();
    CHECK(!sliceToFile(*in, path, nullptr, nullptr, err) && !err.empty());
    CHECK(std::filesystem::is_directory(rs::fsPath(path + "/inside")));
    CHECK(!std::filesystem::exists(rs::fsPath(path + ".part")));
    std::filesystem::remove_all(rs::fsPath(path));
  }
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

TEST(crypto_known_vectors) {
  const auto d = sha256("abc", 3);
  CHECK(d[0] == 0xba && d[1] == 0x78 && d[2] == 0x16 && d[31] == 0xad);
  CHECK(crc32("123456789", 9) == 0xCBF43926u);  // standard check value
  std::vector<uint8_t> bytes(1003);
  uint32_t one = 0;  // a byte at a time, against eight at once
  for (size_t i = 0; i < bytes.size(); ++i) {
    bytes[i] = static_cast<uint8_t>(i * i + 7 * i);
    one = crc32(&bytes[i], 1, one);
  }
  CHECK(crc32(bytes.data(), bytes.size()) == one);
  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i);
  const auto pt = hex("00112233445566778899aabbccddeeff");
  uint8_t ct[16], back[16];
  Aes256 aes(key);
  aes.encryptBlock(pt.data(), ct);
  CHECK(std::memcmp(ct, hex("8ea2b7ca516745bfeafc49904b496089").data(), 16) == 0);  // FIPS-197 C.3
  aes.decryptBlock(ct, back);
  CHECK(std::memcmp(back, pt.data(), 16) == 0);
}

// Only the pixels near an edge are visited, the rest of a row is filled at once: a layer of two models far apart must
// be the two drawn alone, with nothing left over from the layer before it on the same thread.
TEST(gray_layer_of_models_far_apart_is_both_of_them) {
  RasterSpec spec;
  spec.width = 1000;
  spec.height = 200;
  spec.maxLevel = 127;
  spec.aa = 2;
  spec.pxPerMmX = spec.pxPerMmY = 10;
  const Contour a{{-49.97, -7.3}, {-30.02, -9.1}, {-36.45, 8.8}}, b{{30.41, -5.5}, {49.96, -5.5}, {49.96, 9.33}, {30.41, 6.2}};
  std::vector<uint8_t> both, first, second, again;
  rasterizeToBitmap({a, b}, spec, both);
  rasterizeToBitmap({a}, spec, first);
  rasterizeToBitmap({b}, spec, second);
  rasterizeToBitmap({a, b}, spec, again);
  CHECK(both == again);
  size_t lit = 0;
  for (size_t i = 0; i < both.size(); ++i) {
    first[i] = std::max(first[i], second[i]);
    lit += both[i] == spec.maxLevel;
  }
  CHECK(both == first);
  CHECK(lit > 30000);  // the insides are full
}

TEST(ctb_rle_and_cipher) {
  CtbRleEncoder e;
  e.put(0, 10);
  e.put(127, 1);
  e.put(127, 1);   // merges with the previous run: two pixels
  e.put(5, 300);
  e.put(0, 70000);
  e.put(1, 3000000);
  const auto rle = e.finish();
  const uint64_t total = 10 + 2 + 300 + 70000 + 3000000;
  std::vector<uint8_t> px(total);
  std::string err;
  CHECK(ctbRleDecode(rle.data(), rle.size(), px.data(), total, &err));
  CHECK(px[9] == 0 && px[10] == 127 && px[11] == 127 && px[12] == 5 && px[total - 1] == 1);
  CHECK(rle[0] == 0x80 && rle[1] == 10);  // run of ten zeros: flag + 1 byte length
  std::vector<uint8_t> c = rle;
  ctbCrypt(1677741179u, 7, c.data(), c.size());
  CHECK(c != rle);
  ctbCrypt(1677741179u, 7, c.data(), c.size());
  CHECK(c == rle);  // symmetric
}

TEST(catalog_builtin_and_override) {
  Catalog cat = shippedCatalog();
  const CatalogEntry* sat = cat.find("elegoo-saturn-4-ultra");
  const CatalogEntry* jup = cat.find("elegoo-jupiter-2");
  CHECK(sat && jup);
  CHECK(sat->printer.format == FileFormat::Ctb5 && sat->printer.xres == 11520 && sat->printer.pixelBitWidth == 7);
  CHECK(jup->printer.format == FileFormat::Goo51 && jup->printer.partitions == 2);
  CHECK(std::fabs(sat->print.exposure - 2.9) < 1e-9 && sat->print.transitionExclusiveEnd);
  std::string err;
  CHECK(cat.loadText(R"({"printers":[{"id":"my-printer","name":"My","format":"goo5.1","resolution":[1000,500],"size":[100,50,80],"partitions":2,"pixelBits":3},
                         {"id":"elegoo-jupiter-2","name":"Renamed","format":"goo5.1","resolution":[15120,6230],"size":[302.4,161.98,300],"partitions":2,"pixelBits":3}]})",
                     err));
  CHECK(cat.find("my-printer") && cat.find("elegoo-jupiter-2")->printer.name == "Renamed");
  CHECK(!cat.loadText(R"({"printers":[{"id":"bad","format":"nope"}]})", err));
  CHECK(!cat.loadText("{ not json", err));
}

TEST(film_load_of_the_heaviest_layer) {
  CHECK(filmPeelKgf(FilmType::Nfep, 0) == 0);
  CHECK(std::fabs(filmPeelKgf(FilmType::Nfep, 2000) - 2 * filmPeelKgf(FilmType::Nfep, 1000)) < 1e-9);  // by area
  CHECK(filmPeelKgf(FilmType::Acf, 1000) < filmPeelKgf(FilmType::Nfep, 1000));  // ACF peels off easier

  Catalog cat = shippedCatalog();
  std::string err;
  CHECK(cat.loadText(R"({"printers":[{"id":"acf-printer","name":"A","format":"goo5.1","resolution":[1000,500],
                         "size":[100,50,80],"partitions":2,"pixelBits":3,"film":"acf","filmLimit":7.5}]})", err));
  const CatalogEntry* acf = cat.find("acf-printer");
  CHECK(acf && acf->printer.film == FilmType::Acf && std::fabs(acf->printer.filmLimitKgf - 7.5) < 1e-9);
  CHECK(cat.find("elegoo-jupiter-2")->printer.film == FilmType::Nfep);  // what a file does not say

  // a 20 x 20 mm slab under a 10 x 10 mm post: the slab's layers are the heaviest, the lowest of them reported
  SliceJobInput in;
  in.mesh = Mesh::makeBox(20, 20, 1);
  Mesh post = Mesh::makeBox(10, 10, 2);
  post.translate({0, 0, 1});
  in.mesh.append(post);
  in.printer = acf->printer;
  in.print = cat.find("elegoo-jupiter-2")->print;
  in.print.layerHeight = 0.1;
  in.resin = cat.find("elegoo-jupiter-2")->resin;
  SliceReport rep;
  CHECK(sliceToFile(in, tempPath("load.goo"), nullptr, &rep, err));
  CHECK(rep.peakLayer == 0 && static_cast<int>(rep.layerAreaMm2.size()) == rep.layerCount);
  CHECK(std::fabs(rep.peakAreaMm2 - 400) < 8 && std::fabs(rep.layerAreaMm2.back() - 100) < 4);
  CHECK(std::fabs(rep.peakKgf - filmPeelKgf(FilmType::Acf, rep.peakAreaMm2)) < 1e-9);

  // the live estimate from the contours: the same layers, the same areas as the raster within a pixel's edge
  const std::vector<float> live = layerAreas(in.mesh, 0.1);
  CHECK(static_cast<int>(live.size()) == rep.layerCount);
  CHECK(std::fabs(live.front() - 400) < 1e-6 && std::fabs(live.back() - 100) < 1e-6);
  std::atomic<bool> stop{true};
  CHECK(layerAreas(in.mesh, 0.1, &stop).empty());  // cancelled: nothing
  // shells standing in one another (support discs, cones, raft) count once, as the raster counts them
  Mesh twice = in.mesh;
  twice.append(in.mesh);
  const std::vector<float> both = layerAreas(twice, 0.1);
  CHECK(both.size() == live.size() && std::fabs(both.front() - live.front()) < 1e-3 && std::fabs(both.back() - live.back()) < 1e-3);
}

TEST(gray_scale_maps_the_edge_into_its_range) {
  RasterSpec s;
  s.width = s.height = 200;
  s.maxLevel = 255;
  s.pxPerMmX = s.pxPerMmY = 10;
  s.aa = 2;
  // a 10 mm square moved half a pixel: the pixels of its left side are half covered
  const std::vector<Contour> square{{{-4.95, -5}, {5.05, -5}, {5.05, 5}, {-4.95, 5}}};
  std::vector<uint8_t> img;
  auto at = [&](int x, int y) { return img[static_cast<size_t>(y) * 200 + x]; };
  rasterizeToBitmap(square, s, img);
  CHECK(std::abs(at(50, 100) - 128) <= 1);  // plain anti-aliasing: half covered, half light
  setGrayScale(s, true, 159, 255);
  CHECK(s.grayMin == 159 && s.grayMax == 255);
  rasterizeToBitmap(square, s, img);
  CHECK(std::abs(at(50, 100) - 207) <= 1);  // into 159..255: 159 + 96 / 2
  CHECK(at(100, 100) == 255 && at(40, 100) == 0);  // full stays full, outside stays dark
  setGrayScale(s, true, 255, 159);  // the ends either way round
  CHECK(s.grayMin == 159 && s.grayMax == 255);
}

TEST(copies_sliced_once_give_the_same_layers) {
  Catalog cat = shippedCatalog();
  SliceJobInput in;
  in.printer = cat.find("elegoo-jupiter-2")->printer;
  in.printer.xres = 1512;  // a small image: quick
  in.printer.yres = 624;
  in.print = cat.find("elegoo-jupiter-2")->print;
  in.print.layerHeight = 0.1;
  in.resin = cat.find("elegoo-jupiter-2")->resin;
  const Mesh one = Mesh::makeBox(10, 8, 3);
  for (double x : {-30.0, 0.0, 25.0}) {  // three copies, as one mesh
    Mesh m = one;
    m.translate({x, 5, 0});
    in.mesh.append(m);
  }
  std::string err;
  SliceReport whole, shared;
  CHECK(sliceToFile(in, tempPath("whole.goo"), nullptr, &whole, err));
  in.shapes.push_back({one, {{-30, 5}, {0, 5}, {25, 5}}});  // the same, cut once and placed three times
  CHECK(sliceToFile(in, tempPath("shared.goo"), nullptr, &shared, err));
  CHECK(whole.layerCount == shared.layerCount && whole.layerAreaMm2 == shared.layerAreaMm2);
  CHECK(std::fabs(whole.volumeMm3 - shared.volumeMm3) < 1e-9 && std::fabs(shared.volumeMm3 - 3 * 240) < 10);
}

// The rows of a Saturn image run the other way, the columns as they are: a cube printed on the 12K with the columns
// flipped instead came out turned half round (both axes wrong), and one with neither flipped came out mirrored.
TEST(saturn_rows_are_flipped) {
  Catalog cat = shippedCatalog();
  for (const char* id : {"elegoo-saturn-4-ultra", "elegoo-saturn-4-ultra-16k"}) {
    const CatalogEntry* e = cat.find(id);
    CHECK(e && !e->printer.flipImageX && e->printer.flipImageY);
  }
  SliceJobInput in;
  in.mesh = Mesh::makeBox(10, 10, 1);
  in.mesh.translate({40, 30, 0});  // right and to the back of the plate, seen from the front
  in.printer = cat.find("elegoo-saturn-4-ultra-16k")->printer;
  in.printer.xres = 1512;
  in.printer.yres = 623;
  in.print = cat.find("elegoo-saturn-4-ultra-16k")->print;
  in.resin = cat.find("elegoo-saturn-4-ultra-16k")->resin;
  const std::string path = tempPath("rows.ctb");
  std::string err;
  SliceReport rep;
  CHECK(sliceToFile(in, path, nullptr, &rep, err));
  CtbInfo info;
  CHECK(readCtbInfo(path, info, err));
  std::vector<uint8_t> lv;
  CHECK(readCtbLayer(path, info, 20, lv, err));
  int minRow = 1 << 30, maxRow = -1, minCol = 1 << 30, maxCol = -1;
  for (int y = 0; y < 623; ++y)
    for (int x = 0; x < 1512; ++x)
      if (lv[static_cast<size_t>(y) * 1512 + x]) {
        minRow = std::min(minRow, y);
        maxRow = std::max(maxRow, y);
        minCol = std::min(minCol, x);
        maxCol = std::max(maxCol, x);
      }
  CHECK(std::abs((minRow + maxRow) / 2 - (311 + 158)) <= 2);  // +30 mm (back) is 158 rows after the middle row
  CHECK(std::abs((minCol + maxCol) / 2 - (756 + 286)) <= 2);  // +40 mm (right) is 286 columns after the middle
}

TEST(build_area_offsets) {
  Catalog cat = shippedCatalog();
  std::string err;
  CHECK(cat.loadText(R"({"printers":[{"id":"area","name":"A","format":"ctb5","resolution":[1000,500],"size":[100,50,80],
    "partitions":1,"pixelBits":7,"buildArea":{"enabled":true,"offsets":[20,0,5,10]},"ctb":{"projectorType":2}}]})", err));
  const PrinterProfile& p = cat.find("area")->printer;
  CHECK(p.area.enabled && p.area.left == 20 && p.area.right == 0 && p.area.back == 5 && p.area.front == 10);
  CHECK(p.ctb.projectorType == 2);
  double x0, y0, x1, y1;
  p.usableArea(x0, y0, x1, y1);
  CHECK(x0 == -30 && x1 == 50 && y0 == -15 && y1 == 20);
  CHECK(p.fitsArea(-30, -15, 50, 20) && !p.fitsArea(-31, 0, 0, 0) && !p.fitsArea(0, 0, 0, 21));
  PrinterProfile off = p;
  off.area.enabled = false;
  CHECK(off.fitsArea(-50, -25, 50, 25));

  // arranged into the usable area, around its middle (10, 2.5)
  std::vector<Mesh> ms{Mesh::makeBox(10, 10, 5), Mesh::makeBox(10, 10, 5)};
  arrangeOnPlatform(ms, p, 4, nullptr);
  Box all = ms[0].bounds();
  all.add(ms[1].bounds());
  CHECK(std::fabs(all.center().x - 10) < 1e-9 && std::fabs(all.center().y - 2.5) < 1e-9);
  std::vector<Mesh> one{Mesh::makeBox(10, 10, 5)};
  arrangeOnPlatform(one, p, 4, nullptr);
  CHECK(std::fabs(one[0].bounds().center().x - 10) < 1e-9);

  // the slice warns about what leaves the usable area
  SliceJobInput in;
  in.mesh = Mesh::makeBox(10, 10, 1);
  in.mesh.translate({-28, 0, 0});  // x -33..-23: on the plate, but into the 20 mm on the left
  in.printer = p;
  in.print = cat.find("elegoo-saturn-4-ultra")->print;
  in.resin = cat.find("elegoo-saturn-4-ultra")->resin;
  SliceReport rep;
  CHECK(sliceToFile(in, tempPath("area.ctb"), nullptr, &rep, err));
  bool warned = false;
  for (const std::string& w : rep.warnings) warned |= w.find("build area") != std::string::npos;
  CHECK(warned);
}

namespace {

void putU32(std::vector<uint8_t>& d, size_t at, uint32_t v) { std::memcpy(d.data() + at, &v, 4); }
void putF32(std::vector<uint8_t>& d, size_t at, float v) { std::memcpy(d.data() + at, &v, 4); }

// A CHITUBOX project laid out like the sample files: one model (a 10 mm box centred on its frame) at (12, -7) with
// one support piece (a 2 mm box under it).
std::vector<uint8_t> chituboxSample() {
  auto soup = [](const Mesh& m, double dz) {
    std::vector<float> f;
    for (const Tri& t : m.t)
      for (uint32_t i : {t.a, t.b, t.c}) {
        f.push_back(static_cast<float>(m.v[i].x));
        f.push_back(static_cast<float>(m.v[i].y));
        f.push_back(static_cast<float>(m.v[i].z + dz));
      }
    return f;
  };
  const std::vector<float> model = soup(Mesh::makeBox(10, 10, 10), -5), sup = soup(Mesh::makeBox(2, 2, 3), -8);
  const size_t first = 0x200, supAt = first + 680, table = supAt + 32, supMesh = table + 72;
  const size_t modelMesh = supMesh + sup.size() * 4;
  std::vector<uint8_t> d(modelMesh + model.size() * 4, 0);
  putU32(d, 0, 0xAB231243u);
  putU32(d, 4, 1);
  putU32(d, 8, static_cast<uint32_t>(first));
  std::memcpy(d.data() + first, "D:/models/Gear wheel.stl", 24);
  putF32(d, first + 256, 12);
  putF32(d, first + 260, -7);
  putU32(d, first + 268, static_cast<uint32_t>(supAt));
  putU32(d, first + 272, static_cast<uint32_t>(modelMesh));
  putU32(d, first + 276, static_cast<uint32_t>(model.size() * 4));
  putU32(d, first + 280, 0xff4eaeeeu);
  putU32(d, supAt, 1);
  putU32(d, supAt + 4, static_cast<uint32_t>(table));
  putU32(d, table, 0xEA342389u);
  putU32(d, table + 40, static_cast<uint32_t>(supMesh));
  putU32(d, table + 44, static_cast<uint32_t>(sup.size() * 4));
  std::memcpy(d.data() + supMesh, sup.data(), sup.size() * 4);
  std::memcpy(d.data() + modelMesh, model.data(), model.size() * 4);
  return d;
}

}  // namespace

TEST(chitubox_projects) {
  std::vector<ChituboxPart> parts;
  std::string err;
  const std::vector<uint8_t> good = chituboxSample();
  CHECK(parseChituboxProject(good, parts, err) && parts.size() == 1);
  const ChituboxPart& p = parts[0];
  CHECK(p.name == "Gear wheel" && p.position.x == 12 && p.position.y == -7 && p.color == 0xff4eaeeeu);
  CHECK(p.mesh.t.size() == 12 && std::fabs(p.mesh.volume() - 1000) < 1e-3);
  CHECK(p.mesh.bounds().mn.z == -5 && p.supports.t.size() == 12 && p.supports.bounds().mn.z == -8);

  // damaged files are refused, never read past their end
  auto broken = [&](size_t at, uint32_t v) {
    std::vector<uint8_t> d = good;
    putU32(d, at, v);
    return !parseChituboxProject(d, parts, err);
  };
  CHECK(broken(0, 0x12345678));                       // not a project
  CHECK(broken(4, 0xFFFFFFFF));                       // model count
  CHECK(broken(8, 0xFFFFFFF0));                       // model table
  CHECK(broken(0x200 + 272, 0xFFFFFFF0));             // triangles out of the file
  CHECK(broken(0x200 + 276, 0xFFFFFFFC));             // their size
  CHECK(broken(0x200 + 276, 35));                     // not whole triangles
  std::vector<uint8_t> nan = good;
  putU32(nan, 0x200 + 256, 0x7fc00000u);              // position NaN
  CHECK(!parseChituboxProject(nan, parts, err));
  // supports pointing outside the file are left out, the model stays
  std::vector<uint8_t> d = good;
  putU32(d, 0x200 + 680 + 4, 0xFFFFFF00u);
  CHECK(parseChituboxProject(d, parts, err) && parts.size() == 1 && parts[0].supports.empty());
  CHECK(!parseChituboxProject(std::vector<uint8_t>(good.begin(), good.begin() + 8), parts, err));
}

namespace {

// MessagePack, as much as the scene of a Lychee project needs.
struct Pack {
  std::string b;
  void str(const std::string& v) {
    if (v.size() < 32) b += static_cast<char>(0xa0 | v.size());
    else {
      b += static_cast<char>(0xd9);
      b += static_cast<char>(v.size());
    }
    b += v;
  }
  void num(double v) {
    b += static_cast<char>(0xcb);
    uint64_t u;
    std::memcpy(&u, &v, 8);
    for (int i = 7; i >= 0; --i) b += static_cast<char>(u >> (8 * i));
  }
  void boolean(bool v) { b += static_cast<char>(v ? 0xc3 : 0xc2); }
  void nil() { b += static_cast<char>(0xc0); }
  void arr(size_t n) { b += static_cast<char>(0x90 | n); }
  void map(size_t n) { b += static_cast<char>(0x80 | n); }
  void key(const std::string& k) { str(k); }
  void vec(const std::string& k, double x, double y, double z) {
    key(k);
    map(3);
    key("x"); num(x);
    key("y"); num(y);
    key("z"); num(z);
  }
};

// The bytes of a scene as a project holds them: the key added to them, over and over.
std::string lycheeKeyed(std::string plain) {
  static const char key[] = "a8ee1146-8d03-4b69-8a67-59009a3f9ee7";
  for (size_t i = 0; i < plain.size(); ++i)
    plain[i] = static_cast<char>(static_cast<uint8_t>(plain[i]) + static_cast<uint8_t>(key[i % 36]));
  return plain;
}

// One support of the scene: tip and base as given, a tip leaving along (0, 0, -1) of the mesh.
void packSupport(Pack& p, const std::string& id, const Vec3& tip, const Vec3& base, bool onModel, bool brace,
                 double joinLength) {
  p.key(id);
  p.map(9);
  p.key("objectIdTip"); p.str("o1");
  p.vec("tip", tip.x, tip.y, tip.z);
  p.vec("tipNormal", 0, 0, -1);
  p.vec("base", base.x, base.y, base.z);
  p.vec("baseNormal", 0, 0, 1);
  p.key("isBaseTip"); p.boolean(onModel);
  p.key("parentTipId");
  if (brace) p.str("s1");
  else p.nil();
  p.key("mini"); p.boolean(false);
  p.key("settings");
  p.map(3);
  p.key("tip");
  p.map(3);
  p.key("pointDiameter"); p.num(0.2);
  p.key("diameter"); p.num(0.5);
  p.key("length"); p.num(1);
  p.key("base");
  p.map(3);
  p.key("diameter"); p.num(4);
  p.key("length"); p.num(0.4);
  p.key("joinLength"); p.num(joinLength);
  p.key("baseTip");
  p.map(3);
  p.key("pointDiameter"); p.num(0.2);
  p.key("diameter"); p.num(0.5);
  p.key("length"); p.num(1);
}

// The scene of a project with one model (a box of 10 x 20 x 30, half size, a quarter turn about Z, at (10, 20) and
// 5 mm above the plate) and four supports.
std::string lycheeScene(const char* hashKey = "lysHash", bool extras = false, const char* hash = "ab12",
                        const char* staleLysHash = nullptr) {
  Pack p;
  p.map(extras ? 3 : 2);
  p.key("objects");
  p.map(1);
  p.key("present");
  p.map(1);
  p.key("byId");
  p.map(1);
  p.key("o1");
  p.map(extras ? 9 : 6);
  if (extras) {  // hollowing, a foundation and a hole of the model
    p.key("hollowing");
    p.map(2);
    p.key("enabled"); p.boolean(true);
    p.key("outer"); p.num(1.6);
    p.key("foundation");
    p.map(3);
    p.key("enabled"); p.boolean(true);
    p.key("size"); p.num(0.4);
    p.key("type"); p.str("vectoriel");
    p.key("holes");
    p.arr(1);
    p.str("h1");
  }
  p.key("name"); p.str("Box");
  p.key("isOnScene"); p.boolean(true);
  p.key("properties");
  p.map(staleLysHash ? 2 : 1);
  if (staleLysHash) { p.key("lysHash"); p.str(staleLysHash); }
  p.key(hashKey); p.str(hash);
  p.vec("position", 10, 20, 5);
  p.vec("rotation", 0, 0, 90);
  p.vec("scale", 0.5, 0.5, 0.5);
  p.key("supports");
  p.map(1);
  p.key("present");
  p.map(1);
  p.key("byId");
  p.map(4);
  // mesh coordinates: the box is 10 x 20 x 30 around its centre, its underside at z = -15
  // bases on the plate: from the model's place, in a frame turned with the model about the vertical
  packSupport(p, "s1", {2, 4, -15}, {1, 2, 0}, false, false, 0.5);   // straight down to the plate, at (8, 21)
  packSupport(p, "s2", {-2, 4, -15}, {4, 2, 0}, false, false, 2.5);  // leaning: its base at (8, 24), 5 mm aside
  packSupport(p, "s3", {0, 0, 15}, {0, 0, 5}, true, false, 0.5);      // its lower end on the model
  packSupport(p, "s4", {2, 4, -20}, {-2, 4, -20}, true, true, 0.5);   // a bar between s1 and s2
  if (extras) {
    p.key("holes");
    p.map(1);
    p.key("present");
    p.map(1);
    p.key("byId");
    p.map(1);
    p.key("h1");
    p.map(3);
    p.vec("tip", 1, 2, -15);
    p.vec("tipNormal", 0, 0, -1);
    p.key("settings");
    p.map(3);
    p.key("type"); p.str("cube");
    p.key("diameter"); p.num(1.2);
    p.key("depth"); p.num(3);
  }
  return lycheeKeyed(p.b);
}

}  // namespace

// A Lychee settings backup with one size of the user's (a square base), its favourite and one auto-support preset.
TEST(lychee_settings_backup) {
  Pack p;
  p.map(2);
  p.key("SUPPORT_PRESETS");
  p.map(2);
  p.key("settings.supports.supportsPresets.presets");
  p.map(1);
  p.key("sp14");
  p.map(2);
  p.key("name"); p.str("cone 19-30");
  p.key("settings");
  p.map(2);
  p.key("tip");
  p.map(5);
  p.key("type"); p.str("cone");
  p.key("pointDiameter"); p.num(0.19);
  p.key("diameter"); p.num(0.6);
  p.key("length"); p.num(1.5);
  p.key("breakPoint"); p.num(0.3);
  p.key("base");
  p.map(4);
  p.key("type"); p.str("cube");
  p.key("diameter"); p.num(3);
  p.key("length"); p.num(0.15);
  p.key("joinCone"); p.num(0.92);
  p.key("settings.supports.supportsPresets.favorites");
  p.map(1);
  p.key("fav1"); p.str("sp14");
  p.key("AUTO_SUPPORT_PRESET");
  p.map(1);
  p.key("settings.autosupportPresets.byId");
  p.map(1);
  p.key("asp0");
  p.map(4);
  p.key("name"); p.str("Default");
  p.key("island");
  p.map(1);
  p.key("smallIslandSettings");
  p.map(3);
  p.key("minArea"); p.map(2); p.key("unit"); p.str("mm2"); p.key("value"); p.num(0.5);
  p.key("densityValue"); p.map(2); p.key("unit"); p.str("mm"); p.key("value"); p.num(1.3);
  p.key("preset"); p.str("sp14");
  p.key("overhang");
  p.map(1);
  p.key("largeOverhangPreset");
  p.map(3);
  p.key("preset"); p.str("spl2");
  p.key("minSpacing"); p.map(2); p.key("unit"); p.str("mm"); p.key("value"); p.num(1.8);
  p.key("maxSpacing"); p.map(2); p.key("unit"); p.str("mm"); p.key("value"); p.num(3.3);
  p.key("misc");
  p.map(1);
  p.key("autolift"); p.boolean(false);
  const std::string keyed = lycheeKeyed(p.b);
  LycheeSupportSettings s;
  std::string err;
  CHECK(parseLycheeSettings(std::vector<uint8_t>(keyed.begin(), keyed.end()), s, err));
  CHECK(s.sizes.size() == 1 && s.sizes[0].id == "lyx-sp14" && s.sizes[0].name == "cone 19-30");
  CHECK(s.sizes[0].contactD == 0.19 && s.sizes[0].tipD == 0.6 && s.sizes[0].columnD == 0.6 && s.sizes[0].breakD == 0.3);
  CHECK(s.sizes[0].baseD == 3 && s.sizes[0].baseH == 0.15 && s.sizes[0].coneH == 0.92);
  CHECK(s.notRound.size() == 1 && s.favorites == std::vector<std::string>{"lyx-sp14"});
  CHECK(s.presets.size() == 1 && s.presets[0].id == "asp0" && !s.presets[0].autolift);
  CHECK(s.presets[0].islandClasses[0].from == 0.5 && s.presets[0].islandClasses[0].spacing == 1.3 &&
        s.presets[0].islandClasses[0].size == "lyx-sp14");
  CHECK(s.presets[0].overhangClasses[2].spacing == 1.8 && s.presets[0].overhangClasses[2].size == "spl2");
  // other keyed data is not a settings backup
  Pack q;
  q.map(1);
  q.key("x"); q.num(1);
  const std::string other = lycheeKeyed(q.b);
  CHECK(!parseLycheeSettings(std::vector<uint8_t>(other.begin(), other.end()), s, err));
}

// A Lychee project laid out like the sample files: the archive table, the scene and one mesh.
// The models of a project written as a project and read again: the same placement and the same supports.
void checkLycheeRoundTrip(const std::vector<LycheeExportModel>& models, const std::string& path) {
  std::string err;
  CHECK(saveLycheeProject(path, RS_DATA_DIR "/lychee/scene.json", models, {1, 2, 3}, err));
  LycheeProject p;
  CHECK(loadLycheeProject(path, p, err) && p.sceneError.empty() && p.skipped.empty() && p.objects.size() == models.size());
  double worst = 0, worstMesh = 0;
  for (size_t i = 0; i < p.objects.size() && i < models.size(); ++i) {
    const LycheeObject& o = p.objects[i];
    const LycheeExportModel& m = models[i];
    Placement pl;
    pl.rotationDeg = o.rotationDeg;
    pl.scale = o.scale;
    Mesh got = p.meshes[static_cast<size_t>(o.mesh)].placed(pl);
    const Vec3 shift{o.position.x, o.position.y, o.position.z - got.bounds().mn.z};
    got.translate(shift);
    const Box a = got.bounds(), b = m.mesh->placed(m.pl).bounds();
    worstMesh = std::max({worstMesh, length(a.mn - b.mn), length(a.mx - b.mx)});
    const std::vector<Support> s = lycheeSupports(o, shift);
    CHECK(o.name == m.name && s.size() == m.supports.size() && o.holes.size() == m.holes.size() && o.foundation == m.raft);
    for (size_t k = 0; k < s.size() && k < m.supports.size(); ++k) {
      const Support& was = m.supports[k];
      worst = std::max({worst, length(s[k].tip - was.tip), length(s[k].base - was.base)});
      if (!was.brace) worst = std::max(worst, length(s[k].tipJoin - was.tipJoin));
      CHECK(s[k].brace == was.brace && std::fabs(s[k].size.columnD - was.size.columnD) < 1e-9 &&
            std::fabs(s[k].size.contactD - was.size.contactD) < 1e-9);
    }
  }
  if (worst >= 1e-3 || worstMesh >= 1e-3) std::printf("    %s: supports off by %g mm, meshes by %g mm\n", models[0].name.c_str(), worst, worstMesh);
  CHECK(worst < 1e-3 && worstMesh < 1e-3);
  std::filesystem::remove(fsPath(path));
}

TEST(lychee_export) {
  const std::string path = (std::filesystem::temp_directory_path() / "rs_lychee_export.lys").string();
  LycheeExportModel m;
  m.name = "Куб";
  m.mesh = std::make_shared<Mesh>(Mesh::makeBox(10, 20, 30));
  m.pl = {{12, -7, 14}, {20, -35, 50}, {1.5, 0.8, 1.2}};
  Support straight;  // on the plate, a column straight down
  straight.tip = {10, 0, 12};
  straight.tipJoin = straight.knee = {10.5, 0.5, 10.5};
  straight.base = {10.5, 0.5, 0};
  Support leaning = straight;
  leaning.tipJoin = {11, 0, 10};
  leaning.knee = {14, 2, 4};
  leaning.base = {14, 2, 0};
  Support foot = straight;  // standing on the model
  foot.onModel = true;
  foot.base = {10.5, 0.5, 2};
  Support joined = straight;  // ending on the first column
  joined.joined = true;
  joined.tip = {13, 0, 9};
  joined.tipJoin = joined.knee = {13, 0.5, 8};
  joined.base = {10.5, 0.5, 5};
  Support brace;
  brace.brace = brace.onModel = true;
  brace.tip = brace.tipJoin = brace.knee = {10.5, 0.5, 3};
  brace.base = {14, 2, 3};
  m.supports = {straight, leaning, foot, joined, brace};
  m.holes = {{{0, 0, 0}, {0, 0, 1}, 1, 4}};
  m.raft = true;
  m.raftThickness = 0.5;
  LycheeExportModel copy = m;
  copy.pl.position.x += 40;
  copy.supports.clear();
  copy.holes.clear();
  copy.raft = false;
  checkLycheeRoundTrip({m, copy}, path);

  std::string err;
  LycheeProject p;
  CHECK(saveLycheeProject(path, RS_DATA_DIR "/lychee/scene.json", {m, copy}, {}, err) && loadLycheeProject(path, p, err));
  CHECK(p.meshes.size() == 1 && p.objects[0].foundationSize == 0.5);  // copies share their mesh
  CHECK(std::fabs(p.objects[0].holes[0].tip.z + 15) < 1e-9 && p.objects[0].holes[0].tipNormal.z < -0.999);
  CHECK(!saveLycheeProject(path, RS_DATA_DIR "/lychee/scene.json", {}, {}, err));
  CHECK(!saveLycheeProject(path, path, {m}, {}, err));  // not a template
  std::filesystem::remove(fsPath(path));
}

TEST(lychee_projects) {
  const Mesh box = Mesh::makeBox(10, 20, 30);  // z from 0 to 30; Lychee keeps meshes centred on their boxes
  std::vector<uint8_t> mesh(20);
  putU32(mesh, 0, 2);
  putU32(mesh, 4, 12);
  putU32(mesh, 8, static_cast<uint32_t>(box.t.size() * 3));
  putU32(mesh, 12, static_cast<uint32_t>(box.v.size() * 3));
  for (const Tri& t : box.t)
    for (uint32_t i : {t.a, t.b, t.c}) {
      mesh.resize(mesh.size() + 4);
      putU32(mesh, mesh.size() - 4, i);
    }
  for (const Vec3& v : box.v)
    for (double c : {v.x, v.y, v.z - 15}) {
      mesh.resize(mesh.size() + 4);
      putF32(mesh, mesh.size() - 4, static_cast<float>(c));
    }
  size_t meshAt = 0;
  auto project = [&](const std::string& scene, bool otherData = false) {
    const std::string table = "{\"version\":\"3.1.0\",\"mangoFiles\":{\"ab12.bin\":{\"size\":" + std::to_string(mesh.size()) +
                              ",\"offset\":\"0\"}," + (otherData ? "\"o1_islands.bin\":{\"size\":8,\"offset\":\"0\"}," : "") +
                              "\"scene.bin\":{\"size\":" + std::to_string(scene.size()) +
                              ",\"offset\":\"" + std::to_string(mesh.size()) + "\"}}}";
    const uint32_t header = static_cast<uint32_t>(8 + table.size() + 4);  // padded like the samples
    std::vector<uint8_t> d(16);
    putU32(d, 0, 4);
    putU32(d, 4, header);
    putU32(d, 8, header - 4);
    putU32(d, 12, static_cast<uint32_t>(table.size()));
    d.insert(d.end(), table.begin(), table.end());
    d.resize(8 + header, 0);
    meshAt = d.size();
    d.insert(d.end(), mesh.begin(), mesh.end());
    d.insert(d.end(), scene.begin(), scene.end());
    return d;
  };
  const std::vector<uint8_t> d = project(lycheeScene());
  const size_t meshStart = meshAt;

  LycheeProject pr;
  std::string err;
  CHECK(parseLycheeProject(d, pr, err) && pr.meshes.size() == 1 && pr.meshFiles[0] == "ab12.bin");
  CHECK(pr.meshes[0].t.size() == 12 && std::fabs(pr.meshes[0].volume() - 6000) < 1e-3);
  CHECK(pr.sceneError.empty() && pr.objects.size() == 1);
  // newer Lychee names the mesh hash "hash", and keeps other data (islands) in the archive next to the meshes
  LycheeProject newer;
  CHECK(parseLycheeProject(project(lycheeScene("hash"), true), newer, err) && newer.meshes.size() == 1 &&
        newer.objects.size() == 1 && newer.objects[0].supports.size() == 4);
  // a text copied from another project: its lysHash names a mesh that is not here, "hash" the one that is
  LycheeProject text;
  CHECK(parseLycheeProject(project(lycheeScene("hash", false, "ab12", "dead")), text, err) && text.objects.size() == 1 &&
        text.objects[0].mesh == 0 && text.skipped.empty());
  CHECK(parseLycheeProject(project(lycheeScene("hash", false, "dead", "ab12")), text, err) && text.objects.size() == 1);
  // an object without its mesh is named, not dropped in silence
  CHECK(parseLycheeProject(project(lycheeScene("hash", false, "dead")), text, err) && text.objects.empty() &&
        text.skipped == std::vector<std::string>{"Box"});
  CHECK(!pr.objects[0].hollow && !pr.objects[0].foundation && pr.objects[0].holes.empty());
  // hollowing, foundation and holes come with the object
  LycheeProject more;
  CHECK(parseLycheeProject(project(lycheeScene("lysHash", true)), more, err) && more.objects.size() == 1);
  const LycheeObject& mo = more.objects[0];
  CHECK(mo.hollow && mo.hollowWall == 1.6 && mo.foundation && mo.foundationSize == 0.4);
  CHECK(mo.holes.size() == 1 && mo.holes[0].diameter == 1.2 && mo.holes[0].depth == 3 && mo.holes[0].square &&
        mo.holes[0].tip.z == -15 && mo.holes[0].tipNormal.z == -1);
  const LycheeObject o = pr.objects[0];
  CHECK(o.name == "Box" && o.mesh == 0 && o.supports.size() == 4);
  CHECK(o.position.x == 10 && o.position.z == 5 && o.rotationDeg.z == 90 && o.scale.x == 0.5);

  // Placed as the object says, a mesh point p stands at Rz(90) * (p / 2) + (10, 20, 5 + 7.5).
  const std::vector<Support> sup = lycheeSupports(o, {10, 20, 12.5});
  CHECK(sup.size() == 4);
  auto near = [](const Vec3& a, double x, double y, double z) {
    return std::fabs(a.x - x) < 1e-9 && std::fabs(a.y - y) < 1e-9 && std::fabs(a.z - z) < 1e-9;
  };
  // s1: the tip (2, 4, -15) of the mesh is (8, 21, 5) on the plate; the cone runs 1 mm down, the column straight down
  CHECK(near(sup[0].tip, 8, 21, 5) && near(sup[0].tipJoin, 8, 21, 4) && near(sup[0].knee, 8, 21, 4));
  CHECK(near(sup[0].base, 8, 21, 0) && !sup[0].onModel && !sup[0].brace);
  CHECK(sup[0].size.contactD == 0.2 && sup[0].size.tipD == 0.5 && sup[0].size.columnD == 0.5 && sup[0].size.baseD == 4);
  // s2: the base is where the scene puts it, the knee over it at the height the scene gives
  CHECK(near(sup[1].tip, 8, 19, 5) && near(sup[1].tipJoin, 8, 19, 4));
  CHECK(near(sup[1].knee, 8, 24, 2.5) && near(sup[1].base, 8, 24, 0));
  // s3: the lower tip stands on the model, along the model's own up
  CHECK(sup[2].onModel && near(sup[2].base, 10, 20, 15) && near(sup[2].footDir, 0, 0, 1));
  // s4: a bar
  CHECK(sup[3].brace && sup[3].kind == SupportKind::Reinforcement);
  CHECK(near(sup[3].tip, 8, 21, 2.5) && near(sup[3].base, 8, 19, 2.5));
  // put elsewhere, everything follows, the bases on the plate too
  const std::vector<Support> moved = lycheeSupports(o, {13, 20, 12.5});
  CHECK(near(moved[0].base, 11, 21, 0) && near(moved[1].knee, 11, 24, 2.5));
  const Mesh sm = supportMesh(sup);
  CHECK(!sm.empty() && sm.volume() > 0);

  auto broken = [&](size_t at, uint32_t v) {
    std::vector<uint8_t> b = d;
    putU32(b, at, v);
    return !parseLycheeProject(b, pr, err);
  };
  CHECK(broken(0, 5));                          // not an archive
  CHECK(broken(4, 0xFFFFFFF0u));                // table past the end
  CHECK(broken(12, 0xFFFFFFF0u));               // table longer than the header
  CHECK(broken(meshStart, 3));                  // unknown mesh version
  CHECK(broken(meshStart + 8, 0xFFFFFFF0u));    // index count that does not match the size
  CHECK(broken(meshStart + 20, 1000));          // a vertex index past the vertices
  CHECK(!parseLycheeProject(std::vector<uint8_t>(d.begin(), d.begin() + 40), pr, err));

  // a scene that does not read (other bytes, cut short, a map of 2^32 - 1 pairs) leaves the meshes and says why
  for (const std::string& bad : {std::string("not the scene at all"), lycheeScene().substr(0, 60),
                                 lycheeKeyed(std::string("\xdf\xff\xff\xff\xff", 5))}) {
    CHECK(parseLycheeProject(project(bad), pr, err) && pr.meshes.size() == 1 && pr.objects.empty() &&
          !pr.sceneError.empty());
  }

  // real projects, when RS_LYS_SAMPLES names a folder of them: every scene reads; with RS_LYS_DUMP the placed models
  // and their supports are written there as STL, to compare with what Lychee exports
  if (const char* dir = std::getenv("RS_LYS_SAMPLES")) {
    std::error_code ec;
    int seen = 0, supports = 0;
    for (const auto& e : std::filesystem::directory_iterator(fsPath(dir), ec)) {
      if (e.path().extension() != ".lys") continue;
      const auto u = e.path().u8string();
      CHECK(loadLycheeProject(std::string(u.begin(), u.end()), pr, err) && !pr.objects.empty());
      ++seen;
      Mesh all;
      std::vector<LycheeExportModel> back;
      for (const LycheeObject& obj : pr.objects) {
        Placement pl;
        pl.rotationDeg = obj.rotationDeg;
        pl.scale = obj.scale;
        Mesh m = pr.meshes[static_cast<size_t>(obj.mesh)].placed(pl);
        const Vec3 shift{obj.position.x, obj.position.y, obj.position.z - m.bounds().mn.z};
        m.translate(shift);
        all.append(m);
        const std::vector<Support> ss = lycheeSupports(obj, shift);
        supports += static_cast<int>(ss.size());
        LycheeExportModel x;
        x.name = obj.name;
        x.mesh = std::make_shared<Mesh>(pr.meshes[static_cast<size_t>(obj.mesh)]);
        x.pl = {shift, obj.rotationDeg, obj.scale};
        x.supports = ss;
        back.push_back(std::move(x));
        all.append(supportMesh(ss));
      }
      checkLycheeRoundTrip(back, (std::filesystem::temp_directory_path() / "rs_lychee_back.lys").string());
      if (const char* out = std::getenv("RS_LYS_DUMP")) {
        const auto stem = e.path().stem().u8string();
        CHECK(saveSTL(std::string(out) + "/" + std::string(stem.begin(), stem.end()) + ".stl", all, err));
      }
    }
    std::printf("    %d Lychee sample projects read, %d supports\n", seen, supports);
    CHECK(seen > 0 && supports > 0);
  }
}

TEST(chitubox_machine_files) {
  // the shape of a CHITUBOX machine file: settings are objects with "currentvalue", and megabytes of other settings
  const std::string file = "\xEF\xBB\xBF" R"j({"create_time":"x","printerinfo":{"vendor":"ACME",
    "output_slice_suffixs":"CHITUBOX slicer(*.pwmx);;CHITUBOX slicer(*.ctb);;CHITUBOX slicer(*.goo)",
    "machinetype":{"type":"string","currentvalue":"ACME Box 8K"},"machinename":{"currentvalue":"ACME Box 8K"},
    "projecttype":{"currentvalue":0,"showlist":["Normal","LCD_mirror","DLP_normal"]},
    "resolutionx":{"currentvalue":7680},"resolutiony":{"currentvalue":4320},"machinewidth":{"currentvalue":165.12},
    "machinedepth":{"currentvalue":92.88},"machineheight":{"currentvalue":160},
    "bbuildareaoffsetenable":{"currentvalue":true},"buildareaoffsetleft":{"currentvalue":2.4},
    "buildareaoffsetright":{"currentvalue":2.4},"buildareaoffsettop":{"currentvalue":2},"buildareaoffsetbottom":{"currentvalue":1}},
    "support":{"big":[1,2,{"a":"]}"}]},"current_material":0,
    "material":[{"name":"Default","current_slice":0,"slice":[{"print":{"layerheight":{"currentvalue":0.03},
      "bottomlayercount":{"currentvalue":6},"normalexposuretime":{"currentvalue":2.2},
      "bottomlayerexposuretime":{"currentvalue":30},"normallayerliftheight":{"currentvalue":5},
      "normallayerliftspeed":{"currentvalue":65},"normalresttimeafterretract":{"currentvalue":1.5}},
      "advanced":{"normallightintensitypwm":{"currentvalue":200},"bantialiasing":{"currentvalue":true}},
      "resin":{"name":{"currentvalue":"Standard"},"resindensity":{"currentvalue":1.1}}}]}]})j";
  CatalogEntry e;
  std::string why;
  bool unsupported = true;
  CHECK(readChituboxMachine(file, "Folder", e, why, &unsupported) && !unsupported);
  const PrinterProfile& p = e.printer;
  CHECK(p.id == "ctbx-acme-box-8k" && p.name == "ACME Box 8K" && p.vendor == "Folder");  // the folder names the maker
  CHECK(p.format == FileFormat::Ctb5 && p.xres == 7680 && p.yres == 4320 && p.sizeX == 165.12 && p.sizeZ == 160);
  CHECK(p.ctb.projectorType == 0 && !p.flipImageX && !p.flipImageY);  // Normal: as it is
  CHECK(p.area.enabled && p.area.left == 2.4 && p.area.back == 2 && p.area.front == 1);
  CHECK(e.print.layerHeight == 0.03 && e.print.bottomLayers == 6 && e.print.exposure == 2.2);
  CHECK(e.print.liftHeight == 5 && e.print.liftSpeed == 65 && e.print.waitBeforeCure == 1.5 && e.print.pwm == 200);
  CHECK(e.print.antiAlias == 2 && e.resin.name == "Standard");

  std::string other = file;
  other.replace(other.find("(*.pwmx);;CHITUBOX slicer(*.ctb);;CHITUBOX slicer(*.goo)"), 56, "(*.pwmx);;x(*.cxdlp)");
  CHECK(!readChituboxMachine(other, "Folder", e, why, &unsupported) && unsupported && why == "pwmx, cxdlp");
  CHECK(!readChituboxMachine("{ broken", "Folder", e, why, &unsupported) && !unsupported);

  // the converted machines shipped with the program read as a catalog, LCD_mirror with the rows flipped like the Saturns
  Catalog built;
  CHECK(built.loadFile(RS_DATA_DIR "/printers/chitubox/machines.json", why) && built.entries().size() > 50);
  for (const CatalogEntry& m : built.entries())
    if (m.printer.format == FileFormat::Ctb5 && m.printer.ctb.projectorType == 1) CHECK(!m.printer.flipImageX && m.printer.flipImageY);
}

// What the slice file viewer shows: a CTB written by our writer reads back with its header, preview and pixels.
TEST(ctb_viewer_round_trip) {
  Catalog cat = shippedCatalog();
  const CatalogEntry& e = *cat.find("elegoo-saturn-4-ultra");
  CtbWriteInput in;
  in.printer = e.printer;
  in.printer.xres = 64;
  in.printer.yres = 32;
  in.print = e.print;
  in.print.liftHeight = 5.5;
  in.print.liftSpeed = 70;
  in.print.retractSpeed = 200;
  in.resin = e.resin;
  in.stats.printSeconds = 1234;
  in.stats.volumeMm3 = 2500;
  in.stats.grams = 3.25f;
  const int W = in.printer.ctb.previewWidth, H = in.printer.ctb.previewHeight;
  in.previewRgb.assign(static_cast<size_t>(W) * H * 3, 0);
  for (size_t i = 0; i < in.previewRgb.size(); i += 3) in.previewRgb[i] = static_cast<uint8_t>(i / 3 % W < W / 2 ? 248 : 0);
  std::vector<std::vector<uint8_t>> images;
  for (int l = 0; l < 3; ++l) {
    std::vector<uint8_t> img(64 * 32);
    for (size_t i = 0; i < img.size(); ++i) img[i] = static_cast<uint8_t>((i * 7 + l * 13) % 128 * ((i / 64) % 3 == 0));
    CtbRleEncoder enc;
    for (uint8_t v : img) enc.put(v, 1);
    CtbLayer L;
    L.params = layerParams(in.print, l);
    L.z = (l + 1) * in.print.layerHeight;
    L.rle = enc.finish();
    in.layers.push_back(L);
    images.push_back(img);
  }
  const std::string path = tempPath("viewer.ctb");
  std::string err;
  CHECK(writeCtb5(path, in, err));
  CtbInfo info;
  CHECK(readCtbInfo(path, info, err) && info.crcOk && info.signatureOk);
  CHECK(info.layerCount == 3 && info.xres == 64 && info.yres == 32);
  CHECK(info.machineName == in.printer.machineType);
  CHECK(std::fabs(info.layerHeight - in.print.layerHeight) < 1e-6 && std::fabs(info.exposure - in.print.exposure) < 1e-6);
  CHECK(std::fabs(info.bottomExposure - in.print.bottomExposure) < 1e-5 && info.bottomLayers == uint32_t(in.print.bottomLayers));
  CHECK(std::fabs(info.liftHeight - 5.5f) < 1e-6 && std::fabs(info.liftSpeed - 70) < 1e-6 && std::fabs(info.retractSpeed - 200) < 1e-6);
  CHECK(info.printSeconds == 1234 && std::fabs(info.milliliters - 2.5f) < 1e-5 && std::fabs(info.grams - 3.25f) < 1e-6);
  CHECK(info.previewW == W && info.previewH == H && info.previewRgb.size() == size_t(W) * H * 3);
  CHECK(info.previewRgb[0] == 248 && info.previewRgb[(size_t(W) - 1) * 3] == 0);
  for (uint32_t l = 0; l < 3; ++l) {
    std::vector<uint8_t> lv;
    CHECK(readCtbLayer(path, info, l, lv, err) && lv == images[l]);
  }
  // the Goo reader gives the viewer the same: lift, retract and the preview
  SliceJobInput job;
  job.mesh = Mesh::makeBox(10, 10, 1);
  job.printer = smallPrinter();
  job.print = defaultPrintProfile();
  job.resin = defaultResin();
  const std::string goo = tempPath("viewer.goo");
  CHECK(sliceToGoo(job, goo, nullptr, nullptr, err));
  GooInfo g;
  CHECK(readGooInfo(goo, g, err));
  const LayerParams normal = layerParams(job.print, job.print.bottomLayers + job.print.transitionLayers);
  CHECK(std::fabs(g.liftHeight - normal.liftHeight) < 1e-5 && std::fabs(g.retractSpeed - normal.retractSpeed) < 1e-4);
  CHECK(g.bigPreview565.size() == size_t(kBigPreview) * kBigPreview * 2);
}

TEST(ctb_end_to_end_small_printer) {
  Catalog cat = shippedCatalog();
  SliceJobInput in;
  in.mesh = Mesh::makeBox(10, 10, 1);
  in.printer = cat.find("elegoo-saturn-4-ultra")->printer;
  in.printer.xres = 1152;  // 10x smaller panel keeps the test quick
  in.printer.yres = 512;
  in.print = cat.find("elegoo-saturn-4-ultra")->print;
  in.resin = cat.find("elegoo-saturn-4-ultra")->resin;
  std::string path = tempPath("e2e.ctb"), err;
  SliceReport rep;
  CHECK(sliceToFile(in, path, nullptr, &rep, err));
  CtbInfo info;
  CHECK(readCtbInfo(path, info, err));
  CHECK(info.crcOk && info.signatureOk && info.version == 5);
  CHECK(info.layerCount == 34 && info.xres == 1152 && info.yres == 512);  // 1 mm / 0.03 mm
  CHECK(info.machineName == "ELEGOO Saturn 4 Ultra");
  CHECK(std::fabs(info.exposure - 2.9f) < 1e-5 && std::fabs(info.bottomExposure - 29.f) < 1e-4);
  CHECK(std::fabs(info.layers[0].exposure - 29.f) < 1e-4);
  CHECK(std::fabs(info.layers[3].exposure - (29.f - 26.1f / 13)) < 1e-3);  // first transition layer
  CHECK(std::fabs(info.layers[33].exposure - 2.9f) < 1e-5);
  CHECK(std::fabs(info.layers[10].z - 0.33f) < 1e-5);
  std::vector<uint8_t> lv;
  CHECK(readCtbLayer(path, info, 20, lv, err));
  int minx = 9999, maxx = -1;
  for (int x = 0; x < 1152; ++x)
    if (lv[256 * 1152 + x]) { minx = std::min(minx, x); maxx = std::max(maxx, x); }
  CHECK(minx > 0 && maxx > minx);
  CHECK(lv[256 * 1152 + 576] == 127);
  std::printf("    area %.2f mm2, volume %.1f mm3, layers %d\n", info.layers[20].areaMm2, rep.volumeMm3, rep.layerCount);
  CHECK(std::fabs(info.layers[20].areaMm2 - 100.f) < 6.f);  // 10x10 mm; partly covered edge pixels count fully
  CHECK(std::fabs(rep.volumeMm3 - 99.0) < 3.0);             // 10x10 mm over 33 filled layers of 0.03 mm
}

// Slice files with offsets and counts pointing far outside them are refused, not read past their end.
TEST(damaged_slice_files_are_refused) {
  SliceJobInput in;
  in.mesh = Mesh::makeBox(10, 10, 1);
  in.printer = smallPrinter();
  in.print = defaultPrintProfile();
  in.resin = defaultResin();
  std::string goo = tempPath("hostile.goo"), err;
  SliceReport rep;
  CHECK(sliceToGoo(in, goo, nullptr, &rep, err));
  auto poke = [](const std::string& path, std::streamoff at, uint32_t v) {
    std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(at);
    f.write(reinterpret_cast<const char*>(&v), 4);
  };
  // layer count of the Goo header: 2^32 - 1 layers would ask for a 34 GB table
  const std::streamoff layerCountAt = 4 + 8 + 32 + 24 + 24 + 32 * 3 + 6 + (kSmallPreview * kSmallPreview * 2 + 2) +
                                      (kBigPreview * kBigPreview * 2 + 2);
  poke(goo, layerCountAt, 0xFFFFFFFFu);
  GooInfo g;
  CHECK(!readGooInfo(goo, g, err));

  Catalog cat = shippedCatalog();
  in.printer = cat.find("elegoo-saturn-4-ultra")->printer;
  in.printer.xres = 1152;
  in.printer.yres = 512;
  std::string ctb = tempPath("hostile.ctb");
  CHECK(sliceToFile(in, ctb, nullptr, &rep, err));
  poke(ctb, 24, 0xFFFFFFF0u);  // signature offset that wraps around in 32 bits
  CtbInfo info;
  CHECK(!readCtbInfo(ctb, info, err));
}

// A vendor-written 20 mm cube for the Saturn 4 Ultra (12K): 667 layers, profile "ABS8k 0,03". It is not in the
// repository; RS_CTB_SAMPLE names the file, without it the test is skipped.
TEST(ctb_vendor_sample_regression) {
  const char* env = std::getenv("RS_CTB_SAMPLE");
  const std::string path = env ? env : "";
  std::ifstream probe(path, std::ios::binary);
  if (path.empty() || !probe) {
    std::printf("    (skipped: set RS_CTB_SAMPLE to a vendor-written Saturn 4 Ultra .ctb)\n");
    return;
  }
  probe.close();
  CtbInfo info;
  std::string err;
  CHECK(readCtbInfo(path, info, err));
  CHECK(info.crcOk && info.signatureOk);  // our checks agree with the vendor's file
  CHECK(info.layerCount == 667 && info.xres == 11520 && info.yres == 5120);
  CHECK(info.machineName == "ELEGOO Saturn 4 Ultra");
  // What the reader takes from the golden file: a change of the reader that moves a field shows here.
  CHECK(info.version == 5 && info.bottomLayers == 3 && info.transition == 12 && info.printSeconds == 9460);
  CHECK(std::fabs(info.layerHeight - 0.03f) < 1e-6f && std::fabs(info.exposure - 2.9f) < 1e-5f &&
        std::fabs(info.bottomExposure - 29.f) < 1e-5f);
  CHECK(std::fabs(info.displayW - 218.88f) < 1e-3f && std::fabs(info.displayH - 122.88f) < 1e-3f &&
        std::fabs(info.machineZ - 220.f) < 1e-3f);
  CHECK(std::fabs(info.milliliters - 8.058f) < 1e-3f);
  CHECK(info.layers.size() == 667);
  if (info.layers.size() == 667) {
    CHECK(std::fabs(info.layers[0].z - 0.03f) < 1e-5f && std::fabs(info.layers[666].z - 20.01f) < 1e-3f);
    CHECK(std::fabs(info.layers[2].exposure - 29.f) < 1e-4f && std::fabs(info.layers[15].exposure - 2.9f) < 1e-4f);
    // the ramp over the 12 transition layers ends one step short of the normal exposure, k/(T+1)
    CHECK(std::fabs(info.layers[3].exposure - 26.9923f) < 1e-3f && std::fabs(info.layers[14].exposure - 4.9077f) < 1e-3f);
  }

  // Decode vendor layer 0, then re-encode its pixels: the stream must be byte-identical.
  std::vector<uint8_t> vendor;
  CHECK(readCtbLayer(path, info, 0, vendor, err));
  CtbRleEncoder enc;
  for (size_t i = 0; i < vendor.size();) {
    size_t j = i;
    while (j < vendor.size() && vendor[j] == vendor[i]) ++j;
    enc.put(vendor[i], j - i);
    i = j;
  }
  const auto rle = enc.finish();
  std::ifstream f(path, std::ios::binary);
  std::vector<uint8_t> raw(info.layers[0].dataSize);
  f.seekg(info.layers[0].dataOffset);
  f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
  ctbCrypt(info.xorKey, 0, raw.data(), raw.size());
  CHECK(rle == raw);

  // Slice the same 20 mm cube with the catalog profile and compare pixels with the vendor's.
  Catalog cat = shippedCatalog();
  const CatalogEntry* sat = cat.find("elegoo-saturn-4-ultra");
  SliceJobInput in;
  in.mesh = Mesh::makeBox(20, 20, 20);
  in.printer = sat->printer;
  in.print = sat->print;
  in.resin = sat->resin;
  const std::string out = tempPath("cube_sat.ctb");
  SliceReport rep;
  CHECK(sliceToFile(in, out, nullptr, &rep, err));
  CtbInfo mine;
  CHECK(readCtbInfo(out, mine, err));
  CHECK(mine.crcOk && mine.signatureOk);
  CHECK(mine.layerCount == info.layerCount && mine.bottomLayers == info.bottomLayers && mine.transition == info.transition);
  CHECK(std::fabs(mine.layers[3].exposure - info.layers[3].exposure) < 1e-3);
  CHECK(std::fabs(mine.layers[16].z - info.layers[16].z) < 1e-4);
  std::vector<uint8_t> ours;
  CHECK(readCtbLayer(out, mine, 100, ours, err));
  size_t diff = 0, maxDiff = 0;
  for (size_t i = 0; i < ours.size(); ++i)
    if (ours[i] != vendor[i]) {
      ++diff;
      maxDiff = std::max<size_t>(maxDiff, ours[i] > vendor[i] ? ours[i] - vendor[i] : vendor[i] - ours[i]);
    }
  std::printf("    pixels differing from the vendor layer: %zu (max level diff %zu)\n", diff, maxDiff);
  CHECK(diff == 0 || maxDiff <= 1);
  CHECK(std::fabs(mine.layers[100].areaMm2 - info.layers[100].areaMm2) < 0.01f);
  CHECK(std::fabs(mine.milliliters - info.milliliters) < 0.05f);
}

// The 16K golden file: a 20x20x5 mm box for the Saturn 4 Ultra 16K (tests/data/golden/README.md).
// RS_CTB_SAMPLE_16K points the test at another file of the same box; without the golden file the test fails.
TEST(ctb_vendor_sample_regression_16k) {
  const char* env = std::getenv("RS_CTB_SAMPLE_16K");
  const std::string path =
      env && *env ? std::string(env) : std::string(RS_GOLDEN_DIR) + "/saturn4ultra-16k-cube20x5.ctb";
  std::ifstream probe(path, std::ios::binary);
  if (!probe) {
    std::printf("    the golden file is missing: %s\n", path.c_str());
    CHECK(false);
    return;
  }
  probe.close();
  CtbInfo info;
  std::string err;
  CHECK(readCtbInfo(path, info, err));
  CHECK(info.crcOk && info.signatureOk);
  CHECK(info.machineName == "ELEGOO Saturn 4 Ultra 16K" && info.xres == 15120 && info.yres == 6230);
  CHECK(info.version == 5 && info.layerCount == 167 && info.bottomLayers == 4 && info.transition == 12 &&
        info.printSeconds == 3020);
  CHECK(std::fabs(info.layerHeight - 0.03f) < 1e-6f && std::fabs(info.exposure - 2.8f) < 1e-5f &&
        std::fabs(info.bottomExposure - 27.f) < 1e-5f);
  CHECK(std::fabs(info.displayW - 211.68f) < 1e-3f && std::fabs(info.displayH - 118.37f) < 1e-3f &&
        std::fabs(info.machineZ - 220.f) < 1e-3f);
  CHECK(std::fabs(info.milliliters - 2.0047f) < 1e-3f);
  CHECK(info.layers.size() == 167);
  if (info.layers.size() != 167) return;
  CHECK(std::fabs(info.layers[0].z - 0.03f) < 1e-5f && std::fabs(info.layers[166].z - 5.01f) < 1e-3f);
  CHECK(std::fabs(info.layers[3].exposure - 27.f) < 1e-4f && std::fabs(info.layers[16].exposure - 2.8f) < 1e-4f);
  // 12 transition layers after 4 bottom ones, step (27 - 2.8) / 13
  CHECK(std::fabs(info.layers[4].exposure - 25.1385f) < 1e-3f && std::fabs(info.layers[15].exposure - 4.6615f) < 1e-3f);

  Catalog cat = shippedCatalog();
  const CatalogEntry* e = cat.find("elegoo-saturn-4-ultra-16k");
  CHECK(e != nullptr);
  if (!e) return;
  SliceJobInput in;
  in.mesh = Mesh::makeBox(20, 20, 5);
  in.printer = e->printer;
  in.print = e->print;
  in.resin = e->resin;
  const std::string out = tempPath("cube_sat16.ctb");
  CHECK(sliceToFile(in, out, nullptr, nullptr, err));
  CtbInfo mine;
  CHECK(readCtbInfo(out, mine, err));
  CHECK(mine.crcOk && mine.signatureOk && mine.machineName == info.machineName);
  CHECK(mine.layerCount == info.layerCount && mine.bottomLayers == info.bottomLayers);
  CHECK(std::fabs(mine.layers[5].exposure - info.layers[5].exposure) < 1e-3);
  CHECK(std::fabs(mine.layers[100].z - info.layers[100].z) < 1e-4);

  std::vector<uint8_t> vendor, ours;
  CHECK(readCtbLayer(path, info, 100, vendor, err));
  CHECK(readCtbLayer(out, mine, 100, ours, err));
  // Anti-aliasing 2: CHITUBOX grays the edge ring brighter than exact area coverage (117/118 on the sides, 110 in
  // the corners, where we give about 100/106 and 83). The lit pixels and the interior must match exactly; only edge
  // grays may differ, by at most 32 levels (issue #2 is about matching its gray rule).
  CHECK(ours.size() == vendor.size());
  size_t diff = 0, maxDiff = 0, footprint = 0, interior = 0;
  for (size_t i = 0; i < ours.size() && i < vendor.size(); ++i) {
    if (ours[i] == vendor[i]) continue;
    ++diff;
    maxDiff = std::max<size_t>(maxDiff, ours[i] > vendor[i] ? ours[i] - vendor[i] : vendor[i] - ours[i]);
    if (!ours[i] || !vendor[i]) ++footprint;                 // lit in one file only
    else if (ours[i] == 127 || vendor[i] == 127) ++interior;  // a full pixel in one file, gray in the other
  }
  std::printf("    16K pixels differing from the vendor layer: %zu (max level diff %zu, footprint %zu, full %zu)\n",
              diff, maxDiff, footprint, interior);
  CHECK(footprint == 0 && interior == 0 && maxDiff <= 32);
  CHECK(std::fabs(mine.layers[100].areaMm2 - info.layers[100].areaMm2) < 0.01f);
}

// --- supports (docs/HANDBOOK_supports_lychee.md)

TEST(support_catalog_file_matches_builtin) {
  SupportCatalog cat = defaultSupportCatalog();
  std::string err;
  CHECK(loadSupportCatalog(std::string(RS_DATA_DIR) + "/supports/supports.json", cat, err));
  const SupportCatalog def = defaultSupportCatalog();
  CHECK(cat.sizes.size() == def.sizes.size() && cat.presets.size() == def.presets.size());
  for (const SupportSize& s : def.sizes) {
    const SupportSize* f = cat.size(s.id);
    CHECK(f && f->name == s.name && std::fabs(f->contactD - s.contactD) < 1e-9 && std::fabs(f->baseD - s.baseD) < 1e-9 &&
          std::fabs(f->baseTipD - s.baseTipD) < 1e-9 && std::fabs(f->tipLength - s.tipLength) < 1e-9);
  }
  for (const AutoSupportPreset& p : def.presets) {
    const AutoSupportPreset* f = cat.preset(p.id);
    CHECK(f && f->name == p.name && f->stabilization == p.stabilization && f->autolift == p.autolift);
    CHECK(f && f->learned == p.learned && std::fabs(f->learnedSpacing - p.learnedSpacing) < 1e-9 &&
          std::fabs(f->learnedThreshold - p.learnedThreshold) < 1e-9);
    CHECK(f && std::fabs(f->joinTips - p.joinTips) < 1e-9 && std::fabs(f->joinAngle - p.joinAngle) < 1e-9 &&
          f->braces == p.braces && f->brace.levels == p.brace.levels && f->brace.ends == p.brace.ends &&
          std::fabs(f->brace.stepZ - p.brace.stepZ) < 1e-9 && std::fabs(f->brace.diameter - p.brace.diameter) < 1e-9 &&
          std::fabs(f->brace.maxDistance - p.brace.maxDistance) < 1e-9 && f->brace.neighbours == p.brace.neighbours);
    CHECK(f && std::fabs(f->ignoreOverhangUnder - p.ignoreOverhangUnder) < 1e-9 &&
          std::fabs(f->searchGround - p.searchGround) < 1e-9);
    for (size_t i = 0; f && i < 3; ++i)
      CHECK(f->islandClasses[i].size == p.islandClasses[i].size &&
            std::fabs(f->overhangClasses[i].spacing - p.overhangClasses[i].spacing) < 1e-9);
  }
  CHECK(!loadSupportCatalog(std::string(RS_DATA_DIR) + "/supports/missing.json", cat, err));
}

TEST(learned_placement_covers_a_floating_box) {
  Mesh box = Mesh::makeBox(10, 10, 5);  // a box hanging 5 mm over the plate: its bottom is an island
  box.translate({0, 0, 5});
  const SupportCatalog cat = defaultSupportCatalog();
  for (const char* id : {"learned-wheels", "learned-other"}) {
    const AutoSupportPreset* p = cat.preset(id);
    CHECK(p && !p->learned.empty());
    const std::vector<SupportPoint> pts = findSupportPoints(box, *p, cat, 0.05);
    CHECK(!pts.empty());
    for (const SupportPoint& q : pts) CHECK(std::fabs(q.p.z - 5) < 1e-6 && q.n.z < -0.99);  // on the bottom only
    for (size_t i = 0; i < pts.size(); ++i)
      for (size_t j = i + 1; j < pts.size(); ++j) CHECK(length(pts[i].p - pts[j].p) >= 0.3);
  }
  for (const SupportCandidate& c : supportCandidates(box)) {
    const double s = learnedScore(LearnedSet::Other, c.f);
    CHECK(s >= 0 && s <= 1);
  }
}

// Олежка: the C++ trees give what the training gave (tools/oleg_train.py writes one candidate and its values into the
// model), and the same model gets the same points and sizes every time.
TEST(oleg_reproducible) {
  constexpr double kScoreTol = 1e-4, kSizeTol = 1e-3;  // float thresholds against the double ones of the training
  const OlegCheck c = olegCheck();
  const std::array<double, kOlegValues> v = olegValues(c.features);
  CHECK(std::fabs(v[0] - c.expected[0]) < kScoreTol);
  for (size_t i = 1; i < v.size(); ++i) CHECK(std::fabs(v[i] - c.expected[i]) < kSizeTol);

  Mesh m = Mesh::makeBox(10, 10, 5);
  m.translate({0, 0, 5});
  Mesh arm = Mesh::makeBox(12, 2, 2);  // a bar standing out of the box: an overhang of its own
  arm.translate({8, 0, 7});
  m.append(arm);
  const SupportCatalog cat = defaultSupportCatalog();
  const AutoSupportPreset* p = cat.preset("oleg");
  CHECK(p && p->learned == "oleg");
  if (!p) return;
  const std::vector<SupportPoint> a = findSupportPoints(m, *p, cat, 0.05), b = findSupportPoints(m, *p, cat, 0.05);
  CHECK(!a.empty() && a.size() == b.size());
  for (size_t i = 0; i < a.size() && i < b.size(); ++i)
    CHECK(length(a[i].p - b[i].p) == 0 && a[i].size.contactD == b[i].size.contactD && a[i].size.tipD == b[i].size.tipD &&
          a[i].size.breakD == b[i].size.breakD);
  for (const SupportPoint& q : a) CHECK(q.size.contactD >= 0.1 && q.size.contactD <= 0.6 && q.n.z < 0);
  // the column of Lychee is as thick as the tip, the base what people put, a break point none or what people use
  for (const SupportPoint& q : a)
    CHECK(q.size.columnD <= q.size.tipD + 1e-9 && q.size.baseD == kOlegBaseD &&
          (q.size.breakD == 0 || (q.size.breakD >= 0.2 && q.size.breakD <= 0.6)));
}

TEST(support_geometry_is_closed) {
  Support s;
  s.size = *defaultSupportCatalog().size("spl1");
  s.tip = {0, 0, 10};
  s.tipJoin = {1, 0, 8.5};
  s.knee = {3, 0, 5};
  s.base = {3, 0, 0};
  const Mesh m = supportMesh({s});
  CHECK(m.volume() > 0);
  // every edge of a closed surface is shared by exactly two faces
  std::map<std::pair<uint32_t, uint32_t>, int> edges;
  for (const Tri& t : m.t)
    for (auto [a, b] : {std::pair{t.a, t.b}, std::pair{t.b, t.c}, std::pair{t.c, t.a}}) ++edges[{a, b}];
  bool paired = true;
  for (const auto& [e, n] : edges) paired &= n == 1 && edges.count({e.second, e.first}) == 1;
  CHECK(paired);
  const Box b = m.bounds();
  CHECK(std::fabs(b.mn.z) < 1e-9 && b.mx.z > 9.9 && b.mx.z < 10.3);
  // for the screen: only the tip cone stays above the end of the tip, only a dot at the contact
  const Box cone = supportMesh({s}, 10, kPartTips).bounds();
  CHECK(cone.mn.z > s.tipJoin.z - s.size.columnD && cone.mx.z < 10.3);
  const Box dot = supportMesh({s}, 10, kPartContacts).bounds();
  CHECK(dot.mn.z > 9.5 && dot.mx.z < 10.5 && dot.mx.x < 0.5);
}

// A break ball never hangs past an edge: by the edge of a face it shrinks or goes, in the middle it stays.
TEST(oleg_break_point_stays_inside_the_edge) {
  const Mesh box = Mesh::makeBox(10, 10, 10);
  const Vec3 down{0, 0, -1};
  CHECK(fittingBreakD(box, {0, 0, 0}, down, 0.6, 0.2) == 0.6);
  CHECK(fittingBreakD(box, {-4.9, 0, 0}, down, 0.6, 0.2) == 0);
  const double near = fittingBreakD(box, {-4.75, 0, 0}, down, 0.6, 0.2);
  CHECK(near > 0.2 && near <= 0.5);
}

namespace {

Mesh lifted(Mesh m, double z) {
  m.translate({0, 0, z});
  return m;
}

SupportReport supportsOf(const Mesh& m, std::vector<Support>& out, bool stabilization = true) {
  const SupportCatalog cat = defaultSupportCatalog();
  AutoSupportPreset p = *cat.preset("asp0");
  p.stabilization = stabilization;
  SupportReport r;
  out = autoSupport(m, p, cat, 0.05, &r);
  return r;
}

}  // namespace

// An upside-down cone stands on its tip: the learned presets hold it up as Default does, not on that one point.
TEST(supports_hold_an_upside_down_cone) {
  Placement flip;
  flip.rotationDeg = {180, 0, 0};
  Mesh cone = makePrimitive(PrimitiveKind::Cone, 40, 40, 50).placed(flip);
  cone.translate({0, 0, 5 - cone.bounds().mn.z});
  const SupportCatalog cat = defaultSupportCatalog();
  for (const char* id : {"asp0", "learned-wheels", "learned-other", "oleg"}) {
    SupportReport r;
    const std::vector<Support> s = autoSupport(cone, *cat.preset(id), cat, 0.05, &r);
    std::printf("    %s: %zu supports (%d islands, %d overhangs, %d stabilization)\n", id, s.size(), r.made[1], r.made[3],
                r.made[4]);
    CHECK(s.size() >= 4);
  }
}

TEST(supports_lifted_cube_stands_on_pillars) {
  std::vector<Support> s;
  const SupportReport r = supportsOf(lifted(Mesh::makeBox(10, 10, 10), 5), s);
  std::printf("    cube: %d islands, %d overhangs, %d stabilization, %d pillars\n", r.made[1], r.made[3], r.made[4], r.pillars);
  CHECK(r.made[static_cast<int>(SupportKind::Island)] >= 20 && r.made[static_cast<int>(SupportKind::Island)] <= 80);
  CHECK(r.pillars == r.total() && r.total() == static_cast<int>(s.size()));
  for (const Support& x : s) CHECK(std::fabs(x.tip.z - 5) < 0.06 && x.base.z == 0 && !x.onModel);
  // points keep their spacing
  double nearest = 1e9;
  for (size_t i = 0; i < s.size(); ++i)
    for (size_t j = i + 1; j < s.size(); ++j) nearest = std::min(nearest, length(s[i].tip - s[j].tip));
  CHECK(nearest >= 1.2);
  // the supports become part of the sliced solid
  Mesh all = lifted(Mesh::makeBox(10, 10, 10), 5);
  all.append(supportMesh(s));
  MeshSlicer slicer(all, 0.05, MeshSlicer::layerCountFor(15, 0.05));
  std::vector<Contour> c;
  slicer.slice(2, c);  // z = 0.125: inside the support bases
  CHECK(c.size() >= s.size());
}

TEST(supports_cone_tip_down_island_and_overhangs) {
  Mesh cone = makePrimitive(PrimitiveKind::Cone, 30, 30, 10);  // sides at 34 degrees from the horizontal
  cone.transform(Mat3::rotationX(180));
  cone.translate({0, 0, -cone.bounds().mn.z + 5});
  std::vector<Support> s;
  const SupportReport r = supportsOf(cone, s, false);
  std::printf("    cone: %d islands, %d overhangs\n", r.made[1], r.made[3]);
  CHECK(r.made[static_cast<int>(SupportKind::Island)] >= 1);
  CHECK(r.made[static_cast<int>(SupportKind::Overhang)] >= 20);
  // the island point is the tip of the cone
  double lowest = 1e9;
  for (const Support& x : s) lowest = std::min(lowest, x.tip.z);
  CHECK(lowest < 5.1);
}

// A pillar the way the automatic supports make one: tip over the model, a straight column down to the plate.
static Support testPillar(double x, double y, double top) {
  Support s;
  s.kind = SupportKind::Manual;
  s.tip = {x, y, top + 1};
  s.tipJoin = s.knee = {x, y, top};
  s.base = {x, y, 0};
  return s;
}

TEST(braces_join_neighbouring_columns) {
  const Mesh none;
  const std::vector<Support> two = {testPillar(0, 0, 20), testPillar(6, 0, 20)};
  BraceOptions o;
  o.cross = false;
  // levels from 2.5 up to 19.5 mm, 6 mm apart: 2.5, 8.5, 14.5, and the top one at 19.5
  std::vector<Support> b = makeBraces(none, two, o);
  CHECK(b.size() == 4);
  for (const Support& s : b) {
    CHECK(s.brace && s.kind == SupportKind::Reinforcement && s.size.columnD == 0.8);
    CHECK(std::fabs(s.tip.x) < 1e-9 && std::fabs(s.base.x - 6) < 1e-9 && s.tip.z == s.base.z);
    CHECK(s.tip.z > 2 && s.tip.z < 20);
  }
  // crossed: a bar at the lowest and the highest level, and the two diagonals of every gap
  o.cross = true;
  b = makeBraces(none, two, o);
  CHECK(b.size() == 2 + 2 * 3);
  int diagonals = 0;
  for (const Support& s : b) diagonals += s.tip.z != s.base.z;
  CHECK(diagonals == 6);
  // far apart, or too short to hold a bar: none
  CHECK(makeBraces(none, {testPillar(0, 0, 20), testPillar(30, 0, 20)}, o).empty());
  CHECK(makeBraces(none, {testPillar(0, 0, 3), testPillar(6, 0, 3)}, o).empty());
  // a third column between them is in the way of the long bar, which is left out; the short ones stay
  const std::vector<Support> three = {testPillar(0, 0, 20), testPillar(5, 0.1, 20), testPillar(10, 0, 20)};
  o.neighbours = 2;
  b = makeBraces(none, three, o);
  bool longBar = false;
  for (const Support& s : b) longBar |= std::fabs(s.tip.x - s.base.x) > 9;
  CHECK(!b.empty() && !longBar);
  // a wall between the columns stops the bars
  Mesh wall = Mesh::makeBox(1, 20, 30);
  wall.translate({3, 0, 0});
  CHECK(makeBraces(wall, two, o).empty());
  // supports standing on the model get none
  Support onModel = testPillar(3, 3, 20);
  onModel.onModel = true;
  CHECK(makeBraces(none, {testPillar(0, 0, 20), onModel}, o).empty());
  // the bars are part of the supports' mesh
  std::vector<Support> all = two;
  const std::vector<Support> bars = makeBraces(none, two, o);
  all.insert(all.end(), bars.begin(), bars.end());
  CHECK(supportMesh(all).volume() > supportMesh(two).volume());
}

TEST(braces_as_people_put_them_xs_up_the_column) {
  const Mesh none;
  // Олежка's braces: Xs 5 mm high, 2.5 mm apart, from over the base cone up the column, the last one ending at its
  // top; no level bars
  const std::vector<Support> b = makeBraces(none, {testPillar(0, 0, 20), testPillar(2, 0, 20)}, olegBraces());
  CHECK(b.size() == 6);
  std::vector<double> lows;
  double top = 0;
  for (const Support& s : b) {
    CHECK(std::fabs(s.tip.z - s.base.z) > 1 && s.size.columnD == 0.5);
    lows.push_back(std::min(s.tip.z, s.base.z));
    top = std::max({top, s.tip.z, s.base.z});
  }
  std::sort(lows.begin(), lows.end());
  CHECK(std::fabs(lows[2] - lows[0] - 7.5) < 1e-9 && top > 19);
  // made anew when the model is lifted (the columns 2 mm taller), they keep that gap: still two Xs and the top one
  std::vector<Support> all = {testPillar(0, 0, 20), testPillar(2, 0, 20)};
  all.insert(all.end(), b.begin(), b.end());
  size_t bars = 0;
  for (const Support& s : liftSupports(none, all, 2)) bars += s.brace;
  CHECK(bars == 6);
}

// The tips stand square to the model: along the normal on a face, between the two faces on an edge; a contact on a
// face lies on it whole.
TEST(oleg_tips_stand_square_to_the_model) {
  constexpr double kDegree = 3.14159265358979 / 180;
  Placement turn;
  turn.rotationDeg = {0, 45, 0};  // a box on its edge: the two faces look down at 45 degrees, the island is the edge
  Mesh box = Mesh::makeBox(10, 10, 10).placed(turn);
  box.translate({0, 0, 8 - box.bounds().mn.z});
  const SupportCatalog cat = defaultSupportCatalog();
  int onEdge = 0, onFace = 0;
  for (const Support& s : autoSupport(box, *cat.preset("oleg"), cat, 0.05)) {
    if (s.brace) continue;
    const Vec3 d = (s.tipJoin - s.tip) * (1 / length(s.tipJoin - s.tip));
    const double fromDown = std::acos(std::clamp(-d.z, -1.0, 1.0)) / kDegree;
    if (s.kind == SupportKind::Island) {
      ++onEdge;
      CHECK(fromDown < 15);
    } else if (s.kind == SupportKind::Overhang) {
      ++onFace;
      CHECK(std::fabs(fromDown - 45) < 1);
      const double fromEdge = std::min((s.tip.z - 8) * std::sqrt(2.0), 5 - std::fabs(s.tip.y));
      CHECK(fromEdge > s.size.contactD / 2 - 1e-3);
    }
  }
  CHECK(onEdge > 0 && onFace > 0);
}

TEST(oleg_contacts_keep_off_the_edges) {
  Mesh plate = Mesh::makeBox(20, 12, 4);  // a flat underside: the islands are found at its rim
  plate.translate({0, 0, 8});
  const SupportCatalog cat = defaultSupportCatalog();
  int n = 0;
  for (const Support& s : autoSupport(plate, *cat.preset("oleg"), cat, 0.05)) {
    if (s.brace || s.kind == SupportKind::Stabilization) continue;
    ++n;
    const double fromEdge = std::min(10 - std::fabs(s.tip.x), 6 - std::fabs(s.tip.y));
    CHECK(std::fabs(s.tip.z - 8) < 1e-6);
    CHECK(fromEdge > s.size.contactD / 2 + 0.27);  // 0.3 mm of solid beside the contact (the ring checked has 8 points)
  }
  CHECK(n > 0);
}

TEST(near_supports_join_onto_a_lower_column) {
  // a floor far below, so the model is not in the way
  Mesh floor = Mesh::makeBox(40, 40, 1);
  floor.translate({0, 0, 30});
  std::vector<Support> sup = {testPillar(0, 0, 10), testPillar(0.8, 0, 10.3), testPillar(10, 0, 12)};
  CHECK(joinNearSupports(floor, sup, kOlegJoinTips, kOlegJoinAngle) == 1);
  // the higher of the two near ones leans onto the lower one's axis, at the angle, under its tip
  const Support& j = sup[1];
  CHECK(j.joined && !sup[0].joined && !sup[2].joined);
  CHECK(std::fabs(j.base.x) < 1e-9 && std::fabs(j.base.y) < 1e-9 && j.base.z < sup[0].knee.z);
  const double angle = std::atan2(std::hypot(j.tipJoin.x - j.base.x, j.tipJoin.y - j.base.y), j.tipJoin.z - j.base.z) * 180 / 3.14159265358979323846;
  CHECK(std::fabs(angle - kOlegJoinAngle) < 1e-6);
  // a pillar carries one: a third near one is left standing; none at all past the distance
  std::vector<Support> three = {testPillar(0, 0, 10), testPillar(0.8, 0, 10.3), testPillar(-0.8, 0, 10.5)};
  CHECK(joinNearSupports(floor, three, kOlegJoinTips, kOlegJoinAngle) == 1);
  std::vector<Support> far = {testPillar(0, 0, 10), testPillar(3, 0, 10.3)};
  CHECK(joinNearSupports(floor, far, kOlegJoinTips, kOlegJoinAngle) == 0);
  // the slanted part would go through the model: no join
  Mesh wall = Mesh::makeBox(0.2, 4, 20);
  wall.translate({0.4, 0, 0.5});
  std::vector<Support> blocked = {testPillar(0, 0, 10), testPillar(0.8, 0, 10.3)};
  CHECK(joinNearSupports(wall, blocked, kOlegJoinTips, kOlegJoinAngle) == 0);
}

// Auto-orientation: the measures of a box, the turn between two directions, a rod that stands best as it stands and a
// plate lying flat that is better turned (and, turned, stays).
TEST(mesh_auto_orientation_turns_a_flat_plate) {
  const OrientScore s = orientScore(Mesh::makeBox(10, 10, 10), {0, 0, 1}, 40);
  CHECK(std::fabs(s.supportArea - 100) < 1e-6 && std::fabs(s.maxSection - 100) < 1e-6 && std::fabs(s.height - 10) < 1e-9);
  const OrientScore corner = orientScore(Mesh::makeBox(10, 10, 10), {1, 1, 1}, 40);
  CHECK(std::fabs(corner.height - std::sqrt(300.0)) < 1e-9 && corner.supportArea > 4);
  for (Vec3 f : {Vec3{0, 0, 1}, Vec3{0, 0, -1}, Vec3{1, 2, 3}, Vec3{0.3, -0.2, -0.9}}) {
    f = f * (1 / length(f));
    const Mat3 r = rotationBetween(f, {0, 0, 1});
    const Vec3 g = r.apply(f), q = r.apply({0.5, -1, 2});
    CHECK(std::fabs(g.x) < 1e-9 && std::fabs(g.y) < 1e-9 && std::fabs(g.z - 1) < 1e-9);
    CHECK(std::fabs(length(q) - length(Vec3{0.5, -1, 2})) < 1e-9);
    CHECK(std::fabs(r.determinant() - 1) < 1e-9);
  }
  CHECK(!autoOrient(Mesh::makeBox(2, 2, 30)).turned);
  const Mesh plate = Mesh::makeBox(40, 40, 1);
  const OrientResult r = autoOrient(plate);
  CHECK(r.turned && r.after.maxSection < r.before.maxSection / 4 && r.after.supportArea < r.before.supportArea / 4);
  Mesh turned = plate;
  turned.transform(r.rotation);
  const OrientScore t = orientScore(turned, {0, 0, 1}, 40);
  CHECK(std::fabs(t.height - r.after.height) < 1e-6 && std::fabs(t.maxSection - r.after.maxSection) < 1e-6);
  CHECK(!autoOrient(turned).turned);
  std::atomic<bool> stop{true};
  CHECK(!autoOrient(plate, {}, &stop).turned);
}

TEST(raft_covers_the_bases_and_the_footprint) {
  const std::vector<Support> two = {testPillar(0, 0, 20), testPillar(10, 0, 20)};
  RaftOptions o;
  o.thickness = 1.5;
  o.margin = 3;
  Mesh r = makeRaft(two, {}, o);
  CHECK(!r.empty());
  const Box b = r.bounds();
  const double reach = 5.5 / 2 + 3;  // base disc radius and margin
  CHECK(std::fabs(b.mn.z) < 1e-9 && std::fabs(b.mx.z - 1.5) < 1e-9);
  CHECK(std::fabs(b.mn.x + reach) < 0.1 && std::fabs(b.mx.x - 10 - reach) < 0.1);
  CHECK(std::fabs(b.mn.y + reach) < 0.1 && std::fabs(b.mx.y - reach) < 0.1);
  CHECK(r.volume() > 0.8 * b.size().x * b.size().y * 1.5 && r.volume() < b.size().x * b.size().y * 1.5);
  // the footprint of the model widens it
  const Mesh w = makeRaft(two, {{-8, -6}, {18, -6}, {18, 6}, {-8, 6}}, o);
  CHECK(w.bounds().mn.x < b.mn.x - 4 && w.bounds().mx.y > b.mx.y + 2);
  // nothing stands on the plate: no raft; supports on the model do not count
  Support onModel = testPillar(0, 0, 20);
  onModel.onModel = true;
  CHECK(makeRaft({onModel}, {{0, 0}, {5, 0}, {0, 5}}, o).empty() && makeRaft({}, {}, o).empty());
  CHECK(makeRaft(two, {}, RaftOptions{0, 3}).empty());
}

TEST(supports_steep_walls_need_none) {
  // an upright cylinder on the plate: no island above the plate, no face looking down
  std::vector<Support> s;
  const SupportReport r = supportsOf(makePrimitive(PrimitiveKind::Cylinder, 10, 10, 20), s);
  CHECK(r.total() == 0 && s.empty());
}

TEST(supports_bridge_and_support_on_model) {
  // two towers joined by a slab: the underside of the slab between the towers is an overhang
  Mesh bridge = Mesh::makeBox(4, 6, 12);
  bridge.translate({-10, 0, 0});
  Mesh t2 = Mesh::makeBox(4, 6, 12);
  t2.translate({10, 0, 0});
  Mesh slab = Mesh::makeBox(24, 6, 2);
  slab.translate({0, 0, 12});
  bridge.append(t2);
  bridge.append(slab);
  std::vector<Support> s;
  SupportReport r = supportsOf(bridge, s);
  CHECK(r.made[static_cast<int>(SupportKind::Island)] + r.made[static_cast<int>(SupportKind::Overhang)] >= 5);
  for (const Support& x : s) CHECK(std::fabs(x.tip.z - 12) < 0.06 && std::fabs(x.tip.x) < 8.1);

  // a floating slab right above a wider block: the floor is out of reach, the supports stand on the block
  Mesh block = Mesh::makeBox(40, 40, 3);
  Mesh roof = Mesh::makeBox(10, 10, 2);
  roof.translate({0, 0, 10});
  block.append(roof);
  r = supportsOf(block, s);
  std::printf("    roof: %d on the model, %d pillars, %d tilted\n", r.onModel, r.pillars, r.tilted);
  CHECK(r.onModel > 0 && r.onModel == r.total());
  for (const Support& x : s) CHECK(x.onModel && std::fabs(x.base.z - 3) < 1e-6);

  // the same roof over a block just a little wider: columns from the edge lean out past the block to the plate
  Mesh narrow = Mesh::makeBox(12, 12, 3);
  narrow.append(roof);
  r = supportsOf(narrow, s);
  std::printf("    narrow block: %d on the model, %d pillars, %d tilted\n", r.onModel, r.pillars, r.tilted);
  CHECK(r.tilted > 0 && r.onModel > 0 && r.pillars == 0);
  for (const Support& x : s)
    if (!x.onModel) {
      const Vec3 lean = x.knee - x.tipJoin;
      CHECK(x.base.z == 0 && std::max(std::fabs(x.knee.x), std::fabs(x.knee.y)) > 6.9);
      CHECK(std::acos(-lean.z / length(lean)) <= 30.0 * 3.14159265358979 / 180 + 1e-9);  // >= 60 degrees with the floor
    }
}

namespace {

// The cured area of the layer through height z, in mm²; 10 pixels per mm.
double layerArea(const Mesh& m, const Mesh* cuts, double z, int aa = 1) {
  const double h = 1.0;
  const int layers = 60, layer = static_cast<int>(z);
  const MeshSlicer slicer(m, h, layers);
  std::vector<Contour> contours, cutContours;
  slicer.slice(layer, contours);
  if (cuts) MeshSlicer(*cuts, h, layers).slice(layer, cutContours);
  RasterSpec spec;
  spec.width = spec.height = 800;
  spec.pxPerMmX = spec.pxPerMmY = 10;
  spec.maxLevel = 255;
  spec.aa = aa;
  std::vector<uint8_t> img;
  const uint64_t sum = rasterizeToBitmap(contours, spec, img, cuts ? &cutContours : nullptr);
  return static_cast<double>(sum) / 255.0 / 100.0;
}

}  // namespace

TEST(check_finds_what_is_wrong) {
  CHECK(checkMesh(Mesh::makeBox(10, 10, 10)).ok());
  CHECK(checkMesh(Mesh::makeBox(10, 10, 10)).shells == 1);
  Mesh open = Mesh::makeBox(10, 10, 10);
  open.t.pop_back();
  const MeshCheck c = checkMesh(open);
  CHECK(!c.ok() && c.openEdges == 3 && c.holes == 1);
  Mesh twice = Mesh::makeBox(10, 10, 10);
  twice.t.push_back(twice.t[0]);
  CHECK(checkMesh(twice).duplicates == 1);
}

// Triangles passing through each other: two boxes pushed into each other and a fold at a shared corner cross; a box,
// two boxes side by side, neighbours along an edge and a box stored as a soup do not.
TEST(check_finds_self_intersections_but_not_touching) {
  CHECK(findSelfIntersections(Mesh::makeBox(10, 10, 10)).pairs == 0);
  Mesh pushed = Mesh::makeBox(10, 10, 10), other = Mesh::makeBox(10, 10, 10);
  other.translate({5, 3, 2});
  pushed.append(other);
  const SelfIntersections r = findSelfIntersections(pushed);
  CHECK(r.pairs > 0 && r.triangles.size() >= 4);
  CHECK(std::is_sorted(r.triangles.begin(), r.triangles.end()));
  CHECK(checkMesh(pushed).selfIntersections == -1);  // checkMesh does not look for them
  Mesh touching = Mesh::makeBox(10, 10, 10), side = Mesh::makeBox(10, 10, 10);
  side.translate({10, 0, 0});
  touching.append(side);
  CHECK(findSelfIntersections(touching).pairs == 0);
  Mesh fold;
  fold.v = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0.2, 0.2, -1}, {0.2, 0.2, 1}};
  fold.t = {{0, 1, 2}, {0, 3, 4}};
  const SelfIntersections f = findSelfIntersections(fold);
  CHECK(f.pairs == 1 && f.triangles == std::vector<uint32_t>({0, 1}));
  Mesh bent;
  bent.v = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0.5}};
  bent.t = {{0, 1, 2}, {1, 3, 2}};
  CHECK(findSelfIntersections(bent).pairs == 0);
  Mesh soup;
  const Mesh box = Mesh::makeBox(3, 3, 3);
  for (const Tri& t : box.t) {
    const uint32_t n = static_cast<uint32_t>(soup.v.size());
    soup.v.insert(soup.v.end(), {box.v[t.a], box.v[t.b], box.v[t.c]});
    soup.t.push_back({n, n + 1, n + 2});
  }
  CHECK(findSelfIntersections(soup).pairs == 0);
  std::atomic<bool> stop{true};
  CHECK(findSelfIntersections(pushed, &stop).pairs == 0);
  // the grid finds what looking at every pair finds, on small triangles strewn at random
  std::mt19937 rng(5);
  std::uniform_real_distribution<double> u(0, 10);
  Mesh strewn;
  for (int i = 0; i < 150; ++i) {
    const uint32_t n = static_cast<uint32_t>(strewn.v.size());
    const Vec3 o{u(rng), u(rng), u(rng)};
    for (int k = 0; k < 3; ++k) strewn.v.push_back({o.x + u(rng) / 4, o.y + u(rng) / 4, o.z + u(rng) / 4});
    strewn.t.push_back({n, n + 1, n + 2});
  }
  size_t every = 0;
  for (size_t i = 0; i < strewn.t.size(); ++i)
    for (size_t j = i + 1; j < strewn.t.size(); ++j) {
      Mesh two;
      for (const Tri& t : {strewn.t[i], strewn.t[j]}) {
        const uint32_t n = static_cast<uint32_t>(two.v.size());
        two.v.insert(two.v.end(), {strewn.v[t.a], strewn.v[t.b], strewn.v[t.c]});
        two.t.push_back({n, n + 1, n + 2});
      }
      every += findSelfIntersections(two).pairs;
    }
  CHECK(every > 0 && findSelfIntersections(strewn).pairs == every);
}

TEST(repair_closes_holes_and_turns_faces) {
  Mesh m = Mesh::makeBox(20, 20, 20);
  m.t.erase(m.t.begin() + 2, m.t.begin() + 4);  // a whole side is missing
  std::swap(m.t[5].b, m.t[5].c);                // a face looks the wrong way
  m.t.push_back(m.t[0]);                        // a triangle is there twice
  RepairReport rep;
  const Mesh fixed = repairMesh(m, &rep);
  CHECK(!rep.before.ok());
  CHECK(rep.after.ok());
  CHECK(rep.holesFilled == 1 && rep.facesFlipped == 1 && rep.duplicatesRemoved == 1);
  CHECK(std::fabs(fixed.volume() - 8000) < 1e-6);
}

TEST(repair_fills_a_concave_hole) {
  // an L-shaped opening in a flat top: a fan from its middle would fold over itself
  const std::vector<Vec2> ring = {{0, 0}, {20, 0}, {20, 10}, {10, 10}, {10, 20}, {0, 20}};
  Mesh m;
  for (const Vec2& p : ring) m.v.push_back({p.x, p.y, 0});
  for (const Vec2& p : ring) m.v.push_back({p.x, p.y, 10});
  const uint32_t n = static_cast<uint32_t>(ring.size());
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t j = (i + 1) % n;
    m.t.push_back({i, j, j + n});
    m.t.push_back({i, j + n, i + n});
  }
  m.t.push_back({0, 2, 1});
  m.t.push_back({0, 3, 2});
  m.t.push_back({0, 5, 3});
  m.t.push_back({3, 5, 4});
  RepairReport rep;
  const Mesh fixed = repairMesh(m, &rep);
  CHECK(rep.holesFilled == 1 && rep.after.ok());
  CHECK(std::fabs(fixed.volume() - 3000) < 1e-6);
}

TEST(repair_turns_inside_out_parts_but_keeps_cavities) {
  Mesh inverted = Mesh::makeBox(10, 10, 10);
  inverted.flipWinding();
  RepairReport rep;
  CHECK(std::fabs(repairMesh(inverted, &rep).volume() - 1000) < 1e-6);
  CHECK(rep.shellsTurned == 1);

  Mesh cavity = Mesh::makeBox(10, 10, 10);
  cavity.flipWinding();
  cavity.translate({0, 0, 5});
  Mesh hollow = Mesh::makeBox(20, 20, 20);
  hollow.append(cavity);
  RepairReport rep2;
  CHECK(std::fabs(repairMesh(hollow, &rep2).volume() - 7000) < 1e-6);
  CHECK(rep2.shellsTurned == 0);
}

TEST(repair_does_only_what_is_asked) {
  Mesh inner = Mesh::makeBox(4, 4, 4);
  inner.translate({0, 0, 8});
  Mesh m = Mesh::makeBox(20, 20, 20);
  m.append(inner);
  CHECK(checkMesh(m).excessShells == 1 && checkMesh(m).shells == 2);

  RepairOptions shellsOnly;
  shellsOnly.orient = shellsOnly.closeHoles = false;
  shellsOnly.removeExcess = true;
  RepairReport rep;
  const Mesh cleaned = repairMesh(m, &rep, shellsOnly);
  CHECK(rep.shellsRemoved == 1 && rep.after.shells == 1 && rep.after.excessShells == 0);
  CHECK(std::fabs(cleaned.volume() - 8000) < 1e-6);

  // a part only partly inside stays: it adds to the print
  Mesh poking = Mesh::makeBox(4, 4, 30);
  Mesh both = Mesh::makeBox(20, 20, 20);
  both.append(poking);
  CHECK(checkMesh(both).excessShells == 0);

  Mesh open = Mesh::makeBox(20, 20, 20);
  open.t.pop_back();
  RepairOptions orientOnly;
  orientOnly.closeHoles = false;
  RepairReport rep2;
  repairMesh(open, &rep2, orientOnly);
  CHECK(rep2.holesFilled == 0 && rep2.after.holes == 1);
}

TEST(repair_stitches_cracks_and_removes_dust) {
  // the top of a box comes apart by 0.02 mm: its four vertices are copies, moved a little
  Mesh m = Mesh::makeBox(10, 10, 10);
  constexpr uint32_t kUnset = 0xFFFFFFFFu;
  std::vector<uint32_t> copyOf(m.v.size(), kUnset);
  for (Tri& t : m.t) {
    const bool top = m.v[t.a].z > 5 && m.v[t.b].z > 5 && m.v[t.c].z > 5;
    if (!top) continue;
    for (uint32_t* idx : {&t.a, &t.b, &t.c}) {
      if (copyOf[*idx] == kUnset) {
        copyOf[*idx] = static_cast<uint32_t>(m.v.size());
        m.v.push_back(m.v[*idx] + Vec3{0.02, 0.01, 0});
      }
      *idx = copyOf[*idx];
    }
  }
  CHECK(checkMesh(m).holes > 0);
  RepairOptions o;
  o.stitch = 0.05;
  RepairReport rep;
  const Mesh sewn = repairMesh(m, &rep, o);
  std::printf("    stitched %d vertices, %d holes filled, volume %.3f\n", rep.verticesStitched, rep.holesFilled, sewn.volume());
  CHECK(rep.verticesStitched == 4 && rep.holesFilled == 0 && rep.after.ok() && rep.after.shells == 1);
  CHECK(std::fabs(sewn.volume() - 1000) < 1);
  // a crack wider than asked stays a crack, for the holes to be closed
  RepairOptions narrow = o;
  narrow.stitch = 0.01;
  RepairReport rep2;
  repairMesh(m, &rep2, narrow);
  CHECK(rep2.verticesStitched == 0 && rep2.holesFilled > 0);

  // dust: a speck far from the box is removed, the box stays; a lone speck is kept
  Mesh dusty = Mesh::makeBox(10, 10, 10);
  Mesh speck = Mesh::makeBox(0.3, 0.3, 0.3);
  speck.translate({20, 0, 0});
  dusty.append(speck);
  RepairOptions clean;
  clean.minPartSize = 1;
  RepairReport rep3;
  const Mesh cleaned = repairMesh(dusty, &rep3, clean);
  CHECK(rep3.partsRemoved == 1 && rep3.after.shells == 1 && std::fabs(cleaned.volume() - 1000) < 1e-6);
  CHECK(cleaned.v.size() == 8);  // the vertices of the speck went with it
  RepairReport rep4;
  CHECK(repairMesh(speck, &rep4, clean).t.size() == 12 && rep4.partsRemoved == 0);
}

TEST(hollow_box_has_the_asked_wall) {
  const Mesh box = Mesh::makeBox(20, 20, 20);
  HollowOptions o;
  o.wall = 2;
  HollowReport rep;
  const Mesh shell = hollowShell(box, o, &rep);
  CHECK(rep.cavities == 1);
  CHECK(std::fabs(rep.cavityVolume - 4096) < 4096 * 0.02);
  CHECK(shell.volume() < 0);  // it faces into the cavity
  const MeshCheck c = checkMesh(shell);
  CHECK(c.openEdges == 0 && c.badEdges == 0 && c.flippedEdges == 0);

  Mesh all = box;
  all.append(shell);
  CHECK(std::fabs(layerArea(all, nullptr, 0.5) - 400) < 4);  // the floor is solid
  CHECK(std::fabs(layerArea(all, nullptr, 10.5) - 144) < 144 * 0.05);  // a ring, 2 mm wide
  CHECK(std::fabs(layerArea(all, nullptr, 19.5) - 400) < 4);  // the roof too
}

TEST(hollow_sphere_matches_the_formula) {
  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 40, 40, 40);
  HollowOptions o;
  o.wall = 3;
  HollowReport rep;
  const Mesh shell = hollowShell(ball, o, &rep);
  const double expected = 4.0 / 3.0 * 3.14159265358979 * 17 * 17 * 17;
  CHECK(rep.cavities == 1);
  CHECK(std::fabs(rep.cavityVolume - expected) < expected * 0.03);
  CHECK(checkMesh(shell).openEdges == 0);
}

TEST(hollow_needs_room_for_a_cavity) {
  HollowOptions o;
  o.wall = 2;
  HollowReport rep;
  CHECK(hollowShell(Mesh::makeBox(3, 3, 3), o, &rep).empty());
  CHECK(rep.cavities == 0);
}

TEST(hollow_grid_stays_within_its_limit) {
  HollowOptions o;
  o.wall = 1;
  o.maxCells = 100000;
  HollowReport rep;
  const Mesh shell = hollowShell(Mesh::makeBox(100, 100, 100), o, &rep);
  CHECK(rep.voxel > 1.0 / 3.0);
  CHECK(checkMesh(shell).openEdges == 0);
  CHECK(rep.cavities == 1);
}

TEST(infill_stands_in_the_cavity_and_grows_into_the_wall) {
  const Mesh box = Mesh::makeBox(30, 30, 30);
  HollowOptions o;
  o.wall = 2;
  HollowReport plain;
  hollowShell(box, o, &plain);
  CHECK(plain.cavities == 1 && plain.infillThickness == 0);
  const double ring = 900 - 26 * 26;
  for (InfillKind kind : {InfillKind::Braced, InfillKind::Cubic, InfillKind::Posts}) {
    o.infill = kind;
    o.infillCell = 8;
    o.infillThickness = 1.2;
    HollowReport rep;
    const Mesh shell = hollowShell(box, o, &rep);
    CHECK(rep.cavities == 1);  // one open space: the resin drains from all of it
    CHECK(rep.infillPockets == 0);
    CHECK(std::fabs(rep.infillThickness - 1.2) < 1e-9);
    CHECK(kind == InfillKind::Posts ? rep.infillBraceThickness == 0 : std::fabs(rep.infillBraceThickness - 1.2) < 1e-9);
    CHECK(rep.voxel <= 0.4 + 1e-9);  // three grid cells across a rod
    CHECK(shell.volume() < 0);
    const MeshCheck c = checkMesh(shell);
    CHECK(c.openEdges == 0 && c.badEdges == 0 && c.flippedEdges == 0);
    // the rods take a part of the cavity, not all of it (nine posts alone take about 1.5 %)
    CHECK(rep.cavityVolume < plain.cavityVolume * (kind == InfillKind::Posts ? 0.995 : 0.985));
    CHECK(rep.cavityVolume > plain.cavityVolume * 0.8);

    Mesh all = box;
    all.append(shell);
    CHECK(std::fabs(layerArea(all, nullptr, 0.5) - 900) < 9);  // the floor stays solid
    const double mid = layerArea(all, nullptr, 19.2);  // between the level rods of the cubic lattice
    CHECK(mid > ring + 5);                 // the posts and braces cross the layer
    CHECK(mid < ring + 0.25 * 26 * 26);    // and leave most of it open
    // every part of the lattice rests on what is below it: no layer of it starts in the air
    IslandSearch is;
    is.pixel = 0.1;
    is.minArea = 0.05;
    CHECK(findLayerIslands(all, 0.1, is).empty());
  }
}

TEST(infill_rods_grow_with_a_coarse_grid) {
  HollowOptions o;
  o.wall = 2;
  o.maxCells = 200000;
  o.infill = InfillKind::Braced;
  o.infillCell = 10;
  o.infillThickness = 0.8;
  HollowReport rep;
  const Mesh shell = hollowShell(Mesh::makeBox(60, 60, 60), o, &rep);
  CHECK(rep.voxel > 0.8);
  CHECK(rep.infillThickness >= 2.5 * rep.voxel - 1e-9);  // not thinner than the grid can hold
  CHECK(rep.infillBraceThickness >= 2.5 * rep.voxel - 1e-9);
  CHECK(rep.cavities == 1);
  CHECK(checkMesh(shell).openEdges == 0);
}

TEST(infill_takes_its_height_step_and_brace_thickness) {
  const Mesh box = Mesh::makeBox(30, 30, 30);
  HollowOptions o;
  o.wall = 2;
  o.infill = InfillKind::Braced;
  o.infillCell = 8;
  o.infillThickness = 1.2;
  HollowReport even;
  hollowShell(box, o, &even);
  // braces lower than 45 degrees are not made: a height step under the cell gives the 45 degree lattice
  o.infillCellZ = 4;
  HollowReport low;
  hollowShell(box, o, &low);
  CHECK(std::fabs(low.cavityVolume - even.cavityVolume) < 1e-6);
  IslandSearch is;
  is.pixel = 0.1;
  is.minArea = 0.05;
  for (InfillKind kind : {InfillKind::Braced, InfillKind::Cubic}) {
    o.infill = kind;
    o.infillCellZ = 12;  // steeper braces, fewer level rods
    o.infillBraceThickness = 0.8;
    HollowReport thin;
    const Mesh shell = hollowShell(box, o, &thin);
    CHECK(thin.cavities == 1);
    CHECK(thin.infillPockets == 0);
    CHECK(std::fabs(thin.infillThickness - 1.2) < 1e-9);
    CHECK(std::fabs(thin.infillBraceThickness - 0.8) < 1e-9);
    CHECK(checkMesh(shell).openEdges == 0);
    o.infillBraceThickness = 1.2;
    HollowReport thick;
    hollowShell(box, o, &thick);
    CHECK(thin.cavityVolume > thick.cavityVolume);  // thinner braces leave more of the cavity open
    Mesh all = box;
    all.append(shell);
    CHECK(findLayerIslands(all, 0.1, is).empty());  // still nothing of the lattice starts in the air
    o.infillBraceThickness = 0;
    o.infillCellZ = 0;
  }
}

TEST(infill_presets_are_found_again) {
  HollowOptions o;
  CHECK(infillPresetOf(o) == InfillPreset::Medium);  // the defaults are the medium lattice
  for (InfillPreset p : {InfillPreset::Light, InfillPreset::Medium, InfillPreset::Strong}) {
    applyInfillPreset(o, p);
    CHECK(infillPresetOf(o) == p);
  }
  o.infillCellZ = 9;
  CHECK(infillPresetOf(o) == InfillPreset::Custom);
  const HollowOptions before = o;
  applyInfillPreset(o, InfillPreset::Custom);  // leaves the steps and rods as they are
  CHECK(o.infillCell == before.infillCell && o.infillCellZ == before.infillCellZ);
  CHECK(o.infillThickness == before.infillThickness && o.infillBraceThickness == before.infillBraceThickness);
}

TEST(hole_is_cut_out_of_the_layers) {
  const Mesh box = Mesh::makeBox(20, 20, 20);
  DrainHole hole;
  hole.center = {0, 0, 20};
  hole.axis = {0, 0, -1};
  hole.radius = 3;
  hole.depth = 5;
  const Mesh cutter = holeCutter(hole);
  CHECK(checkMesh(cutter).ok());
  CHECK(cutter.volume() > 0);
  const double circle = 3.14159265358979 * 9;
  for (int aa : {1, 8}) {
    CHECK(std::fabs(layerArea(box, &cutter, 18.5, aa) - (400 - circle)) < 1.0);
    CHECK(std::fabs(layerArea(box, &cutter, 10.5, aa) - 400) < 1.0);  // deeper than the hole
  }
}

TEST(hole_opens_the_wall_and_does_not_fill_the_cavity) {
  const Mesh box = Mesh::makeBox(20, 20, 20);
  HollowOptions o;
  o.wall = 2;
  Mesh all = box;
  all.append(hollowShell(box, o));
  DrainHole hole;
  hole.center = {0, 0, 20};
  hole.axis = {0, 0, -1};
  hole.radius = 3;
  hole.depth = 8;  // through the roof and on into the cavity
  const Mesh cutter = holeCutter(hole);
  const double circle = 3.14159265358979 * 9;
  CHECK(std::fabs(layerArea(all, &cutter, 19.5) - (400 - circle)) < 2.0);
  CHECK(std::fabs(layerArea(all, &cutter, 15.5) - 144) < 144 * 0.05);
}

namespace {

// A closed lumpy ball, dense enough for the stages to really use threads (rows * rows * 4 triangles).
Mesh denseBall(int rows) {
  constexpr double kPi = 3.14159265358979323846;
  const int cols = rows * 2;
  Mesh m;
  auto at = [](double th, double ph) {
    const double r = 20 * (1 + 0.1 * std::sin(7 * th) * std::cos(9 * ph));
    return Vec3{r * std::sin(th) * std::cos(ph), r * std::sin(th) * std::sin(ph), r * std::cos(th) + 30};
  };
  m.v.push_back(at(0, 0));
  for (int i = 1; i < rows; ++i)
    for (int j = 0; j < cols; ++j) m.v.push_back(at(kPi * i / rows, 2 * kPi * j / cols));
  m.v.push_back(at(kPi, 0));
  const uint32_t bottom = static_cast<uint32_t>(m.v.size() - 1);
  auto id = [&](int i, int j) { return 1 + static_cast<uint32_t>((i - 1) * cols + (j % cols)); };
  for (int j = 0; j < cols; ++j) {
    m.t.push_back({0, id(1, j), id(1, j + 1)});
    m.t.push_back({bottom, id(rows - 1, j + 1), id(rows - 1, j)});
  }
  for (int i = 1; i + 1 < rows; ++i)
    for (int j = 0; j < cols; ++j) {
      m.t.push_back({id(i, j), id(i + 1, j), id(i + 1, j + 1)});
      m.t.push_back({id(i, j), id(i + 1, j + 1), id(i, j + 1)});
    }
  return m;
}

// Runs f with one thread and with eight, for a comparison of the two results.
template <typename F>
auto oneAndEight(F&& f) {
  setMaxThreads(1);
  auto one = f();
  setMaxThreads(8);
  auto eight = f();
  setMaxThreads(0);
  return std::make_pair(std::move(one), std::move(eight));
}

}  // namespace

TEST(parallel_helpers_cover_everything) {
  setMaxThreads(8);
  std::vector<int> seen(1000000, 0);
  parallelFor(seen.size(), 1000, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) ++seen[i];
  });
  CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));

  std::vector<uint32_t> values(1000000);
  uint32_t x = 12345;
  for (uint32_t& v : values) v = x = x * 1664525u + 1013904223u;
  std::vector<uint32_t> expected = values;
  std::sort(expected.begin(), expected.end());
  parallelSort(values, [](uint32_t a, uint32_t b) { return a < b; });
  CHECK(values == expected);

  bool thrown = false;
  try {
    runWorkers(4, [](int w) {
      if (w == 2) throw 7;
    });
  } catch (int) {
    thrown = true;
  }
  CHECK(thrown);
  setMaxThreads(0);
}

TEST(preview_weld_and_volume_give_the_same_on_any_number_of_threads) {
  const Mesh m = denseBall(150);
  const auto pic = oneAndEight([&] { return renderPreview565(m, 290); });
  CHECK(pic.first == pic.second);
  std::vector<Vec3> soup;
  for (const Tri& t : m.t)
    for (uint32_t i : {t.a, t.b, t.c}) soup.push_back(m.v[i]);
  const auto welded = oneAndEight([&] {
    const Mesh w = Mesh::fromSoup(soup);
    return std::make_pair(w.v.size(), w.t.size());
  });
  CHECK(welded.first == welded.second && welded.first.first == m.v.size());
  const auto vol = oneAndEight([&] { return m.volume(); });
  CHECK(vol.first == vol.second);
}

TEST(repair_gives_the_same_on_any_number_of_threads) {
  Mesh m = denseBall(150);
  m.t.erase(m.t.begin() + 1000, m.t.begin() + 1003);
  std::swap(m.t[5000].b, m.t[5000].c);
  const auto r = oneAndEight([&] { return repairMesh(m); });
  CHECK(checkMesh(r.first).ok());
  CHECK(r.first.t.size() == r.second.t.size() && r.first.v.size() == r.second.v.size());
  bool same = r.first.t.size() == r.second.t.size();
  for (size_t i = 0; same && i < r.first.t.size(); ++i)
    same = r.first.t[i].a == r.second.t[i].a && r.first.t[i].b == r.second.t[i].b && r.first.t[i].c == r.second.t[i].c;
  CHECK(same);
}

TEST(wrap_closes_narrow_gaps_and_fills_what_lies_inside) {
  auto box = [](double x0, double y0, double z0, double sx, double sy, double sz) {
    Mesh b = Mesh::makeBox(sx, sy, sz);
    const Box bb = b.bounds();
    b.translate({x0 - bb.mn.x, y0 - bb.mn.y, z0 - bb.mn.z});
    return b;
  };
  // two halves with a slit of 0.4 mm between them, a part wholly inside the first and a cavity in the second
  Mesh m = box(0, 0, 0, 10, 20, 20);
  m.append(box(10.4, 0, 0, 10, 20, 20));
  m.append(box(3, 5, 5, 3, 3, 3));
  Mesh cavity = box(13, 5, 5, 4, 4, 4);
  cavity.flipWinding();
  m.append(cavity);
  WrapOptions o;
  o.gap = 1;
  WrapReport rep;
  const Mesh w = wrapMesh(m, o, &rep);
  const MeshCheck c = checkMesh(w);
  const Box b = w.bounds();
  std::printf("    wrap: %zu triangles, cell %.3f mm, gap %.2f mm, volume %.1f of %.1f, x %.3f..%.3f, z %.3f..%.3f\n",
              w.t.size(), rep.voxel, rep.gap, w.volume(), 20.4 * 20 * 20, b.mn.x, b.mx.x, b.mn.z, b.mx.z);
  CHECK(c.ok() && c.shells == 1 && c.holes == 0);
  CHECK(std::fabs(w.volume() - 20.4 * 20 * 20) < 0.02 * 20.4 * 20 * 20);
  CHECK(std::fabs(rep.gap - 1) < 1e-9 && std::fabs(rep.voxel - 0.25) < 1e-9);
  // the faces stay where they were, within a cell
  CHECK(std::fabs(b.mn.x) < rep.voxel && std::fabs(b.mx.x - 20.4) < rep.voxel);
  CHECK(std::fabs(b.mn.z) < rep.voxel && std::fabs(b.mx.z - 20) < rep.voxel);
  // a slit wider than the gap stays open: two parts
  Mesh apart = box(0, 0, 0, 10, 20, 20);
  apart.append(box(13, 0, 0, 10, 20, 20));
  CHECK(checkMesh(wrapMesh(apart, o)).shells == 2);
  // a box with a face missing: the hole is closed first, else the outside would come in and leave nothing
  Mesh open = Mesh::makeBox(20, 20, 20);
  open.t.erase(open.t.begin(), open.t.begin() + 2);
  WrapReport closed;
  const Mesh whole = wrapMesh(open, o, &closed);
  CHECK(closed.holesFilled == 1 && checkMesh(whole).shells == 1 && std::fabs(whole.volume() - 8000) < 0.02 * 8000);
  WrapOptions asIs = o;
  asIs.closeHoles = false;
  CHECK(wrapMesh(open, asIs).volume() < 0.01 * 8000);  // only the rounded inner corners of its walls
  // a coarse grid closes wider gaps than asked
  WrapOptions coarse = o;
  coarse.maxCells = 20000;
  WrapReport big;
  CHECK(checkMesh(wrapMesh(m, coarse, &big)).shells == 1 && big.voxel > 0.25 && big.gap >= 2 * big.voxel - 1e-9);
}

TEST(hollow_gives_the_same_on_any_number_of_threads) {
  const Mesh m = denseBall(150);
  HollowOptions o;
  o.wall = 2;
  o.voxel = 0.25;
  const auto r = oneAndEight([&] { return hollowShell(m, o); });
  CHECK(!r.first.empty());
  CHECK(r.first.t.size() == r.second.t.size() && r.first.v.size() == r.second.v.size());
  // the very same mesh, also split unevenly (three bands): a CI machine with other cores once got another one
  setMaxThreads(3);
  const Mesh three = hollowShell(m, o);
  setMaxThreads(0);
  auto same = [](const Mesh& a, const Mesh& b) {
    if (a.v.size() != b.v.size() || a.t.size() != b.t.size()) return false;
    for (size_t i = 0; i < a.v.size(); ++i)
      if (a.v[i].x != b.v[i].x || a.v[i].y != b.v[i].y || a.v[i].z != b.v[i].z) return false;
    for (size_t i = 0; i < a.t.size(); ++i)
      if (a.t[i].a != b.t[i].a || a.t[i].b != b.t[i].b || a.t[i].c != b.t[i].c) return false;
    return true;
  };
  CHECK(same(r.first, r.second) && same(r.first, three));
  const MeshCheck c = checkMesh(r.second);
  CHECK(c.openEdges == 0 && c.badEdges == 0 && c.flippedEdges == 0);
  CHECK(std::fabs(r.first.volume() - r.second.volume()) < std::fabs(r.first.volume()) * 1e-6);
}

TEST(infill_gives_the_same_on_any_number_of_threads) {
  const Mesh box = Mesh::makeBox(30, 30, 30);
  HollowOptions o;
  o.wall = 2;
  o.infill = InfillKind::Braced;
  const auto r = oneAndEight([&] { return hollowShell(box, o); });
  CHECK(!r.first.empty());
  bool same = r.first.v.size() == r.second.v.size() && r.first.t.size() == r.second.t.size();
  for (size_t i = 0; same && i < r.first.v.size(); ++i)
    same = r.first.v[i].x == r.second.v[i].x && r.first.v[i].y == r.second.v[i].y && r.first.v[i].z == r.second.v[i].z;
  CHECK(same);
}

TEST(supports_give_the_same_on_any_number_of_threads) {
  const Mesh m = denseBall(150);
  const SupportCatalog cat = defaultSupportCatalog();
  const AutoSupportPreset preset = cat.presets.front();
  const auto r = oneAndEight([&] { return autoSupport(m, preset, cat, 0.25); });
  CHECK(!r.first.empty());
  CHECK(r.first.size() == r.second.size());
  bool same = r.first.size() == r.second.size();
  for (size_t i = 0; same && i < r.first.size(); ++i)
    same = r.first[i].tip.x == r.second[i].tip.x && r.first[i].tip.y == r.second[i].tip.y &&
           r.first[i].tip.z == r.second[i].tip.z && r.first[i].knee.x == r.second[i].knee.x &&
           r.first[i].knee.y == r.second[i].knee.y && r.first[i].base.z == r.second[i].base.z;
  CHECK(same);
}

TEST(cut_box_gives_two_closed_parts_with_the_right_volumes) {
  const Mesh box = Mesh::makeBox(20, 20, 20);
  const CutResult r = cutMesh(box, {0, 0, 7}, {0, 0, 1});
  CHECK(r.capLoops == 1);
  CHECK(std::fabs(r.above.volume() - 20 * 20 * 13) < 1e-6);
  CHECK(std::fabs(r.below.volume() - 20 * 20 * 7) < 1e-6);
  for (const Mesh* m : {&r.above, &r.below}) {
    const MeshCheck c = checkMesh(*m);
    CHECK(c.openEdges == 0 && c.badEdges == 0 && c.flippedEdges == 0);
  }
  CHECK(std::fabs(r.above.bounds().mn.z - 7) < 1e-9 && std::fabs(r.below.bounds().mx.z - 7) < 1e-9);

  // the size of the normal does not matter: huge and tiny ones used to overflow or vanish
  for (double k : {1e200, 1e-200}) {
    const CutResult big = cutMesh(box, {0, 0, 7}, {0, 0, k});
    CHECK(std::fabs(big.above.volume() - 20 * 20 * 13) < 1e-6 && std::fabs(big.below.volume() - 20 * 20 * 7) < 1e-6);
  }
  const double nan = std::nan("");
  CHECK(cutMesh(box, {0, 0, 7}, {nan, 0, 1}).below.empty());  // no direction: the mesh comes back whole
  // a plane that misses the part leaves it whole on one side
  const CutResult miss = cutMesh(box, {0, 0, 30}, {0, 0, 1});
  CHECK(miss.above.empty() && std::fabs(miss.below.volume() - 8000) < 1e-6);
  // a plane through the middle of a face: the face is replaced by the cap
  const CutResult onFace = cutMesh(box, {0, 0, 20}, {0, 0, 1});
  CHECK(onFace.above.empty() && std::fabs(onFace.below.volume() - 8000) < 1e-6);
  CHECK(checkMesh(onFace.below).openEdges == 0);
}

TEST(cut_slanted_through_a_sphere_and_a_torus_stays_closed) {
  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 40, 40, 40);
  const CutResult r = cutMesh(ball, {3, 1, 20}, {0.3, 0.2, 1});
  CHECK(r.capLoops == 1);
  CHECK(std::fabs(r.above.volume() + r.below.volume() - ball.volume()) < 1e-6 * ball.volume());
  CHECK(checkMesh(r.above).openEdges == 0 && checkMesh(r.below).openEdges == 0);
  CHECK(checkMesh(r.above).flippedEdges == 0 && checkMesh(r.below).flippedEdges == 0);

  const Mesh ring = makePrimitive(PrimitiveKind::Torus, 40, 40, 10);
  const Box rb = ring.bounds();
  const CutResult t = cutMesh(ring, {rb.center().x, rb.center().y, rb.center().z}, {1, 0, 0});  // through the hole
  CHECK(t.capLoops == 2);
  CHECK(std::fabs(t.above.volume() + t.below.volume() - ring.volume()) < 1e-6 * ring.volume());
  CHECK(checkMesh(t.above).openEdges == 0 && checkMesh(t.below).openEdges == 0);
}

TEST(cut_through_a_hollow_part_leaves_the_cavity_open) {
  const Mesh box = Mesh::makeBox(20, 20, 20);
  HollowOptions o;
  o.wall = 2;
  Mesh hollow = box;
  hollow.append(hollowShell(box, o));
  const double volume = hollow.volume();
  const CutResult r = cutMesh(hollow, {0, 0, 10}, {0, 0, 1});
  CHECK(r.capLoops == 1);  // one ring: an outline with the outline of the cavity as its hole
  CHECK(std::fabs(r.above.volume() + r.below.volume() - volume) < 1e-6 * box.volume());
  CHECK(checkMesh(r.above).openEdges == 0 && checkMesh(r.below).openEdges == 0);
  // the cap is a ring: a layer just above the cut is the walls only
  CHECK(std::fabs(layerArea(r.above, nullptr, 10.2) - 144) < 144 * 0.05);
}

TEST(boolean_operations_on_two_boxes_give_the_right_volumes) {
  const Mesh a = Mesh::makeBox(20, 20, 20);
  Mesh b = Mesh::makeBox(20, 20, 20);
  b.translate({10, 0, 0});  // overlaps a by 10 x 20 x 20
  const Mesh u = booleanMesh(a, b, BoolOp::Union);
  const Mesh d = booleanMesh(a, b, BoolOp::Difference);
  const Mesh i = booleanMesh(a, b, BoolOp::Intersection);
  CHECK(std::fabs(u.volume() - 12000) < 1e-3);
  CHECK(std::fabs(d.volume() - 4000) < 1e-3);
  CHECK(std::fabs(i.volume() - 4000) < 1e-3);
  CHECK(std::fabs(d.bounds().mx.x - 0) < 1e-9);  // what is left of a ends where b starts
  for (const Mesh* m : {&u, &d, &i}) {
    const MeshCheck c = checkMesh(*m);
    CHECK(c.openEdges == 0 && c.badEdges == 0 && c.flippedEdges == 0);  // no cracks: the slicer can close its outlines
  }
  CHECK(std::fabs(layerArea(u, nullptr, 10) - 600) < 1);
  CHECK(std::fabs(layerArea(d, nullptr, 10) - 200) < 1);

  Mesh far = Mesh::makeBox(5, 5, 5);
  far.translate({100, 0, 0});
  CHECK(std::fabs(booleanMesh(a, far, BoolOp::Difference).volume() - 8000) < 1e-3);  // untouched
  CHECK(booleanMesh(a, far, BoolOp::Intersection).empty());
  CHECK(std::fabs(booleanMesh(a, far, BoolOp::Union).volume() - 8125) < 1e-3);
}

TEST(boolean_difference_drills_a_sphere) {
  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 40, 40, 40);
  Mesh rod = makePrimitive(PrimitiveKind::Cylinder, 10, 10, 60);
  rod.translate({0, 0, -10});  // through the whole ball, along Z
  const Mesh drilled = booleanMesh(ball, rod, BoolOp::Difference);
  CHECK(!drilled.empty());
  CHECK(drilled.volume() < ball.volume() - 1000 && drilled.volume() > ball.volume() * 0.6);
  CHECK(std::fabs(layerArea(ball, nullptr, 20) - layerArea(drilled, nullptr, 20) - 78.5) < 4);  // pi * 5^2
  BoolReport rep;
  booleanMesh(ball, rod, BoolOp::Union, &rep, 10);
  CHECK(rep.tooBig);
}

TEST(boolean_operations_on_a_box_and_a_sphere_stay_closed_and_right) {
  const Mesh box = Mesh::makeBox(30.5, 20, 20);
  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 20, 20, 20);
  const double vb = box.volume(), vs = ball.volume();
  for (double lift : {0.0, 6.0}) {  // the ball sunk into the box / poking out of its top
    Mesh s = ball;
    s.translate({0, 0, lift});
    const double inside = lift == 0 ? vs : 0;  // the ball in the box, or the part of it above z=20 cut away: unknown
    const Mesh u = booleanMesh(box, s, BoolOp::Union), d = booleanMesh(box, s, BoolOp::Difference),
               i = booleanMesh(box, s, BoolOp::Intersection);
    for (const Mesh* m : {&u, &d, &i}) {
      const MeshCheck c = checkMesh(*m);
      CHECK(c.openEdges == 0 && c.flippedEdges == 0);  // flat triangles of slivers may share an edge a third time
    }
    // the layers through the middle: the ball is a disc of radius sqrt(100 - dz^2) there
    for (int layer : {5, 10, 15}) {
      const double z = layer + 0.5, dz = z - (10 + lift), disc = 3.14159265358979 * std::max(0.0, 100 - dz * dz);
      const double both = 610;  // the box section
      const double inBox = lift == 0 || z < 20 ? disc : 0;
      CHECK(std::fabs(layerArea(i, nullptr, layer) - inBox) < 0.02 * 610);
      CHECK(std::fabs(layerArea(d, nullptr, layer) - (both - inBox)) < 0.02 * 610);
      CHECK(std::fabs(layerArea(u, nullptr, layer) - (both + disc - inBox)) < 0.02 * 610);
    }
    // inclusion-exclusion holds for any placement
    CHECK(std::fabs(u.volume() + i.volume() - vb - vs) < 0.002 * (vb + vs));
    CHECK(std::fabs(d.volume() + i.volume() - vb) < 0.002 * vb);
    if (lift == 0) CHECK(std::fabs(i.volume() - vs) < 0.002 * vs);
    (void)inside;
  }
}

TEST(damaged_model_files_are_refused_or_cleaned) {
  const Mesh box = Mesh::makeBox(10, 10, 10);
  std::string err;
  // a binary STL with padding after the triangles still reads
  const std::string path = tempPath("padded.stl");
  CHECK(saveSTL(path, box, err));
  {
    std::ofstream f(path, std::ios::binary | std::ios::app);
    f << std::string(100, '\0');
  }
  Mesh m;
  CHECK(loadSTL(path, m, err) && m.t.size() == 12);
  // NaN and absurd coordinates drop their triangles
  std::vector<Vec3> soup;
  for (const Tri& t : box.t)
    for (uint32_t i : {t.a, t.b, t.c}) soup.push_back(box.v[i]);
  soup.push_back({std::nan(""), 0, 0});
  soup.push_back({1, 1, 1});
  soup.push_back({2, 0, 1});
  soup.push_back({1e30, 0, 0});
  soup.push_back({1, 1, 1});
  soup.push_back({2, 0, 1});
  CHECK(Mesh::fromSoup(soup).t.size() == 12);
  {  // welding on many threads: one vertex per place, numbered in the order the places first come
    std::vector<Vec3> grid;
    const int g = 300;
    for (int y = 0; y < g; ++y)
      for (int x = 0; x < g; ++x) {
        const Vec3 a{x * 0.1, y * 0.1, 0}, b{a.x + 0.1, a.y, 0}, c{a.x + 0.1, a.y + 0.1, 0}, d{a.x, a.y + 0.1, 0};
        grid.insert(grid.end(), {a, b, c, a, c, d});
      }
    const Mesh w = Mesh::fromSoup(grid);
    bool same = w.t.size() * 3 == grid.size() && w.v.size() == static_cast<size_t>((g + 1) * (g + 1));
    uint32_t next = 0;
    for (size_t t = 0; same && t < w.t.size(); ++t)
      for (int k = 0; k < 3; ++k) {
        const uint32_t i = k == 0 ? w.t[t].a : k == 1 ? w.t[t].b : w.t[t].c;
        same = same && length(w.v[i] - grid[t * 3 + k]) < 1e-9 && i <= next;
        if (i == next) ++next;
      }
    CHECK(same);
  }
  // a PLY announcing a trillion elements is a broken file, not an endless loop
  const std::string ply = tempPath("bomb.ply");
  {
    std::ofstream f(ply, std::ios::binary);
    f << "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
         "element hollow 1000000000000\nend_header\n0 0 0\n1 0 0\n0 1 0\n";
  }
  CHECK(!loadPLY(ply, m, err));
  // heights that cannot be sliced are refused before any layer is made
  CHECK(MeshSlicer::layerCountFor(1e30, 0.05) <= 10000000 && MeshSlicer::layerCountFor(std::nan(""), 0.05) == 1);
  SliceJobInput in;
  in.mesh = Mesh::makeBox(10, 10, 1e6);
  in.printer = smallPrinter();
  SliceReport rep;
  CHECK(!sliceToFile(in, tempPath("tall.goo"), nullptr, &rep, err) && err.find("too tall") != std::string::npos);
}

TEST(reinforcement_points_go_on_the_steep_faces_the_overhangs_leave) {
  // a cone point down, its sides about 60 degrees from straight down: steeper than the overhangs of Default take
  // (50), within the reinforcement limit (70)
  Mesh cone = makePrimitive(PrimitiveKind::Cone, 23, 23, 20);
  for (Vec3& v : cone.v) v.z = 25 - v.z;  // apex down at z = 5
  for (Tri& t : cone.t) std::swap(t.b, t.c);
  const SupportCatalog cat = defaultSupportCatalog();
  AutoSupportPreset p = *cat.preset("asp0");
  auto count = [](const std::vector<SupportPoint>& pts, SupportKind k) {
    int n = 0;
    for (const SupportPoint& s : pts) n += s.kind == k;
    return n;
  };
  CHECK(p.secondary && !cat.preset("asp1")->secondary && !cat.preset("oleg")->secondary);  // on in Default, as in Lychee
  p.secondary = false;
  CHECK(count(findSupportPoints(cone, p, cat, 0.05), SupportKind::Reinforcement) == 0);
  p.secondary = true;
  const std::vector<SupportPoint> on = findSupportPoints(cone, p, cat, 0.05);
  const int reinforcement = count(on, SupportKind::Reinforcement);
  std::printf("    cone: %d reinforcement, %d overhangs, %d stabilization\n", reinforcement,
              count(on, SupportKind::Overhang), count(on, SupportKind::Stabilization));
  CHECK(reinforcement > 20 && count(on, SupportKind::Overhang) == 0);
  for (const SupportPoint& s : on)
    if (s.kind == SupportKind::Reinforcement) CHECK(s.size.id == "spl2");  // the whole cone over them: the large class
  for (size_t i = 0; i < on.size(); ++i)  // no two of them closer than the step
    for (size_t j = i + 1; j < on.size(); ++j)
      if (on[i].kind == SupportKind::Reinforcement && on[j].kind == SupportKind::Reinforcement)
        CHECK(length(on[i].p - on[j].p) > 1.8 - 1e-6);
  // the overhangs taking the sides as well leave the reinforcement nothing
  p.ignoreOverhangUnder = 15;
  CHECK(count(findSupportPoints(cone, p, cat, 0.05), SupportKind::Reinforcement) == 0);
}

TEST(raft_shapes_cover_the_bases_the_way_they_say) {
  std::vector<Support> ss(2);
  for (int i = 0; i < 2; ++i) {
    ss[static_cast<size_t>(i)].size.baseD = 4;
    ss[static_cast<size_t>(i)].knee = {10.0 * i, 0, 5};
    ss[static_cast<size_t>(i)].base = {10.0 * i, 0, 0};
  }
  RaftOptions o;
  o.thickness = 1;
  o.margin = 1;
  const double pi = 3.14159265358979;
  o.shape = RaftShape::Hull;  // two discs of radius 3 and what lies between them
  CHECK(std::fabs(layerArea(makeRaft(ss, {}, o), nullptr, 0.5) - (pi * 9 + 6 * 10)) < 1.5);
  o.shape = RaftShape::Discs;  // the two discs and nothing between
  CHECK(std::fabs(layerArea(makeRaft(ss, {}, o), nullptr, 0.5) - 2 * pi * 9) < 1.5);
  o.shape = RaftShape::Rect;  // 16 x 6
  CHECK(std::fabs(layerArea(makeRaft(ss, {}, o), nullptr, 0.5) - 96) < 1.5);
  ss[1].knee = {2, 0, 5};  // discs that overlap are one plate, not two
  o.shape = RaftShape::Discs;
  CHECK(layerArea(makeRaft(ss, {}, o), nullptr, 0.5) < 2 * pi * 9 - 5);
}

TEST(raft_concave_follows_the_bases_and_the_chamfer_narrows_the_top) {
  // three bases in an L: a convex raft fills the corner between them, a concave one does not
  std::vector<Support> ss(3);
  const double xy[3][2] = {{0, 0}, {20, 0}, {20, 20}};
  for (size_t i = 0; i < 3; ++i) {
    ss[i].size.baseD = 4;
    ss[i].knee = {xy[i][0], xy[i][1], 5};
    ss[i].base = {xy[i][0], xy[i][1], 0};
  }
  RaftOptions o;
  o.thickness = 1;
  o.margin = 1;
  o.shape = RaftShape::Discs;  // three discs of radius 3: about 85 mm²
  const double discs = layerArea(makeRaft(ss, {}, o), nullptr, 0.5);
  o.shape = RaftShape::Hull;  // the triangle, widened by 3 mm: about 433 mm²
  const double hull = layerArea(makeRaft(ss, {}, o), nullptr, 0.5);
  o.shape = RaftShape::Concave;  // the discs and two bands 6 mm wide between them: about 265 mm²
  const Mesh concaveMesh = makeRaft(ss, {}, o);
  const double concave = layerArea(concaveMesh, nullptr, 0.5);
  CHECK(concave > discs + 150 && concave < hull - 100);
  CHECK(concaveMesh.bounds().mx.y > 22 && concaveMesh.bounds().mn.x < -2.5);  // it reaches all three bases
  // a chamfer of 0.5 mm: the full outline on the plate, 0.5 mm in at the top (layerArea cuts 1 mm layers: here the
  // area at a height, in layers of 0.01 mm)
  auto areaAt = [](const Mesh& m, double z) {
    const MeshSlicer slicer(m, 0.01, 200);
    std::vector<Contour> contours;
    slicer.slice(static_cast<int>(z / 0.01), contours);
    RasterSpec spec;
    spec.width = spec.height = 800;
    spec.pxPerMmX = spec.pxPerMmY = 10;
    spec.maxLevel = 255;
    spec.aa = 1;
    std::vector<uint8_t> img;
    return static_cast<double>(rasterizeToBitmap(contours, spec, img, nullptr)) / 255.0 / 100.0;
  };
  o.shape = RaftShape::Hull;
  o.chamfer = 0.5;
  const Mesh bevelled = makeRaft(ss, {}, o);
  const double bottom = areaAt(bevelled, 0.025), middle = areaAt(bevelled, 0.275), top = areaAt(bevelled, 0.9);
  std::printf("    chamfer: hull %.1f, at 0.025 %.1f, 0.275 %.1f, 0.9 %.1f mm²\n", hull, bottom, middle, top);
  CHECK(std::fabs(bottom - hull) < 2);
  CHECK(top < hull - 25 && top > hull - 60);
  CHECK(middle < bottom - 5 && middle > top + 5);
  CHECK(std::fabs(bevelled.bounds().mx.z - 1) < 1e-6);
  o.shape = RaftShape::Concave;
  CHECK(areaAt(makeRaft(ss, {}, o), 0.9) < concave - 20);
  // a chamfer as high as the raft (or higher) takes the whole thickness, never more
  o.chamfer = 5;
  CHECK(!makeRaft(ss, {}, o).empty() && std::fabs(makeRaft(ss, {}, o).bounds().mx.z - 1) < 1e-6);
}

TEST(the_tip_has_a_ball_for_a_break_point) {
  Support s;  // a pillar whose tip touches the model from below at z = 10
  s.tip = {0, 0, 10};
  s.tipJoin = s.knee = {0, 0, 8};
  s.base = {0, 0, 0};
  s.size.contactD = 0.3;
  s.size.breakD = 0.6;
  s.size.penetration = 0;
  auto widest = [](const Mesh& m, double z, double tol) {  // the largest radius of the vertices near height z
    double r = 0;
    for (const Vec3& v : m.v)
      if (std::fabs(v.z - z) < tol) r = std::max(r, std::hypot(v.x, v.y));
    return r;
  };
  const Mesh with = supportMesh({s});
  // a ball, 0.6 wide, in the model itself: its centre 0.26 under the surface, its top 0.04 inside
  const double top = with.bounds().mx.z;
  CHECK(widest(with, 9.74, 0.12) > 0.25);  // (the rings of a coarse ball need not pass through its middle)
  CHECK(top > 10.0 && top < 10.05);
  s.size.breakD = 0;  // none: a plain cone from the contact
  CHECK(widest(supportMesh({s}), 9.6, 0.1) < 0.2);
}

TEST(the_tip_ends_as_wide_as_its_column) {
  Support s;  // a pillar: the tip from z = 10 down to 8, the column under it
  s.tip = {0, 0, 10};
  s.tipJoin = s.knee = {0, 0, 8};
  s.base = {0, 0, 0};
  s.size.tipD = 1.2;
  s.size.breakD = 0;
  for (double column : {0.7, 2.0}) {  // thinner and thicker than the tip was drawn for
    s.size.columnD = column;
    double r = 0;
    for (const Vec3& v : supportMesh({s}).v)
      if (v.z > 5) r = std::max(r, std::hypot(v.x, v.y));  // (above the base and its cone)
    CHECK(std::fabs(r - column / 2) < 1e-6);
  }
}

TEST(the_tip_goes_into_the_model_as_far_as_asked) {
  Support s;  // a pillar whose tip touches the model from below at z = 10
  s.tip = {0, 0, 10};
  s.tipJoin = s.knee = {0, 0, 8};
  s.base = {0, 0, 0};
  s.size.breakD = 0;  // a plain tip (a ball stands in the model by its own rule)
  s.size.penetration = 0.3;
  CHECK(std::fabs(supportMesh({s}).bounds().mx.z - 10.3) < 1e-9);
  s.size.penetration = 0;
  CHECK(std::fabs(supportMesh({s}).bounds().mx.z - 10.0) < 1e-9);
}

// A bar that starts outside the model's box and crosses a wall far from the walk's first cells.
TEST(braces_see_a_wall_met_from_outside_the_model_box) {
  Mesh model = Mesh::makeBox(0.2, 3, 30);
  model.translate({1, 3.5, 0});  // the wall: x 0.9..1.1, y 2..5
  for (const Vec3& corner : {Vec3{0, 0, 0}, Vec3{10, 10, 0}}) {
    Mesh tiny = Mesh::makeBox(0.2, 0.2, 1);  // only to give the model a box 0..10 wide
    tiny.translate(corner);
    model.append(tiny);
  }
  BraceOptions o;
  o.cross = false;
  CHECK(makeBraces(model, {testPillar(-5, 0.5, 20), testPillar(5, 5.5, 20)}, o).empty());
}

// Segments starting outside the model's box: the grid walk finds a crossing exactly when one of all the triangles has it.
TEST(grid_segment_test_matches_every_triangle_from_outside_the_box) {
  Mesh model = makePrimitive(PrimitiveKind::Sphere, 12, 8, 9);
  Mesh box = Mesh::makeBox(3, 14, 5);
  box.translate({7, 2, 0});
  model.append(box);
  const Box mb = model.bounds();
  constexpr double kCell = 0.5, kReach = 15;
  constexpr int kSegments = 1500;
  auto brute = [&](const Vec3& a, const Vec3& b) {  // the same test as the grid's, over every triangle
    const Vec3 dir = b - a;
    for (const Tri& t : model.t) {
      const Vec3 &p0 = model.v[t.a], &p1 = model.v[t.b], &p2 = model.v[t.c];
      const Vec3 e1 = p1 - p0, e2 = p2 - p0, h = cross(dir, e2);
      const double det = dot(e1, h);
      if (std::fabs(det) < 1e-14) continue;
      const double f = 1.0 / det;
      const Vec3 s = a - p0;
      const double u = f * dot(s, h);
      if (u < 0 || u > 1) continue;
      const Vec3 q = cross(s, e1);
      const double v = f * dot(dir, q);
      if (v < 0 || u + v > 1) continue;
      const double tt = f * dot(e2, q);
      if (tt > 1e-9 && tt < 1 - 1e-9) return true;
    }
    return false;
  };
  std::mt19937 rng(12345);
  std::uniform_real_distribution<double> xy(-kReach, kReach), z(mb.mn.z - 2, mb.mx.z + 2);
  int hits = 0, mismatches = 0;
  for (int i = 0; i < kSegments; ++i) {
    Vec3 a;
    do a = {xy(rng), xy(rng), z(rng)};
    while (a.x >= mb.mn.x && a.x <= mb.mx.x && a.y >= mb.mn.y && a.y <= mb.mx.y);
    const Vec3 b{xy(rng), xy(rng), z(rng)};
    const bool want = brute(a, b);
    hits += want;
    mismatches += want != segmentCrossesMesh(model, a, b, kCell);
  }
  CHECK(mismatches == 0);
  CHECK(hits > kSegments / 10);  // enough of them cross the model to mean something
}

TEST(braces_join_only_the_supports_asked_for) {
  std::vector<Support> ss(3);
  for (int i = 0; i < 3; ++i) {
    Support& s = ss[static_cast<size_t>(i)];
    s.size.baseH = 0.3;
    s.knee = {4.0 * i, 0, 20};
    s.tipJoin = s.tip = s.knee;
    s.base = {s.knee.x, 0, 0};
  }
  BraceOptions o;
  o.stepZ = 6;
  const size_t all = makeBraces(Mesh{}, ss, o).size();
  o.only = {0, 1};  // the third one is left alone
  const std::vector<Support> two = makeBraces(Mesh{}, ss, o);
  CHECK(all > two.size() && !two.empty());
  for (const Support& b : two) CHECK(b.tip.x < 4.5 && b.base.x < 4.5);
}

TEST(moving_the_tip_leaves_the_foot_where_it_stands_and_straighten_puts_it_under) {
  Support s;  // a straight pillar from (0, 0, 10) to the plate
  s.size = defaultSupportCatalog().sizes.front();
  s.tip = {0, 0, 10};
  s.tipJoin = s.knee = {0, 0, 10 - s.size.tipLength};
  s.base = {0, 0, 0};
  const Support m = moveSupportTip(s, {3, 0, 10}, {0, 0, -1});
  CHECK(m.base.x == 0 && m.base.y == 0 && m.base.z == 0);         // the foot did not move
  CHECK(m.tip.x == 3 && std::fabs(m.tipJoin.x - 3) < 1e-9);         // the tip did, straight down from the face
  CHECK(m.knee.x == 0 && m.knee.y == 0 && m.knee.z < m.tipJoin.z);  // the column bends above the foot
  CHECK(std::fabs((m.tipJoin.z - m.knee.z) - 3) < 1e-9);            // at 45 degrees to the tip

  Mesh shelf;  // a face looking up at z = 2 under x = 3, nothing under x = 20
  shelf.v = {{0, -5, 2}, {10, -5, 2}, {0, 5, 2}};
  shelf.t = {{0, 1, 2}};
  const SupportBuilder b(shelf);
  const Support up = b.straighten(m);
  CHECK(up.onModel && std::fabs(up.base.x - 3) < 1e-9 && std::fabs(up.base.z - 2) < 1e-9);  // on the shelf
  CHECK(up.knee.x == up.tipJoin.x && up.knee.z == up.tipJoin.z && up.tip.x == 3);         // straight, same tip
  const Support down = b.straighten(moveSupportTip(s, {20, 0, 10}, {0, 0, -1}));
  CHECK(!down.onModel && std::fabs(down.base.x - 20) < 1e-9 && down.base.z == 0);         // free: on the plate

  Mesh withFoot = shelf;  // the foot of another support at x = 20, appended after the model
  withFoot.v.push_back({15, -5, 0.5});
  withFoot.v.push_back({25, -5, 0.5});
  withFoot.v.push_back({15, 5, 0.5});
  withFoot.t.push_back({3, 4, 5});
  const Support past = SupportBuilder(withFoot, shelf.t.size()).straighten(moveSupportTip(s, {20, 0, 10}, {0, 0, -1}));
  CHECK(!past.onModel && past.base.z == 0);  // not on the other support's foot: through to the plate

  SupportPoint beside;  // a new support right over that foot stands straight beside it, it does not lean away
  beside.p = {20, 0, 10};
  beside.n = {0, 0, -1};
  beside.size = s.size;
  Support placed;
  CHECK(SupportBuilder(withFoot, shelf.t.size()).build(beside, AutoSupportPreset{}, placed));
  CHECK(placed.knee.x == placed.tipJoin.x && placed.knee.y == placed.tipJoin.y && placed.base.z == 0);
  // the same with the supports in a grid of their own on top of the model's (what the ghost uses)
  Mesh foot;
  foot.v = {{15, -5, 0.5}, {25, -5, 0.5}, {15, 5, 0.5}};
  foot.t = {{0, 1, 2}};
  Support apart;
  CHECK(SupportBuilder(shelf).withObstacles(foot).build(beside, AutoSupportPreset{}, apart));
  CHECK(apart.knee.x == placed.knee.x && apart.knee.z == placed.knee.z && apart.base.z == placed.base.z);
  Mesh wall = Mesh::makeBox(1, 1, 5);  // a column of another support right under the tip: in the way
  wall.translate({20, 0, 0});
  Mesh joined = shelf;  // the way it was done before: model and supports in one grid
  joined.append(wall);
  Support around, before;
  const bool now = SupportBuilder(shelf).withObstacles(wall).build(beside, AutoSupportPreset{}, around);
  CHECK(now == SupportBuilder(joined, shelf.t.size()).build(beside, AutoSupportPreset{}, before));
  CHECK(!now || (std::hypot(around.base.x - 20, around.base.y) > 0.5 && length(around.knee - before.knee) < 1e-9));

  s.brace = true;
  CHECK(moveSupportTip(s, {3, 0, 10}, {0, 0, -1}).tip.x == 0);  // a brace is not a support with a tip
}

TEST(a_joined_support_ends_on_the_other_column_without_a_foot) {
  Support s;
  s.size = defaultSupportCatalog().sizes.front();
  s.tip = {0, 0, 12};
  s.tipJoin = s.knee = {0, 0, 12 - s.size.tipLength};
  s.base = {4, 0, 5};  // a point on another support's column
  s.joined = true;
  const Mesh m = supportMesh({s});
  // nothing reaches down to the plate (no foot of its own): only the short cone that blends into the column
  CHECK(!m.empty() && m.bounds().mn.z > 5 - 3 * s.size.columnD / 2 - 1e-6 && m.bounds().mn.z > 1);
  CHECK(m.bounds().mx.x > 4);                // it does reach the other column
  const Support moved = moveSupportTip(s, {1, 0, 12}, {0, 0, -1});
  CHECK(moved.knee.x == moved.tipJoin.x && moved.knee.z == moved.tipJoin.z && moved.base.x == 4);  // one straight part
}

// A support joined into one of two columns has no column of its own: it neither gets braces nor stands between them.
TEST(a_joined_support_does_not_block_braces) {
  auto pillar = [](double x) {
    Support s;
    s.size = defaultSupportCatalog().sizes.front();
    s.tip = {x, 0, 22};
    s.tipJoin = s.knee = {x, 0, 20};
    s.base = {x, 0, 0};
    return s;
  };
  Support joined = pillar(4);  // its tip between the two, its slanted part into the second
  joined.joined = true;
  joined.base = {8, 0, 12};
  BraceOptions o;
  o.only = {0, 1};
  CHECK(makeBraces({}, {pillar(0), pillar(8), joined}, o).size() > 0);
  RaftOptions r;
  r.shape = RaftShape::Rect;
  CHECK(makeRaft({pillar(0), joined}, {}, r).bounds().mx.x < 7);  // no base disc for the joined one (that would reach 9.5)
}

TEST(supports_follow_a_model_turned) {
  Support pillar;
  pillar.size = defaultSupportCatalog().sizes.front();
  pillar.tip = {10, 0, 12};
  pillar.tipJoin = pillar.knee = {10, 0, 10};
  pillar.base = {10, 0, 0};
  Support brace;
  brace.brace = brace.onModel = true;
  brace.tip = brace.tipJoin = brace.knee = {10, 0, 5};
  brace.base = {12, 0, 5};
  // a quarter turn about the vertical through the origin
  const auto turn = [](const Vec3& p) { return Vec3{-p.y, p.x, p.z}; };
  const std::vector<Support> out = carrySupports({}, {pillar, brace}, turn);
  CHECK(out.size() == 1);  // a brace without its second column goes
  CHECK(std::fabs(out[0].tip.x) < 1e-9 && std::fabs(out[0].tip.y - 10) < 1e-9 && out[0].tip.z == 12);
  CHECK(std::fabs(out[0].base.y - 10) < 1e-9 && out[0].base.z == 0 && !out[0].onModel);  // straight down to the plate
  // braces between two columns come back between them where they stand now, level ones as before
  Support second = pillar;
  second.tip.x = second.tipJoin.x = second.knee.x = second.base.x = 18;
  std::vector<Support> two = {pillar, second};
  BraceOptions bo;
  bo.cross = false;
  bo.stepZ = 3;
  const std::vector<Support> bars = makeBraces({}, two, bo);
  CHECK(!bars.empty());
  two.insert(two.end(), bars.begin(), bars.end());
  const std::vector<Support> turned = carrySupports({}, two, turn);
  size_t again = 0;
  for (const Support& b : turned)
    if (b.brace) {
      ++again;
      CHECK(std::fabs(b.tip.x) < 1e-6 && std::fabs(b.base.x) < 1e-6 && b.tip.z == b.base.z);  // along the turned pair
    }
  CHECK(again == bars.size());
  // laid on its side so that the tip comes down to the plate: nothing to carry
  const auto down = [](const Vec3& p) { return Vec3{p.x, p.y, p.z - 11}; };
  CHECK(carrySupports({}, {pillar}, down).empty());
}

TEST(supports_follow_a_model_raised_or_lowered) {
  auto pillar = [](double x, double z) {
    Support s;
    s.size = defaultSupportCatalog().sizes.front();
    s.tip = {x, 0, z + s.size.tipLength};
    s.tipJoin = s.knee = {x, 0, z};
    s.base = {x, 0, 0};
    return s;
  };
  Support leaning = pillar(20, 8);
  leaning.knee = {18, 0, 6};
  leaning.base = {18, 0, 0};
  std::vector<Support> all = {pillar(0, 20), pillar(5, 20), leaning};
  BraceOptions bo;
  bo.cross = false;
  bo.stepZ = 4;
  bo.only = {0, 1};
  const std::vector<Support> bars = makeBraces({}, all, bo);
  CHECK(bars.size() > 2);
  all.insert(all.end(), bars.begin(), bars.end());

  const std::vector<Support> up = liftSupports({}, all, 5);
  CHECK(up.size() == all.size());
  CHECK(up[0].tip.z == all[0].tip.z + 5 && up[0].base.z == 0 && up[0].knee.z == 25);  // the foot stays, the column grows
  for (size_t k = 3; k < up.size(); ++k) CHECK(up[k].tip.z == all[k].tip.z);           // the braces stay as they were

  const std::vector<Support> down = liftSupports({}, all, -5);
  const double lowest = leaning.size.baseH + leaning.size.coneH;
  CHECK(down[2].base.z == 0 && std::fabs(down[2].knee.z - lowest) < 1e-9 && down[2].knee.x == 18);  // kept, not under the cone
  CHECK(down[2].tipJoin.z == leaning.tipJoin.z - 5);
  size_t nbars = 0;
  for (const Support& b : down) {
    if (!b.brace) continue;
    ++nbars;
    CHECK(b.tip.z <= down[0].knee.z - 0.5 + 1e-6 && b.tip.z == b.base.z);  // none above the knee, still level ones
  }
  CHECK(nbars > 0 && nbars < bars.size());
}

TEST(deleting_a_support_takes_its_braces_and_the_ones_joined_into_it) {
  auto pillar = [](double x) {
    Support s;
    s.size = defaultSupportCatalog().sizes.front();
    s.tip = {x, 0, 22};
    s.tipJoin = s.knee = {x, 0, 20};
    s.base = {x, 0, 0};
    return s;
  };
  Support joined = pillar(10);
  joined.joined = true;
  joined.knee = joined.tipJoin;
  joined.base = {0, 0, 12};  // into the first one
  Support second = pillar(12);  // stands on its own
  second.joined = true;
  second.knee = second.tipJoin;
  second.base = {10, 0, 19.5};  // into the joined one: goes with it
  Support brace;
  brace.brace = brace.onModel = true;
  brace.size = pillar(0).size;
  brace.tip = brace.tipJoin = brace.knee = {0, 0, 8};
  brace.base = {5, 0, 8};
  Support other = brace;  // between the two kept ones
  other.tip = other.tipJoin = other.knee = {5, 0, 6};
  other.base = {20, 0, 6};
  const std::vector<Support> all = {pillar(0), pillar(5), joined, second, brace, other, pillar(20)};
  std::vector<char> drop(all.size(), 0);
  drop[0] = 1;
  dropDependents(all, drop);
  CHECK(drop[2] && drop[3] && drop[4]);              // the joined ones, one after the other, and its brace
  CHECK(!drop[1] && !drop[5] && !drop[6]);           // the rest stays
}

TEST(merging_supports_joins_them_over_one_foot) {
  auto pillar = [](double x, double z) {
    Support s;
    s.size = defaultSupportCatalog().sizes.front();
    s.tip = {x, 0, z + s.size.tipLength};
    s.tipJoin = s.knee = {x, 0, z};
    s.base = {x, 0, 0};
    return s;
  };
  Mesh far;  // a face far away: nothing in the way
  far.v = {{100, 100, 5}, {110, 100, 5}, {100, 110, 5}};
  far.t = {{0, 1, 2}};
  std::vector<Support> two = {pillar(0, 10), pillar(4, 10)};
  std::string why;
  CHECK(SupportBuilder(far).merge(two, why));
  for (const Support& s : two) {
    CHECK(std::fabs(s.knee.x - 2) < 1e-9 && std::fabs(s.knee.z - 8) < 1e-9);  // they meet above the middle, at 45 degrees
    CHECK(std::fabs(s.base.x - 2) < 1e-9 && s.base.z == 0 && !s.onModel);      // on one foot
  }
  CHECK(two[0].tip.x == 0 && two[1].tip.x == 4);  // the tips stay

  Mesh under = far;  // a face looking up between them, below where they would meet
  under.v.push_back({0, -5, 2});
  under.v.push_back({5, -5, 2});
  under.v.push_back({0, 5, 2});
  under.t.push_back({3, 4, 5});
  std::vector<Support> blocked = {pillar(0, 10), pillar(4, 10)};
  CHECK(!SupportBuilder(under).merge(blocked, why) && blocked[0].knee.x == 0);  // refused, nothing changed

  std::vector<Support> apart = {pillar(0, 3), pillar(40, 3)};
  CHECK(!SupportBuilder(far).merge(apart, why) && why.find("too far") != std::string::npos);
}

TEST(nearest_surface_finds_the_face_a_support_may_touch) {
  Mesh m;  // one triangle at z = 5 whose outward side faces down
  m.v = {{0, 0, 5}, {0, 10, 5}, {10, 0, 5}};
  m.t = {{0, 1, 2}};
  Vec3 hit, n;
  CHECK(nearestSurface(m, {2, 2, 0}, 10, 0.2, hit, n) && std::fabs(hit.z - 5) < 1e-9 && std::fabs(hit.x - 2) < 1e-9 && n.z < -0.99);
  CHECK(nearestSurface(m, {-3, 4, 5}, 10, 0.2, hit, n) && std::fabs(hit.x) < 1e-9 && std::fabs(hit.y - 4) < 1e-9);  // off the edge
  CHECK(!nearestSurface(m, {2, 2, 20}, 10, 0.2, hit, n));  // too far
  m.t = {{0, 2, 1}};  // turned over: faces up, no place for a support
  CHECK(!nearestSurface(m, {2, 2, 0}, 10, 0.2, hit, n));

  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 20, 20, 20);  // through the grid: the same answers
  const SupportBuilder grid(ball);
  int found = 0;
  for (int k = 0; k < 500; ++k) {
    const Vec3 p{std::sin(k * 1.7) * 12, std::cos(k * 2.3) * 12, 10 + std::sin(k * 0.9) * 12};
    Vec3 hit2, n2;
    const bool a = nearestSurface(ball, p, 2, 0.2, hit, n), b = grid.nearest(p, 2, 0.2, hit2, n2);
    CHECK(a == b && (!a || std::fabs(length(hit - p) - length(hit2 - p)) < 1e-9));
    found += a;
  }
  CHECK(found > 50);
}

TEST(boolean_stops_when_cancelled) {
  const Mesh ball = makePrimitive(PrimitiveKind::Sphere, 40, 40, 40);
  Mesh other = ball;
  other.translate({10, 0, 0});
  std::atomic<bool> cancel{true};
  BoolReport rep;
  CHECK(booleanMesh(ball, other, BoolOp::Union, &rep, 400000, &cancel).empty());
  CHECK(rep.cancelled);
  cancel = false;
  CHECK(!booleanMesh(Mesh::makeBox(5, 5, 5), Mesh::makeBox(5, 5, 5), BoolOp::Union, &rep, 400000, &cancel).empty());
  CHECK(!rep.cancelled);
}

TEST(split_shells_takes_a_mesh_apart) {
  Mesh a = Mesh::makeBox(10, 10, 10), b = Mesh::makeBox(4, 4, 4), c = Mesh::makeBox(2, 2, 2);
  b.translate({30, 0, 0});
  c.translate({0, 30, 0});
  Mesh all = a;
  all.append(b);
  all.append(c);
  const std::vector<Mesh> parts = splitShells(all);
  CHECK(parts.size() == 3);
  CHECK(std::fabs(parts[0].volume() - 1000) < 1e-9);
  CHECK(std::fabs(parts[2].volume() - 8) < 1e-9);
  CHECK(splitShells(a).size() == 1);

  // the cavity of a hollow part is not a part of its own
  Mesh hollow = Mesh::makeBox(20, 20, 20);
  HollowOptions ho;
  ho.wall = 2;
  hollow.append(hollowShell(Mesh::makeBox(20, 20, 20), ho));
  const std::vector<Mesh> one = splitShells(hollow);
  CHECK(one.size() == 1 && std::fabs(one[0].volume() - hollow.volume()) < 1e-6 && one[0].volume() > 0);
  CHECK(splitShells(Mesh{}).empty());
}

// The island search of the slice page, on the runs of two layers: parts join through diagonals and through the row
// above, and a part rests on the layer below once enough of its pixels lie over it.
TEST(layer_islands_of_runs_join_diagonals_and_count_what_rests) {
  const std::vector<PixelRun> below = {{0, 0, 3}};
  const std::vector<PixelRun> layer = {{0, 2, 5}, {0, 8, 9}, {1, 10, 11}, {3, 0, 0}};
  const std::vector<RunIsland> is = islandsOfRuns(below, layer);
  CHECK(is.size() == 2);
  if (is.size() == 2) {
    CHECK(is[0].runs == std::vector<size_t>({1, 2}) && is[0].pixels == 4 && is[0].resting == 0);
    CHECK(is[1].runs == std::vector<size_t>({3}) && is[1].pixels == 1);
  }
  CHECK(islandsOfRuns(below, {{0, 2, 5}}, 2).empty());      // 2 pixels over the layer below: enough for 2
  CHECK(islandsOfRuns(below, {{0, 2, 5}}, 3).size() == 1);  // not for 3
  CHECK(islandsOfRuns({{0, 0, 0}}, {{0, 0, 0}, {0, 5, 5}, {1, 0, 5}}).empty());  // joined through the next row
  CHECK(islandsOfRuns({}, {}).empty());
}

// A box hanging in the air is an island on its first layer; a cap on a column and a box on the plate are not, unless
// more must rest below than the column gives.
TEST(layer_islands_are_found_where_nothing_holds_a_part) {
  Mesh plate = Mesh::makeBox(2, 2, 10);
  Mesh cap = Mesh::makeBox(6, 6, 2);
  cap.translate({0, 0, 10});
  plate.append(cap);
  Mesh floating = Mesh::makeBox(6, 6, 2);
  floating.translate({15, 5, 5});
  plate.append(floating);
  Mesh low = Mesh::makeBox(4, 4, 3);
  low.translate({-15, 0, 0});
  plate.append(low);
  IslandSearch o;
  o.pixel = 0.05;
  o.threads = 3;
  const std::vector<LayerIsland> is = findLayerIslands(plate, 0.05, o);
  CHECK(is.size() == 1);
  if (is.size() == 1) {
    CHECK(is[0].layer == 100);  // cut at 5.025 mm, the first layer above the bottom of the box
    CHECK(std::fabs(is[0].area - 36) < 0.7);
    CHECK(std::fabs(is[0].center.x - 15) < 0.05 && std::fabs(is[0].center.y - 5) < 0.05);
    CHECK(is[0].mn.x > 11.9 && is[0].mn.x < 12.1 && is[0].mx.y > 7.9 && is[0].mx.y < 8.1);
    CHECK(is[0].resting == 0);
  }
  // the cap lies on 4 mm² of the column (and so does every layer of the column on the one below)
  o.minRest = 5;
  const std::vector<LayerIsland> strict = findLayerIslands(plate, 0.05, o);
  bool capFound = false;
  for (const LayerIsland& s : strict) {
    CHECK(s.resting < 5);
    capFound = capFound || (s.layer == 200 && std::fabs(s.resting - 4) < 0.3);
  }
  CHECK(capFound && strict.size() > is.size());
  o.minRest = 0;
  o.minArea = 40;
  CHECK(findLayerIslands(plate, 0.05, o).empty());
  IslandControl ctl;
  ctl.cancel = true;
  CHECK(findLayerIslands(plate, 0.05, IslandSearch{}, &ctl).empty());
}

// The layers as the callback gives them: what is cut out of a layer is not part of the island, the first layer rests
// on the plate, and threads split the layers without losing or reordering any.
TEST(layer_islands_follow_the_layers_as_exposed) {
  auto rect = [](double x0, double y0, double x1, double y1) {
    return Contour{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
  };
  Box b;
  b.add(Vec3{-10, -10, 0});
  b.add(Vec3{10, 10, 5});
  auto layers = [&](int l, std::vector<Contour>& solid, std::vector<Contour>& cut) {
    if (l < 20) solid.push_back(rect(-1, -1, 1, 1));
    if (l >= 30) {
      solid.push_back(rect(2, 2, 6, 4));
      cut.push_back(rect(3, 2.5, 4, 3.5));
    }
    if (l >= 40) solid.push_back(rect(-6, -6, -5, -5));
  };
  IslandSearch o;
  o.pixel = 0.1;
  o.threads = 4;
  const std::vector<LayerIsland> is = findLayerIslands(layers, 50, b, o);
  CHECK(is.size() == 2);
  if (is.size() == 2) {
    CHECK(is[0].layer == 30 && std::fabs(is[0].area - 7) < 0.1);
    CHECK(std::fabs(is[0].mn.x - 2) < 0.11 && std::fabs(is[0].mx.y - 4) < 0.11);
    CHECK(is[1].layer == 40 && std::fabs(is[1].area - 1) < 0.1 && std::fabs(is[1].center.x + 5.5) < 0.06);
  }
  CHECK(findLayerIslands([&](int, std::vector<Contour>& s, std::vector<Contour>&) { s.push_back(rect(0, 0, 1, 1)); },
                         10, b, o)
            .empty());
}

// Test groups let ctest run the one binary as several parallel tests. A test goes to the group of the first fragment
// found in its name; a name with none lands in "io", so no test can fall out of every group.
const char* const kGroups[] = {"supports", "mesh", "slicing", "io"};
const struct { const char* group; const char* frag; } kRules[] = {
    {"supports", "support"}, {"supports", "brace"}, {"supports", "raft"}, {"supports", "tip"}, {"supports", "a_joined"},
    {"supports", "oleg"}, {"supports", "learned"}, {"supports", "nearest_surface"}, {"supports", "merging"},
    {"mesh", "mesh_"}, {"mesh", "points_"}, {"mesh", "primitives"}, {"mesh", "outlines"}, {"mesh", "repair"},
    {"mesh", "hollow"}, {"mesh", "cut_"}, {"mesh", "boolean"}, {"mesh", "check_finds"}, {"mesh", "split_shells"},
    {"mesh", "parallel"}, {"mesh", "preview"}, {"mesh", "wrap"},
    {"slicing", "slice_vertex"}, {"slicing", "slice_box"}, {"slicing", "contour"}, {"slicing", "compensation"},
    {"slicing", "exposure"}, {"slicing", "hole_"}, {"slicing", "copies"}, {"slicing", "gray"},
    {"slicing", "build_area"}, {"slicing", "native_sample"}, {"slicing", "layer_islands"}};

const char* groupOf(const char* name) {
  for (const auto& r : kRules)
    if (std::strstr(name, r.frag)) return r.group;
  return "io";
}

// no args: run everything; "<group>": run that group; "--covers g1 g2 ...": fail unless those are exactly the groups
// and each holds a test (so a group missing from CMake, or an empty one, is a failure, not a silent drop).
int main(int argc, char** argv) {
  const std::string arg = argc > 1 ? argv[1] : "";
  if (arg == "--covers") {
    std::map<std::string, int> held;
    for (const TestCase& t : testRegistry()) ++held[groupOf(t.name)];
    bool ok = static_cast<size_t>(argc - 2) == std::size(kGroups);
    for (int i = 2; i < argc; ++i) ok = ok && held[argv[i]] > 0;
    for (const auto& h : held) std::printf("%s: %d\n", h.first.c_str(), h.second);
    return ok && held.size() == std::size(kGroups) ? 0 : 1;
  }
  if (!arg.empty() && std::find(std::begin(kGroups), std::end(kGroups), arg) == std::end(kGroups)) {
    std::printf("unknown test group '%s'\n", arg.c_str());
    return 2;
  }
  int ran = 0;
  for (const TestCase& t : testRegistry()) {
    if (!arg.empty() && arg != groupOf(t.name)) continue;
    const int before = testFailures();
    std::printf("[ RUN  ] %s\n", t.name);
    std::fflush(stdout);  // a test that never ends is still named
    t.fn();
    std::printf("[ %s ] %s\n", testFailures() == before ? " OK " : "FAIL", t.name);
    ++ran;
  }
  std::printf("%d tests, %d failed check(s)\n", ran, testFailures());
  return testFailures() ? 1 : 0;
}
