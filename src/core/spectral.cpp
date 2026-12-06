#include "core/spectral.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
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

SpectralGrid makeCmfImportanceGrid(int samples) {
    if (samples < 1 || samples > 4096) throw std::invalid_argument("Spectral sample count must be in [1, 4096]");
    // Unnormalised density q(lambda) = xbar + ybar + zbar at 1 nm; clamp guards the small negative x lobe of the fit.
    // (A 0.05 nm table was tried: CMF integral ratios changed by < 1e-5, so 1 nm is enough.)
    std::vector<double> cdf(kDenseSamples, 0.0); // cumulative trapezoid integral of q from 380 nm, then normalised
    auto q = [](double l) { const Xyz c = cieXyzFit(l); return std::max(c.x + c.y + c.z, 0.0); };
    for (int i = 1; i < kDenseSamples; ++i) {
        const double l = kLambdaMinNm + i;
        cdf[i] = cdf[i - 1] + 0.5 * (q(l - 1.0) + q(l)); // step = 1 nm
    }
    const double total = cdf.back();
    for (double& c : cdf) c /= total;
    // Inverse CDF by linear interpolation inside the 1 nm cell that brackets u (cdf is increasing: q > 0 inside).
    auto inverse = [&](double u) {
        if (u <= 0.0) return kLambdaMinNm;
        if (u >= 1.0) return kLambdaMaxNm;
        const auto it = std::lower_bound(cdf.begin(), cdf.end(), u);
        const auto i = static_cast<int>(it - cdf.begin()); // cdf[i-1] < u <= cdf[i], i >= 1
        const double t = (u - cdf[i - 1]) / (cdf[i] - cdf[i - 1]);
        return kLambdaMinNm + (i - 1) + t;
    };
    SpectralGrid grid;
    for (int k = 0; k < samples; ++k) {
        const double lambda = inverse((k + 0.5) / samples);
        const double pdf = q(lambda) / total; // [1/nm], same normalisation as the tabulated CDF
        grid.lambdaNm.push_back(lambda);
        grid.weightNm.push_back(1.0 / (samples * pdf));
    }
    return grid;
}

SpectralGrid makeGaussLegendreGrid(int samples) {
    if (samples < 1 || samples > 4096) throw std::invalid_argument("Spectral sample count must be in [1, 4096]");
    const double half = 0.5 * (kLambdaMaxNm - kLambdaMinNm), centre = 0.5 * (kLambdaMaxNm + kLambdaMinNm);
    SpectralGrid grid;
    grid.lambdaNm.resize(samples);
    grid.weightNm.resize(samples);
    for (int i = 0; i < samples; ++i) {
        // Initial guess for the i-th root (descending in x), then Newton on P_N(x) via the three-term recurrence.
        double x = std::cos(std::numbers::pi * (i + 0.75) / (samples + 0.5));
        double derivative = 1.0;
        for (int iteration = 0; iteration < 100; ++iteration) {
            double p0 = 1.0, p1 = x; // P_0, P_1
            for (int k = 2; k <= samples; ++k) {
                const double p2 = ((2.0 * k - 1.0) * x * p1 - (k - 1.0) * p0) / k;
                p0 = p1;
                p1 = p2;
            }
            const double pn = samples == 1 ? x : p1, pm = samples == 1 ? 1.0 : p0; // P_N, P_{N-1}
            derivative = samples * (x * pn - pm) / (x * x - 1.0);                  // P_N'(x)
            const double dx = pn / derivative;
            x -= dx;
            if (std::abs(dx) < 1e-15) break;
        }
        const double w = 2.0 / ((1.0 - x * x) * derivative * derivative);
        // Store ascending in wavelength: root i (descending x) goes to slot N - 1 - i.
        grid.lambdaNm[samples - 1 - i] = centre + half * x;
        grid.weightNm[samples - 1 - i] = half * w;
    }
    return grid;
}

SpectralGrid makeSampleGrid(GridKind kind, int samples) {
    switch (kind) {
    case GridKind::CmfImportance: return makeCmfImportanceGrid(samples);
    case GridKind::GaussLegendre: return makeGaussLegendreGrid(samples);
    default: return makeMidpointGrid(samples); // Midpoint, and the nodes of Optimized
    }
}

const char* gridName(GridKind kind) {
    switch (kind) {
    case GridKind::CmfImportance: return "cmf";
    case GridKind::GaussLegendre: return "gauss";
    case GridKind::Optimized: return "optimized";
    default: return "uniform";
    }
}

GridKind gridFromName(std::string_view n) {
    if (n == "uniform") return GridKind::Midpoint;
    if (n == "cmf") return GridKind::CmfImportance;
    if (n == "gauss") return GridKind::GaussLegendre;
    if (n == "optimized") return GridKind::Optimized;
    throw std::invalid_argument("--grid must be uniform, cmf, gauss or optimized");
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
