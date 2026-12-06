#include "core/pfm.hpp"
#include <bit>
#include <fstream>
#include <stdexcept>
#include <string>

namespace feather {
static_assert(std::endian::native == std::endian::little, "PFM writer assumes a little-endian host");

void writePfm(const std::filesystem::path& path, const Image& image) {
    if (image.width < 1 || image.height < 1 || image.rgb.size() != static_cast<std::size_t>(image.width) * image.height * 3)
        throw std::invalid_argument("Image buffer does not match its dimensions");
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("Cannot open PFM for writing: " + path.string());
    out << "PF\n" << image.width << ' ' << image.height << "\n-1.0\n";
    const std::size_t rowFloats = static_cast<std::size_t>(image.width) * 3;
    for (int row = image.height - 1; row >= 0; --row)
        out.write(reinterpret_cast<const char*>(&image.rgb[row * rowFloats]), static_cast<std::streamsize>(rowFloats * sizeof(float)));
    if (!out) throw std::runtime_error("Failed writing PFM: " + path.string());
}

Image readPfm(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open PFM: " + path.string());
    std::string magic;
    Image image;
    double scale = 0.0;
    in >> magic >> image.width >> image.height >> scale;
    in.get(); // single whitespace after the scale
    if (magic != "PF" || image.width < 1 || image.height < 1 || scale >= 0.0)
        throw std::runtime_error("Unsupported PFM (need colour, little-endian): " + path.string());
    const std::size_t rowFloats = static_cast<std::size_t>(image.width) * 3;
    image.rgb.resize(rowFloats * image.height);
    for (int row = image.height - 1; row >= 0; --row)
        in.read(reinterpret_cast<char*>(&image.rgb[row * rowFloats]), static_cast<std::streamsize>(rowFloats * sizeof(float)));
    if (!in) throw std::runtime_error("Truncated PFM: " + path.string());
    return image;
}
}
