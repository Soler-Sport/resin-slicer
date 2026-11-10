// Lychee Slicer projects (*.lys): the meshes of the models. The layout was read from sample files (see README,
// "Проекты Lychee"). The scene of a project (where each model stands, its scale and turn, the supports) is stored
// encrypted and is not read: the models come in as they were loaded into Lychee.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/mesh.h"

namespace rs {

struct LycheePart {
  std::string file;  // the name of the mesh inside the project
  Mesh mesh;
};

// False with `err` set when the file is not a Lychee project or is damaged (sizes and offsets are checked against
// the file before use).
bool loadLycheeProject(const std::string& path, std::vector<LycheePart>& out, std::string& err);
bool parseLycheeProject(const std::vector<uint8_t>& data, std::vector<LycheePart>& out, std::string& err);

}  // namespace rs
