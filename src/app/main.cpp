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
        if (options.help) {
            std::cout << "feather-viewer [--frames N] [--width N] [--height N] [--gpu-name NAME]\n"
                         "               [--validation|--no-validation] [--exercise-window]\n"
                         "Escape closes the window. Validation is enabled by default.\n";
            return 0;
        }
        return feather::runViewer(options);
    } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << '\n'; return 1; }
}
