#include "core/sample_basis.hpp"
#include "core/thinfilm.hpp"
#include <cmath>
#include <stdexcept>
#include <utility>

namespace feather {
namespace {
std::vector<double> range(double first, double last, double step) {
    std::vector<double> out;
    for (int i = 0;; ++i) {
        const double v = first + i * step;
        if (v > last + 1e-9) break;
        out.push_back(v);
    }
    return out;
}

// Solve the dense linear system M x = b (M row-major n x n) by Gaussian elimination with partial pivoting.
std::vector<double> solve(std::vector<double> M, std::vector<double> b) {
    const std::size_t n = b.size();
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        for (std::size_t r = col + 1; r < n; ++r)
            if (std::abs(M[r * n + col]) > std::abs(M[pivot * n + col])) pivot = r;
        if (std::abs(M[pivot * n + col]) < 1e-300) throw std::runtime_error("Optimized weights: singular system");
        if (pivot != col) {
            for (std::size_t c = 0; c < n; ++c) std::swap(M[col * n + c], M[pivot * n + c]);
            std::swap(b[col], b[pivot]);
        }
        for (std::size_t r = col + 1; r < n; ++r) {
            const double f = M[r * n + col] / M[col * n + col];
            if (f == 0.0) continue;
            for (std::size_t c = col; c < n; ++c) M[r * n + c] -= f * M[col * n + c];
            b[r] -= f * b[col];
        }
    }
    std::vector<double> x(n);
    for (std::size_t i = n; i-- > 0;) {
        double s = b[i];
        for (std::size_t c = i + 1; c < n; ++c) s -= M[i * n + c] * x[c];
        x[i] = s / M[i * n + i];
    }
    return x;
}

// RGB of one spectrum through a basis.
Rgb integrate(const SpectralBasis& basis, const Material& m, double s, double c) {
    Rgb out;
    for (std::size_t k = 0; k < basis.lambdaNm.size(); ++k) {
        const double r = materialReflectance(m, s, c, basis.lambdaNm[k]);
        out.r += r * basis.rgbWeight[k].r;
        out.g += r * basis.rgbWeight[k].g;
        out.b += r * basis.rgbWeight[k].b;
    }
    return out;
}
}

SpectrumSet trainingSet() { return {range(0.90, 1.10, 0.01), range(0.05, 1.00, 0.05)}; }
SpectrumSet heldOutInsideSet() { return {range(0.905, 1.095, 0.01), range(0.075, 0.975, 0.05)}; }
SpectrumSet heldOutOutsideSet() {
    auto s = range(0.70, 0.85, 0.025);
    for (double v : range(1.15, 1.30, 0.025)) s.push_back(v);
    return {s, range(0.05, 1.00, 0.05)};
}

double materialReflectance(const Material& m, double scale, double cosTheta, double lambdaNm) {
    if (m.model == FilmModel::Multilayer) return multilayerReflectance(m.stack, cosTheta, lambdaNm, scale);
    ThinFilm film = m.film;
    film.thicknessNm *= scale; // same rule as the scene: d = d0 * thicknessScale
    return airyReflectance(film, cosTheta, lambdaNm);
}

SpectralBasis makeOptimizedBasis(int samples, const Material& material, double ridge) {
    const SpectralGrid nodes = makeMidpointGrid(samples); // validates samples
    const SpectralBasis start = makeSpectralBasis(nodes);  // W0, already white-balanced
    const SpectralBasis dense = makeSpectralBasis(makeDenseGrid());
    const SpectrumSet set = trainingSet();
    const std::size_t n = static_cast<std::size_t>(samples);

    // A (rows = training spectra, cols = nodes) and dense targets T (rows x 3).
    std::vector<std::vector<double>> A;
    std::vector<Rgb> T;
    for (double s : set.scales)
        for (double c : set.cosines) {
            std::vector<double> row(n);
            for (std::size_t k = 0; k < n; ++k) row[k] = materialReflectance(material, s, c, nodes.lambdaNm[k]);
            A.push_back(std::move(row));
            T.push_back(integrate(dense, material, s, c));
        }
    // Normal matrix G = A^T A and the ridge scale mu = ridge * trace(G) / N.
    std::vector<double> G(n * n, 0.0);
    for (const auto& row : A)
        for (std::size_t a = 0; a < n; ++a)
            for (std::size_t b = 0; b < n; ++b) G[a * n + b] += row[a] * row[b];
    double trace = 0.0;
    for (std::size_t a = 0; a < n; ++a) trace += G[a * n + a];
    const double mu = ridge * trace / static_cast<double>(n);

    SpectralBasis out;
    out.lambdaNm = nodes.lambdaNm;
    out.rgbWeight.resize(n);
    for (int channel = 0; channel < 3; ++channel) {
        auto pick = [channel](const Rgb& v) { return channel == 0 ? v.r : channel == 1 ? v.g : v.b; };
        // KKT system [G + mu I, 1; 1^T, 0] [W; nu] = [A^T t + mu W0; 1].
        const std::size_t m = n + 1;
        std::vector<double> K(m * m, 0.0), rhs(m, 0.0);
        for (std::size_t a = 0; a < n; ++a) {
            for (std::size_t b = 0; b < n; ++b) K[a * m + b] = G[a * n + b];
            K[a * m + a] += mu;
            K[a * m + n] = 1.0;
            K[n * m + a] = 1.0;
            const double w0 = pick(start.rgbWeight[a]);
            double atb = 0.0;
            for (std::size_t j = 0; j < A.size(); ++j) atb += A[j][a] * pick(T[j]);
            rhs[a] = atb + mu * w0;
        }
        rhs[n] = 1.0; // sum_k W_kc = 1: flat L = 1 -> exactly 1 in every channel
        const std::vector<double> x = solve(std::move(K), std::move(rhs));
        for (std::size_t k = 0; k < n; ++k) {
            Rgb& w = out.rgbWeight[k];
            (channel == 0 ? w.r : channel == 1 ? w.g : w.b) = x[k];
        }
    }
    return out;
}

SpectralBasis makeSampleBasis(GridKind kind, int samples, const Material& material) {
    if (kind == GridKind::Optimized) return makeOptimizedBasis(samples, material);
    return makeSpectralBasis(makeSampleGrid(kind, samples));
}

double basisRelRmse(const SpectralBasis& basis, const Material& material, const SpectrumSet& set) {
    const SpectralBasis dense = makeSpectralBasis(makeDenseGrid());
    double err = 0.0, ref = 0.0;
    for (double s : set.scales)
        for (double c : set.cosines) {
            const Rgb p = integrate(basis, material, s, c), t = integrate(dense, material, s, c);
            err += (p.r - t.r) * (p.r - t.r) + (p.g - t.g) * (p.g - t.g) + (p.b - t.b) * (p.b - t.b);
            ref += t.r * t.r + t.g * t.g + t.b * t.b;
        }
    return std::sqrt(err / ref);
}
}
