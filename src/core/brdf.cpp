#include "core/brdf.hpp"
#include <cmath>
#include <numbers>

namespace feather {
double ggxD(double cosThetaH, double alpha) {
    if (cosThetaH <= 0.0) return 0.0;
    const double a2 = alpha * alpha;
    const double c2 = cosThetaH * cosThetaH;
    const double denom = c2 * (a2 - 1.0) + 1.0;
    return a2 / (std::numbers::pi * denom * denom);
}

double smithG1(double cosTheta, double alpha) {
    if (cosTheta <= 0.0) return 0.0;
    const double a2 = alpha * alpha;
    return 2.0 * cosTheta / (cosTheta + std::sqrt(a2 + (1.0 - a2) * cosTheta * cosTheta));
}

std::optional<BrdfAtPoint> prepareBrdf(const Material& m, Vec3 n, Vec3 l, Vec3 v) {
    const double cosI = dot(n, l);
    const double cosO = dot(n, v);
    if (cosI <= 0.0 || cosO <= 0.0) return std::nullopt;
    const Vec3 h = normalize(l + v);
    const double cosH = dot(n, h);
    const double cosD = dot(l, h); // = dot(v, h)
    BrdfAtPoint out;
    out.cosThetaI = cosI;
    out.diffuse = m.diffuseAlbedo / std::numbers::pi;
    out.specularScale = ggxD(cosH, m.roughnessAlpha) * smithG1(cosI, m.roughnessAlpha) *
                        smithG1(cosO, m.roughnessAlpha) / (4.0 * cosI * cosO);
    out.multilayer = m.model == FilmModel::Multilayer;
    if (out.multilayer) out.stack = prepareStack(m.stack, cosD, m.thicknessScale);
    else out.film = prepareFilm(m.film, cosD);
    return out;
}
}
