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
}
