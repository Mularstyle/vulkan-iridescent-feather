#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
namespace feather {
struct Options {
    std::uint32_t frames = 0;
    int width = 1280;
    int height = 720;
    bool validation = true;
    bool exerciseWindow = false;
    bool help = false;
    std::string gpuName;
};
Options parseOptions(std::span<const std::string_view> args);
}
