#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace feather {
class XorShift32 {
public:
    explicit XorShift32(std::uint32_t seed);
    std::uint32_t next();
private:
    std::uint32_t state_;
};
std::vector<float> makeNoise(std::uint32_t seed, std::uint32_t width, std::uint32_t height);
double integrateTrapezoid(const std::function<double(double)>& f, double a, double b, std::size_t samples);
}
