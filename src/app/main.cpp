#include "app/options.hpp"
#include "renderer/viewer.hpp"
#include <exception>
#include <iostream>
#include <vector>
int main(int argc, char** argv) {
    try {
        std::vector<std::string_view> args;
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        auto options = feather::parseOptions(args);
        if (!options.benchmarkDir.empty()) {
            if (!options.sizeSet) { options.width = 1920; options.height = 1080; }
            if (options.frames == 0) options.frames = 200;
        }
        if (!options.recordPath.empty() && !options.benchmarkDir.empty())
            throw std::invalid_argument("--record and --benchmark cannot be combined");
        if (!options.recordPath.empty() && options.frames == 0) options.frames = 720;
        if (options.help) {
            std::cout << "feather-viewer [--frames N] [--width N] [--height N] [--gpu-name NAME]\n"
                         "               [--samples 4|6|8|16|32|50|401] [--model airy|multilayer]\n"
                         "               [--grid uniform|cmf|gauss|optimized] [--species default|rockdove|starling|bronzewing]\n"
                         "               [--benchmark DIR] [--warmup N]\n"
                         "               [--validation|--no-validation] [--exercise-window] [--turntable] [--record FILE.rgb]\n"
                         "Keys: 1-5 samples, M model, drag rotate, wheel zoom, R reset camera, Space orbit light, Escape quit.\n"
                         "Validation is enabled by default.\n";
            return 0;
        }
        return feather::runViewer(options);
    } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << '\n'; return 1; }
}
