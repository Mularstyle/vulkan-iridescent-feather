#pragma once
// Portable Float Map (colour "PF", little-endian, scale -1). PFM stores rows bottom-to-top;
// Image keeps row 0 = top, the reader/writer flip rows.
#include "core/scene.hpp"
#include <filesystem>

namespace feather {
void writePfm(const std::filesystem::path& path, const Image& image);
Image readPfm(const std::filesystem::path& path);
}
