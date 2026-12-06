#include "core/spectral.hpp"
#include <cmath>
#include <stdexcept>

namespace feather {
namespace {
// Piecewise Gaussian: different widths left/right of the peak mu (all in nm).
double lobe(double lambda, double mu, double sigmaLeft, double sigmaRight) {
    const double t = (lambda - mu) / (lambda < mu ? sigmaLeft : sigmaRight);
    return std::exp(-0.5 * t * t);
}
}

Xyz cieXyzFit(double l) {
    // Coefficients from Wyman et al. 2013, multi-lobe fit of the CIE 1931 2-degree observer.
    return {
        1.056 * lobe(l, 599.8, 37.9, 31.0) + 0.362 * lobe(l, 442.0, 16.0, 26.7) - 0.065 * lobe(l, 501.1, 20.4, 26.2),
        0.821 * lobe(l, 568.8, 46.9, 40.5) + 0.286 * lobe(l, 530.9, 16.3, 31.1),
        1.217 * lobe(l, 437.0, 11.8, 36.0) + 0.681 * lobe(l, 459.0, 26.0, 13.8),
    };
}

Rgb xyzToLinearSrgb(const Xyz& c) {
    // Standard XYZ(D65) -> linear sRGB matrix.
    return {
        3.2404542 * c.x - 1.5371385 * c.y - 0.4985314 * c.z,
        -0.9692660 * c.x + 1.8760108 * c.y + 0.0415560 * c.z,
        0.0556434 * c.x - 0.2040259 * c.y + 1.0572252 * c.z,
    };
}

SpectralGrid makeDenseGrid() {
    SpectralGrid grid;
    for (int i = 0; i < kDenseSamples; ++i) {
        grid.lambdaNm.push_back(kLambdaMinNm + static_cast<double>(i));
        grid.weightNm.push_back((i == 0 || i == kDenseSamples - 1) ? 0.5 : 1.0); // trapezoid, step = 1 nm
    }
    return grid;
}

SpectralGrid makeMidpointGrid(int samples) {
    if (samples < 1 || samples > 4096) throw std::invalid_argument("Spectral sample count must be in [1, 4096]");
    SpectralGrid grid;
    const double width = (kLambdaMaxNm - kLambdaMinNm) / samples;
    for (int k = 0; k < samples; ++k) {
        grid.lambdaNm.push_back(kLambdaMinNm + (k + 0.5) * width);
        grid.weightNm.push_back(width);
    }
    return grid;
}

SpectralBasis makeSpectralBasis(const SpectralGrid& grid) {
    if (grid.lambdaNm.empty() || grid.lambdaNm.size() != grid.weightNm.size())
        throw std::invalid_argument("Spectral grid must be non-empty with one weight per node");
    // White = the same quadrature applied to a flat (illuminant E) spectrum.
    Xyz white;
    std::vector<Xyz> weighted(grid.lambdaNm.size());
    for (std::size_t k = 0; k < weighted.size(); ++k) {
        const Xyz c = cieXyzFit(grid.lambdaNm[k]);
        weighted[k] = {c.x * grid.weightNm[k], c.y * grid.weightNm[k], c.z * grid.weightNm[k]};
        white.x += weighted[k].x;
        white.y += weighted[k].y;
        white.z += weighted[k].z;
    }
    const Rgb whiteRgb = xyzToLinearSrgb(white);
    if (!(whiteRgb.r > 0.0 && whiteRgb.g > 0.0 && whiteRgb.b > 0.0))
        throw std::invalid_argument("Spectral grid does not cover all three colour channels");
    SpectralBasis basis;
    basis.lambdaNm = grid.lambdaNm;
    for (const Xyz& w : weighted) {
        const Rgb rgb = xyzToLinearSrgb(w);
        basis.rgbWeight.push_back({rgb.r / whiteRgb.r, rgb.g / whiteRgb.g, rgb.b / whiteRgb.b});
    }
    return basis;
}

Rgb spectrumToRgb(const SpectralBasis& basis, const std::vector<double>& values) {
    if (values.size() != basis.lambdaNm.size()) throw std::invalid_argument("Spectrum size does not match basis");
    Rgb out;
    for (std::size_t k = 0; k < values.size(); ++k) {
        out.r += values[k] * basis.rgbWeight[k].r;
        out.g += values[k] * basis.rgbWeight[k].g;
        out.b += values[k] * basis.rgbWeight[k].b;
    }
    return out;
}
}
