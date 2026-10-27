#include "app/options.hpp"
#include <charconv>
#include <stdexcept>
namespace feather {
Options parseOptions(std::span<const std::string_view> args) {
    Options options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto flag = args[i];
        if (flag == "--help" || flag == "-h") options.help = true;
        else if (flag == "--validation") options.validation = true;
        else if (flag == "--no-validation") options.validation = false;
        else if (flag == "--exercise-window") options.exerciseWindow = true;
        else if (flag == "--frames" || flag == "--width" || flag == "--height" || flag == "--gpu-name") {
            if (++i == args.size() || args[i].empty()) throw std::invalid_argument("Missing value for " + std::string(flag));
            if (flag == "--gpu-name") { options.gpuName = args[i]; continue; }
            std::uint32_t number = 0;
            const auto text = args[i];
            const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
            const auto maximum = flag == "--frames" ? 1000000u : 8192u;
            const auto minimum = flag == "--frames" ? 1u : 64u;
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || number < minimum || number > maximum)
                throw std::invalid_argument("Invalid value for " + std::string(flag));
            if (flag == "--frames") options.frames = number;
            else if (flag == "--width") options.width = static_cast<int>(number);
            else options.height = static_cast<int>(number);
        } else throw std::invalid_argument("Unknown option: " + std::string(flag));
    }
    if (options.exerciseWindow && options.frames != 0 && options.frames < 60)
        throw std::invalid_argument("--exercise-window needs at least 60 frames");
    return options;
}
}
