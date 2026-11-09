// CHITUBOX project files (*.chitubox): the models of a plate with their places, and the supports made for them.
// The layout was read from sample files (see README, "Проекты CHITUBOX"); only what is needed to place the models is
// taken, the print settings of the file are not.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs/mesh.h"

namespace rs {

struct ChituboxPart {
  std::string name;     // the model file name without folder and extension
  Mesh mesh;            // as it stands on the plate, in the model's own frame (CHITUBOX centres it on its box)
  Mesh supports;        // the supports of the model in the same frame; empty when it has none
  Vec3 position;        // where the model's frame sits on the plate (x, y; z is 0 in every sample)
  uint32_t color = 0;   // ARGB, 0 when unset
};

// False with `err` set when the file is not a CHITUBOX project or is damaged (every offset is checked against the
// file size before use).
bool loadChituboxProject(const std::string& path, std::vector<ChituboxPart>& out, std::string& err);
bool parseChituboxProject(const std::vector<uint8_t>& data, std::vector<ChituboxPart>& out, std::string& err);

}  // namespace rs
