#pragma once
// Spectral -> colour conversion shared by the dense CPU reference and the GPU sample-count configurations.
//
// Pipeline (all linear, before any tone mapping):
//   L(lambda)  [relative spectral radiance, light is illuminant E = 1 at every wavelength]
//   XYZ = sum_k  w_k * L(lambda_k) * cmf(lambda_k)          (quadrature of  integral L * cmf dlambda)
//   RGB = M_sRGB * XYZ                                      (linear sRGB, D65 primaries)
//   RGB /= RGB_white                                        (white balance: the same quadrature applied to L = 1)
// Folding everything into per-sample weights gives  RGB = sum_k L(lambda_k) * rgbWeight_k.
// Consequence: a spectrally flat L = c maps to exactly (c, c, c) for ANY grid (sanity test).
#include <vector>

namespace feather {
constexpr double kLambdaMinNm = 380.0;
constexpr double kLambdaMaxNm = 780.0;
constexpr int kDenseSamples = 401; // 1 nm spacing, inclusive end points

struct Xyz { double x = 0.0, y = 0.0, z = 0.0; };
struct Rgb { double r = 0.0, g = 0.0, b = 0.0; };

// CIE 1931 2-degree colour matching functions, analytic multi-lobe Gaussian fit
// (Wyman, Sloan, Shirley, "Simple Analytic Approximations to the CIE XYZ Color Matching Functions", JCGT 2013).
// Input: wavelength in nm. Output: dimensionless xbar, ybar, zbar.
Xyz cieXyzFit(double lambdaNm);

// XYZ -> linear sRGB (IEC 61966-2-1 primaries, D65 reference white). No gamma.
Rgb xyzToLinearSrgb(const Xyz& xyz);

// Wavelength nodes [nm] and quadrature weights [nm] approximating  integral_380^780 f(lambda) dlambda.
struct SpectralGrid {
    std::vector<double> lambdaNm;
    std::vector<double> weightNm;
};
// Dense numerical reference: 401 nodes at 380, 381, ..., 780 nm, trapezoid weights (0.5 at both ends).
SpectralGrid makeDenseGrid();
// GPU configuration: N uniform midpoint nodes lambda_k = 380 + (k + 0.5) * 400 / N, weight 400 / N.
SpectralGrid makeMidpointGrid(int samples);

// Per-sample RGB weights (CMF * quadrature weight, converted to linear sRGB, divided by the white).
struct SpectralBasis {
    std::vector<double> lambdaNm;
    std::vector<Rgb> rgbWeight;
};
SpectralBasis makeSpectralBasis(const SpectralGrid& grid);

// Convenience: integrate an arbitrary spectrum sampled on basis.lambdaNm.
Rgb spectrumToRgb(const SpectralBasis& basis, const std::vector<double>& values);
}
