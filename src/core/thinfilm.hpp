#pragma once
// Single thin film (Airy) reflectance: ambient (0) / film (1) / base (2).
//
//   r = (r01 + r12 e^{i delta}) / (1 + r01 r12 e^{i delta})            per polarisation s and p
//   delta = (4 pi / lambda) * n1 * d * cos(theta1)                       round-trip phase in the film
//   R = 0.5 * (|r_s|^2 + |r_p|^2)                                        unpolarised light
//
// Fresnel amplitude coefficients (complex indices allowed, e^{-i omega t} convention, n = n' + i k):
//   r_s = (n_i cos_i - n_t cos_t) / (n_i cos_i + n_t cos_t)
//   r_p = (n_t cos_i - n_i cos_t) / (n_t cos_i + n_i cos_t)
// Snell invariant: n0 sin(theta0) = n_j sin(theta_j); cos(theta_j) = sqrt(1 - (n0 sin(theta0) / n_j)^2), complex sqrt.
//
// Units: wavelength and thickness both in nm (only their ratio matters). Angles are measured from the
// interface normal of the microfacet (the half vector h in the BRDF). Indices are non-dispersive (constant over lambda).
#include <array>
#include <complex>

namespace feather {
using Complex = std::complex<double>;

struct ThinFilm {
    double ambientIndex = 1.0;            // air
    double filmIndex = 1.56;              // keratin cortex
    double thicknessNm = 380.0;           // film thickness d
    Complex baseIndex{1.80, 0.20};        // melanin-like absorbing base, n + i k
};

Complex fresnelS(Complex nI, Complex cosI, Complex nT, Complex cosT);
Complex fresnelP(Complex nI, Complex cosI, Complex nT, Complex cosT);

// Everything that depends on angle but not on wavelength, computed once per shading point.
struct FilmAtAngle {
    Complex r01s, r01p, r12s, r12p;
    double phaseNm = 0.0; // = 4 pi n1 d cos(theta1) [nm]; delta = phaseNm / lambdaNm [rad]
    double reflectance(double lambdaNm) const;
};
// cosTheta0: cosine of the incidence angle in the ambient medium, clamped to [0, 1].
FilmAtAngle prepareFilm(const ThinFilm& film, double cosTheta0);
double airyReflectance(const ThinFilm& film, double cosTheta0, double lambdaNm);
// Reflectance of the bare base (ambient -> base) with no film: the d = 0 limit of the Airy formula.
double bareBaseReflectance(const ThinFilm& film, double cosTheta0);

// ---------------------------------------------------------------------------------------------------------------
// Multilayer stack: ambient (0) / layers 1..L / substrate (L+1), every layer may absorb (complex index).
//
// Recursive Airy / Rouard formula, equivalent to the 2x2 characteristic (transfer) matrix method for reflection:
//   R_{L}   = r_{L,L+1}                                                        last interface
//   R_{j-1} = (r_{j-1,j} + R_j e^{i delta_j}) / (1 + r_{j-1,j} R_j e^{i delta_j}),  j = L .. 1
//   delta_j = (4 pi / lambda) n_j d_j cos(theta_j)      complex when layer j absorbs: |e^{i delta}| = e^{-Im delta} < 1
//   r = R_0 per polarisation; R = 0.5 (|r_s|^2 + |r_p|^2)
// With L = 1 this is exactly the Airy formula above; with all d_j = 0 it collapses to the bare ambient/substrate
// Fresnel reflection (tested). Units and angle conventions as for the single film.
struct Layer {
    Complex index;            // n + i k
    double thicknessNm = 0.0;
};
constexpr int kMaxLayers = 12;
struct Multilayer {
    double ambientIndex = 1.0;
    int layerCount = 0;
    std::array<Layer, kMaxLayers> layers{};   // [0] = top (ambient side)
    Complex substrateIndex{1.80, 0.20};
};
// Feather-inspired stack: keratin cortex + 3 x (melanin, keratin) on a melanin substrate. Every layer is a
// quarter wave at lambda0 = 600 nm, normal incidence: n d ~ 150 nm (1.56 * 120 = 187 for the cortex).
Multilayer featherMultilayer();
// One-layer stack equivalent to a ThinFilm (for the "1 layer == Airy" test).
Multilayer singleFilmStack(const ThinFilm& film);

struct StackAtAngle {
    int layerCount = 0;
    std::array<Complex, kMaxLayers + 1> rs{}, rp{}; // r_{j,j+1}, j = 0..L
    std::array<Complex, kMaxLayers> phaseNm{};     // 4 pi n_j d_j cos(theta_j) [nm], delta_j = phaseNm / lambda
    double reflectance(double lambdaNm) const;
};
// thicknessScale multiplies every layer thickness (per-barb variation; 0 = bare substrate).
StackAtAngle prepareStack(const Multilayer& stack, double cosTheta0, double thicknessScale = 1.0);
double multilayerReflectance(const Multilayer& stack, double cosTheta0, double lambdaNm, double thicknessScale = 1.0);
}
