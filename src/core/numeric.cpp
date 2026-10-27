#include "core/numeric.hpp"
#include <cmath>
#include <stdexcept>
namespace feather {
XorShift32::XorShift32(std::uint32_t seed) : state_(seed) {
    if (seed == 0) throw std::invalid_argument("Noise seed must be nonzero");
}
std::uint32_t XorShift32::next() {
    state_ ^= state_ << 13;
    state_ ^= state_ >> 17;
    state_ ^= state_ << 5;
    return state_;
}
std::vector<float> makeNoise(std::uint32_t seed, std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || width > 4096 || height > 4096)
        throw std::invalid_argument("Noise dimensions must be in [1, 4096]");
    XorShift32 rng(seed);
    std::vector<float> values(static_cast<std::size_t>(width) * height);
    for (auto& value : values) value = static_cast<float>(rng.next() >> 8) / 16777216.0f;
    return values;
}
double integrateTrapezoid(const std::function<double(double)>& f, double a, double b, std::size_t samples) {
    if (!f || !std::isfinite(a) || !std::isfinite(b) || b <= a || samples < 2 || samples > 1000000)
        throw std::invalid_argument("Integration requires finite increasing bounds and 2..1000000 samples");
    const double step = (b - a) / static_cast<double>(samples - 1);
    double sum = 0.;
    for (std::size_t i = 0; i < samples; ++i) {
        const double value = f(i == samples - 1 ? b : a + step * static_cast<double>(i));
        if (!std::isfinite(value)) throw std::invalid_argument("Spectrum contains a nonfinite value");
        sum += value * ((i == 0 || i == samples - 1) ? 0.5 : 1.0);
    }
    const double integral = sum * step;
    if (!std::isfinite(integral)) throw std::invalid_argument("Integration overflowed");
    return integral;
}
}
