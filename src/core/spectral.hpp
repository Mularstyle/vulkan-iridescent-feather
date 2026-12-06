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
#include <string_view>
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
// Experiment: fixed CMF-importance grid with N nodes (deterministic, no random numbers).
//   pdf      p(lambda) = (xbar + ybar + zbar)(lambda) / integral_380^780 (xbar + ybar + zbar) dlambda   [1/nm]
//   CDF      P(lambda) = integral_380^lambda p, tabulated on the dense 1 nm grid (trapezoid), inverted linearly
//   node     lambda_k = P^-1((k + 0.5) / N)          (midpoint in probability u = P(lambda), not in nm)
//   weight   w_k = 1 / (N p(lambda_k))  [nm]        (importance weight)
// Why this weight: with u = P(lambda), integral f(l) cmf(l) dl = integral_0^1 f cmf / p du, and the nodes are the
// midpoint rule in u, so the error is second order as long as f cmf / p is smooth in u. cmf_c / p <= total is
// bounded, so the tiny p near 380/780 nm does not blow up the RGB weights (cmf_c * w_k). The weights alone do NOT
// sum to 400 nm (1/p is large in the tails); makeSpectralBasis white-balances per grid, so a flat spectrum still
// maps to exact gray. A first version used stratum widths P^-1((k+1)/N) - P^-1(k/N) as weights: that is a
// first-order Riemann sum (node not centred in nm) and measured far worse (relRMSE 4.0 % at N = 50).
SpectralGrid makeCmfImportanceGrid(int samples);

// Experiment: N-point Gauss-Legendre quadrature mapped to [380, 780] nm.
//   x_i = roots of the Legendre polynomial P_N on [-1, 1] (Newton iteration), w_i = 2 / ((1 - x_i^2) P_N'(x_i)^2)
//   lambda_i = 580 + 200 x_i [nm],  weight_i = 200 w_i [nm]   (weights sum to 400 nm)
// Exact for polynomial integrands up to degree 2N - 1; no knowledge of the CMFs or of the film.
SpectralGrid makeGaussLegendreGrid(int samples);

// Which N-sample grid the GPU configurations / CPU cross-checks use.
//   Midpoint      : uniform midpoint (default)
//   CmfImportance : makeCmfImportanceGrid
//   GaussLegendre : makeGaussLegendreGrid
//   Optimized     : uniform midpoint nodes, per-channel weights fitted to the material (core/sample_basis.hpp);
//                   makeSampleGrid returns only its nodes, the weights come from makeSampleBasis.
enum class GridKind { Midpoint, CmfImportance, GaussLegendre, Optimized };
SpectralGrid makeSampleGrid(GridKind kind, int samples);
const char* gridName(GridKind kind);       // "uniform", "cmf", "gauss", "optimized" (CLI / JSON spelling)
GridKind gridFromName(std::string_view n); // inverse of gridName; throws std::invalid_argument

// Per-sample RGB weights (CMF * quadrature weight, converted to linear sRGB, divided by the white).
struct SpectralBasis {
    std::vector<double> lambdaNm;
    std::vector<Rgb> rgbWeight;
};
SpectralBasis makeSpectralBasis(const SpectralGrid& grid);

// Convenience: integrate an arbitrary spectrum sampled on basis.lambdaNm.
Rgb spectrumToRgb(const SpectralBasis& basis, const std::vector<double>& values);
}
