// Model import / export. Formats: STL (binary + ASCII), OBJ, PLY (ascii, binary LE), 3MF, STEP (builds with OpenCASCADE).
#pragma once

#include <string>

#include "rs/mesh.h"

namespace rs {

// Picks the loader from the file extension. On failure returns false and fills `err`.
bool loadMesh(const std::string& path, Mesh& out, std::string& err);

bool loadSTL(const std::string& path, Mesh& out, std::string& err);
bool loadOBJ(const std::string& path, Mesh& out, std::string& err);
bool loadPLY(const std::string& path, Mesh& out, std::string& err);
bool load3MF(const std::string& path, Mesh& out, std::string& err);
// Only in builds with RS_WITH_OCCT (core/CMakeLists.txt).
bool loadSTEP(const std::string& path, Mesh& out, std::string& err);

bool saveSTL(const std::string& path, const Mesh& mesh, std::string& err);

}  // namespace rs
