#pragma once
// Feather-inspired spectral BRDF  [1/sr]:
//
//   f(lambda) = rho_d / pi  +  D(h) * G(l, v) * R_Airy(theta_d, lambda) / (4 cos(theta_i) cos(theta_o))
//
//   n        : macro surface normal (world space, unit)
//   l, v     : unit directions from the shading point toward the light / viewer (world space)
//   h        : half vector normalize(l + v); microfacet normal of the specular lobe
//   theta_i  : angle(n, l), theta_o : angle(n, v), theta_d : angle(l, h) = Fresnel angle on the microfacet
//   D        : GGX / Trowbridge-Reitz normal distribution, roughness alpha
//   G        : separable Smith masking-shadowing for GGX, G = G1(l) G1(v)
//   R_Airy   : thin-film reflectance (thinfilm.hpp) - the ONLY wavelength-dependent term; with
//              FilmModel::Multilayer it is replaced by the multilayer reflectance R_stack(theta_d, lambda)
//   rho_d    : small spectrally flat diffuse albedo standing in for light leaving the dark melanin base
#include "core/thinfilm.hpp"
#include "core/vec3.hpp"
#include <optional>

namespace feather {
enum class FilmModel { Airy, Multilayer };
struct Material {
    FilmModel model = FilmModel::Airy;  // which R(theta_d, lambda) the specular lobe uses
    ThinFilm film;                      // single film (Airy model); film.thicknessNm = d0
    Multilayer stack = featherMultilayer(); // multilayer model
    double thicknessScale = 1.0;        // multilayer only: scales every layer (per-barb variation)
    double roughnessAlpha = 0.30;  // GGX alpha (= perceptual roughness squared)
    double diffuseAlbedo = 0.02;   // rho_d, dimensionless
};

// GGX normal distribution [1/sr]; cosThetaH = dot(n, h). Normalised: integral D cos(theta_h) d omega = 1.
double ggxD(double cosThetaH, double alpha);
// Smith G1 for GGX, cosTheta = dot(n, direction).
double smithG1(double cosTheta, double alpha);

// Angle-dependent, wavelength-independent part of the BRDF at one shading point.
struct BrdfAtPoint {
    double diffuse = 0.0;        // rho_d / pi
    double specularScale = 0.0;  // D G / (4 cos_i cos_o)
    double cosThetaI = 0.0;      // dot(n, l), needed for irradiance
    bool multilayer = false;
    FilmAtAngle film;            // thin film evaluated at theta_d (Airy model)
    StackAtAngle stack;          // multilayer evaluated at theta_d (Multilayer model)
    double reflectance(double lambdaNm) const { return multilayer ? stack.reflectance(lambdaNm) : film.reflectance(lambdaNm); }
    double eval(double lambdaNm) const { return diffuse + specularScale * reflectance(lambdaNm); }
};
// Returns nullopt when light or viewer is below the surface (BRDF contributes nothing).
std::optional<BrdfAtPoint> prepareBrdf(const Material& material, Vec3 n, Vec3 l, Vec3 v);
}
