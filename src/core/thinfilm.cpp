#include "core/thinfilm.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace feather {
namespace {
// cos(theta_j) inside medium j from the Snell invariant s = n0 sin(theta0).
// Principal complex sqrt keeps Re >= 0, i.e. the transmitted wave travels into the layer.
Complex cosInMedium(Complex nJ, double snellInvariant) {
    const Complex sinJ = snellInvariant / nJ;
    return std::sqrt(Complex(1.0) - sinJ * sinJ);
}
double clampCos(double c) { return std::clamp(c, 0.0, 1.0); }
}

Complex fresnelS(Complex nI, Complex cosI, Complex nT, Complex cosT) {
    return (nI * cosI - nT * cosT) / (nI * cosI + nT * cosT);
}

Complex fresnelP(Complex nI, Complex cosI, Complex nT, Complex cosT) {
    return (nT * cosI - nI * cosT) / (nT * cosI + nI * cosT);
}

FilmAtAngle prepareFilm(const ThinFilm& film, double cosTheta0) {
    const double c0 = clampCos(cosTheta0);
    const double s = film.ambientIndex * std::sqrt(1.0 - c0 * c0); // n0 sin(theta0)
    const Complex n0(film.ambientIndex), n1(film.filmIndex), n2(film.baseIndex);
    const Complex cos0(c0), cos1 = cosInMedium(n1, s), cos2 = cosInMedium(n2, s);
    FilmAtAngle out;
    out.r01s = fresnelS(n0, cos0, n1, cos1);
    out.r01p = fresnelP(n0, cos0, n1, cos1);
    out.r12s = fresnelS(n1, cos1, n2, cos2);
    out.r12p = fresnelP(n1, cos1, n2, cos2);
    // Film is lossless and denser than air, so cos1 is real.
    out.phaseNm = 4.0 * std::numbers::pi * film.filmIndex * film.thicknessNm * cos1.real();
    return out;
}

double FilmAtAngle::reflectance(double lambdaNm) const {
    const Complex e = std::polar(1.0, phaseNm / lambdaNm); // e^{i delta}
    const Complex rs = (r01s + r12s * e) / (1.0 + r01s * r12s * e);
    const Complex rp = (r01p + r12p * e) / (1.0 + r01p * r12p * e);
    return 0.5 * (std::norm(rs) + std::norm(rp)); // norm = |z|^2
}

double airyReflectance(const ThinFilm& film, double cosTheta0, double lambdaNm) {
    return prepareFilm(film, cosTheta0).reflectance(lambdaNm);
}

Multilayer featherMultilayer() {
    const Complex keratin(1.56, 0.0), melanin(1.80, 0.20);
    Multilayer m;
    m.layers[m.layerCount++] = {keratin, 120.0};          // cortex
    for (int k = 0; k < 3; ++k) {
        m.layers[m.layerCount++] = {melanin, 83.0};       // 1.80 * 83 = 149 nm optical thickness
        m.layers[m.layerCount++] = {keratin, 96.0};       // 1.56 * 96 = 150 nm
    }
    m.substrateIndex = melanin;
    return m;
}

Multilayer singleFilmStack(const ThinFilm& film) {
    Multilayer m;
    m.ambientIndex = film.ambientIndex;
    m.layers[m.layerCount++] = {Complex(film.filmIndex), film.thicknessNm};
    m.substrateIndex = film.baseIndex;
    return m;
}

StackAtAngle prepareStack(const Multilayer& stack, double cosTheta0, double thicknessScale) {
    const double c0 = clampCos(cosTheta0);
    const double s = stack.ambientIndex * std::sqrt(1.0 - c0 * c0); // Snell invariant n0 sin(theta0)
    StackAtAngle out;
    out.layerCount = stack.layerCount;
    Complex nPrev(stack.ambientIndex), cosPrev(c0);
    for (int j = 0; j <= stack.layerCount; ++j) {
        const bool substrate = j == stack.layerCount;
        const Complex n = substrate ? stack.substrateIndex : stack.layers[j].index;
        const Complex c = cosInMedium(n, s);
        out.rs[j] = fresnelS(nPrev, cosPrev, n, c);
        out.rp[j] = fresnelP(nPrev, cosPrev, n, c);
        if (!substrate) out.phaseNm[j] = 4.0 * std::numbers::pi * n * c * (stack.layers[j].thicknessNm * thicknessScale);
        nPrev = n;
        cosPrev = c;
    }
    return out;
}

double StackAtAngle::reflectance(double lambdaNm) const {
    Complex Rs = rs[layerCount], Rp = rp[layerCount];
    for (int j = layerCount - 1; j >= 0; --j) {
        // e^{i delta} = e^{-Im delta} (cos Re delta + i sin Re delta)
        const Complex delta = phaseNm[j] / lambdaNm;
        const Complex e = std::polar(std::exp(-delta.imag()), delta.real());
        Rs = (rs[j] + Rs * e) / (1.0 + rs[j] * Rs * e);
        Rp = (rp[j] + Rp * e) / (1.0 + rp[j] * Rp * e);
    }
    return 0.5 * (std::norm(Rs) + std::norm(Rp));
}

double multilayerReflectance(const Multilayer& stack, double cosTheta0, double lambdaNm, double thicknessScale) {
    return prepareStack(stack, cosTheta0, thicknessScale).reflectance(lambdaNm);
}

double bareBaseReflectance(const ThinFilm& film, double cosTheta0) {
    const double c0 = clampCos(cosTheta0);
    const double s = film.ambientIndex * std::sqrt(1.0 - c0 * c0);
    const Complex n0(film.ambientIndex), n2(film.baseIndex);
    const Complex cos0(c0), cos2 = cosInMedium(n2, s);
    return 0.5 * (std::norm(fresnelS(n0, cos0, n2, cos2)) + std::norm(fresnelP(n0, cos0, n2, cos2)));
}
}
