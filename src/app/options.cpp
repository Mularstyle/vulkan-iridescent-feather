#include "app/options.hpp"
#include "core/scene.hpp"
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
        else if (flag == "--turntable") options.turntable = true;
        else if (flag == "--model") {
            if (++i == args.size()) throw std::invalid_argument("Missing value for --model");
            if (args[i] == "airy") options.multilayer = false;
            else if (args[i] == "multilayer") options.multilayer = true;
            else throw std::invalid_argument("--model must be airy or multilayer");
        }
        else if (flag == "--species") {
            if (++i == args.size()) throw std::invalid_argument("Missing value for --species");
            speciesFromName(args[i]); // validates
            options.species = std::string(args[i]);
        }
        else if (flag == "--grid") {
            if (++i == args.size()) throw std::invalid_argument("Missing value for --grid");
            if (args[i] != "uniform" && args[i] != "cmf" && args[i] != "gauss" && args[i] != "optimized")
                throw std::invalid_argument("--grid must be uniform, cmf, gauss or optimized");
            options.grid = std::string(args[i]);
        }
        else if (flag == "--frames" || flag == "--width" || flag == "--height" || flag == "--gpu-name" ||
                 flag == "--benchmark" || flag == "--record" || flag == "--warmup" || flag == "--samples") {
            if (++i == args.size() || args[i].empty()) throw std::invalid_argument("Missing value for " + std::string(flag));
            if (flag == "--gpu-name") { options.gpuName = args[i]; continue; }
            if (flag == "--benchmark") { options.benchmarkDir = args[i]; continue; }
            if (flag == "--record") { options.recordPath = args[i]; options.turntable = true; continue; }
            std::uint32_t number = 0;
            const auto text = args[i];
            const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
            const bool count = flag == "--frames" || flag == "--warmup" || flag == "--samples";
            const auto maximum = count ? 1000000u : 8192u;
            const auto minimum = flag == "--warmup" ? 0u : (count ? 1u : 64u);
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || number < minimum || number > maximum)
                throw std::invalid_argument("Invalid value for " + std::string(flag));
            if (flag == "--frames") options.frames = number;
            else if (flag == "--warmup") options.warmup = number;
            else if (flag == "--samples") {
                if (number != 4 && number != 6 && number != 8 && number != 16 && number != 32 && number != 50 && number != 401)
                    throw std::invalid_argument("--samples must be 4, 6, 8, 16, 32, 50 or 401");
                options.samples = number;
            }
            else if (flag == "--width") { options.width = static_cast<int>(number); options.sizeSet = true; }
            else { options.height = static_cast<int>(number); options.sizeSet = true; }
        } else throw std::invalid_argument("Unknown option: " + std::string(flag));
    }
    if (options.exerciseWindow && options.frames != 0 && options.frames < 60)
        throw std::invalid_argument("--exercise-window needs at least 60 frames");
    return options;
}
}
