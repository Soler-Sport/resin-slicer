// Software renderer for the thumbnails embedded in the output file.
#pragma once

#include <cstdint>
#include <vector>

#include "rs/mesh.h"

namespace rs {

// Shaded 3/4 view of the mesh on a dark background, `width` x `height` RGB888.
void renderPreviewRGB(const Mesh& mesh, int width, int height, std::vector<uint8_t>& rgb);
inline void renderPreviewRGB(const Mesh& mesh, int size, std::vector<uint8_t>& rgb) {
  renderPreviewRGB(mesh, size, size, rgb);
}
// Same image packed as little-endian RGB565 (the format stored in Goo headers).
std::vector<uint8_t> renderPreview565(const Mesh& mesh, int size);

}  // namespace rs
