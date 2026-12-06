// feather-compare: global relative RMSE between two linear PFM images (same size).
//   relRMSE = sqrt( sum (test - ref)^2 / sum ref^2 ), over all pixels and RGB channels, in linear RGB.
// Exit code 0 when relRMSE <= --max-rel-rmse (default: report only), 1 otherwise, 2 on usage/IO errors.
#include "core/pfm.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 5) {
            std::cerr << "Usage: feather-compare <test.pfm> <reference.pfm> [--max-rel-rmse X]\n";
            return 2;
        }
        double limit = -1.0;
        if (argc == 5) {
            if (std::string(argv[3]) != "--max-rel-rmse") throw std::invalid_argument("Unknown option " + std::string(argv[3]));
            limit = std::stod(argv[4]);
        }
        const auto test = feather::readPfm(argv[1]);
        const auto ref = feather::readPfm(argv[2]);
        if (test.width != ref.width || test.height != ref.height) throw std::invalid_argument("Image sizes differ");
        double num = 0.0, den = 0.0, maxAbs = 0.0;
        for (std::size_t i = 0; i < ref.rgb.size(); ++i) {
            const double d = static_cast<double>(test.rgb[i]) - ref.rgb[i];
            num += d * d;
            den += static_cast<double>(ref.rgb[i]) * ref.rgb[i];
            maxAbs = std::max(maxAbs, std::abs(d));
        }
        if (den <= 0.0) throw std::invalid_argument("Reference image is black");
        const double rel = std::sqrt(num / den);
        std::cout << "relRMSE " << rel << " maxAbs " << maxAbs << '\n';
        return (limit >= 0.0 && rel > limit) ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 2;
    }
}
