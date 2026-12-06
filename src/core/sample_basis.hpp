#pragma once
// Per-sample RGB weights for one N-sample configuration (CPU reference cross-checks and GPU buffers use the same).
//
// Grids with one scalar weight per node (uniform midpoint, CMF importance, Gauss-Legendre) go through
// makeSpectralBasis. The "optimized" kind keeps the uniform midpoint nodes but fits a separate weight per node AND
// per colour channel (3N numbers) so that the N-sample sum reproduces the dense 401-sample RGB of a training set of
// reflectance spectra taken from the material itself:
//
//   training spectra  R_j(lambda) = R(lambda; thickness scale s_j, cos theta_d = c_j)      (film or multilayer)
//   target            T_jc = sum_i R_j(lambda_i) D_ic          (D = dense basis, i = 1..401, c = R, G, B)
//   prediction        P_jc = sum_k R_j(lambda_k) W_kc          (k = 1..N midpoint nodes)
//   minimise          sum_j (P_jc - T_jc)^2 + mu sum_k (W_kc - W0_kc)^2     subject to  sum_k W_kc = 1
//
// W0 = midpoint basis (ridge pulls toward it), mu = kRidge * trace(A^T A) / N. The constraint keeps a spectrally flat
// L = 1 mapping to exactly (1, 1, 1) (diffuse term, rachis, sanity test). Solved per channel as an (N+1) KKT system.
#include "core/brdf.hpp"
#include "core/spectral.hpp"
#include <vector>

namespace feather {
// Thickness scales and cos(theta_d) values of a spectrum set.
struct SpectrumSet {
    std::vector<double> scales;
    std::vector<double> cosines;
};
SpectrumSet trainingSet();          // s = 0.90..1.10 step 0.01, cos = 0.05..1.00 step 0.05 (feather range: 0.92..1.08)
SpectrumSet heldOutInsideSet();     // s = 0.905..1.095 step 0.01, cos = 0.075..0.975 step 0.05 (between training points)
SpectrumSet heldOutOutsideSet();    // s = 0.70..0.85 and 1.15..1.30 step 0.025: thicknesses never seen in training

// Specular reflectance spectrum of the material's active model at thickness scale s and incidence cosine c.
double materialReflectance(const Material& material, double scale, double cosTheta, double lambdaNm);

constexpr double kRidge = 1e-6;
SpectralBasis makeOptimizedBasis(int samples, const Material& material, double ridge = kRidge);
// Dispatch: optimized -> makeOptimizedBasis, otherwise makeSpectralBasis(makeSampleGrid(kind, samples)).
SpectralBasis makeSampleBasis(GridKind kind, int samples, const Material& material);

// Global relative RMSE of the RGB of every spectrum in `set` versus the dense 401-sample RGB:
// sqrt( sum (P - T)^2 / sum T^2 ) over spectra and channels.
double basisRelRmse(const SpectralBasis& basis, const Material& material, const SpectrumSet& set);
}
