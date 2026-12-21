// STEP (.step / .stp) through OpenCASCADE: the B-rep is read in millimetres and tessellated into the mesh.
#include "rs/mesh_io.h"

#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <utility>

namespace rs {

namespace {
// finer than a pixel of a 12K printer (~19 um), so the tessellation never shows in the print
constexpr double kLinearDeflectionMm = 0.01;
constexpr double kAngularDeflectionRad = 0.1;
}  // namespace

bool loadSTEP(const std::string& path, Mesh& out, std::string& err) {
  try {
    STEPControl_Reader reader;  // converts the file's length unit to millimetres (the default of the session)
    if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {  // OCCT takes the path as UTF-8
      err = "cannot read STEP file: " + path;
      return false;
    }
    reader.TransferRoots();
    const TopoDS_Shape shape = reader.OneShape();
    if (shape.IsNull()) {
      err = "STEP file contains no shapes";
      return false;
    }
    BRepMesh_IncrementalMesh(shape, kLinearDeflectionMm, false, kAngularDeflectionRad, true);

    std::vector<Vec3> soup;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
      const TopoDS_Face& face = TopoDS::Face(ex.Current());
      TopLoc_Location loc;
      const Handle(Poly_Triangulation) t = BRep_Tool::Triangulation(face, loc);
      if (t.IsNull()) continue;
      const gp_Trsf tr = loc.Transformation();
      const bool reversed = face.Orientation() == TopAbs_REVERSED;
      for (int i = 1; i <= t->NbTriangles(); ++i) {
        int a, b, c;
        t->Triangle(i).Get(a, b, c);
        if (reversed) std::swap(b, c);
        for (int k : {a, b, c}) {
          const gp_Pnt p = t->Node(k).Transformed(tr);
          soup.push_back({p.X(), p.Y(), p.Z()});
        }
      }
    }
    out = Mesh::fromSoup(soup);
    if (out.empty()) {
      err = "model contains no triangles";
      return false;
    }
    return true;
  } catch (const Standard_Failure& e) {
    err = std::string("STEP import failed: ") + e.GetMessageString();
    return false;
  }
}

}  // namespace rs
