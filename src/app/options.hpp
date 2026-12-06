#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
namespace feather {
struct Options {
    std::uint32_t frames = 0;   // window mode: frames to present (0 = until closed); benchmark: measured frames
    std::uint32_t warmup = 20;  // benchmark: unmeasured frames before timing
    int width = 1280;
    int height = 720;
    bool sizeSet = false;       // true when --width or --height was given
    std::string benchmarkDir;   // non-empty: offscreen benchmark + PFM readback into this directory
    std::uint32_t samples = 16; // window mode: initial spectral sample count (8/16/32/50/401)
    bool multilayer = false;    // --model multilayer: specular reflectance from the multilayer stack instead of Airy
    bool cmfGrid = false;       // --grid cmf: CMF-importance wavelength nodes for N = 8/16/32/50 instead of uniform midpoint
    bool validation = true;
    bool exerciseWindow = false;
    bool help = false;
    std::string gpuName;
};
Options parseOptions(std::span<const std::string_view> args);
}
