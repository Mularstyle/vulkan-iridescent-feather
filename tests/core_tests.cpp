#include "core/numeric.hpp"
#include "app/options.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

void require(bool value) { if (!value) throw std::runtime_error("assertion failed"); }
template<class F> void rejects(F action) {
    bool rejected = false;
    try { action(); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected);
}
int main() {
    int failures = 0;
    auto test = [&](const char* name, auto action) {
        try { action(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << name << ": " << e.what() << '\n'; }
    };
    test("seeded generator matches independent xorshift32 fixture", [] {
        feather::XorShift32 rng(1);
        require(rng.next() == 270369u);
        require(rng.next() == 67634689u);
        require(rng.next() == 2647435461u);
    });
    test("zero seed is rejected", [] { rejects([] { feather::XorShift32 rng(0); }); });
    test("noise repeats and stays in the unit interval", [] {
        auto a = feather::makeNoise(123, 16, 8);
        require(a == feather::makeNoise(123, 16, 8));
        require(a != feather::makeNoise(124, 16, 8));
        require(a.size() == 128);
        for (float x : a) require(x >= 0.f && x < 1.f);
    });
    test("invalid noise dimensions reject before allocation", [] {
        rejects([] { feather::makeNoise(1, 0, 8); });
        rejects([] { feather::makeNoise(1, 8, 0); });
        rejects([] { feather::makeNoise(1, 4097, 8); });
        rejects([] { feather::makeNoise(1, 8, 0xffffffffu); });
    });
    test("dense integration reproduces analytic constant and linear integrals", [] {
        require(std::abs(feather::integrateTrapezoid([](double) { return 2.; }, 380., 780., 401) - 800.) < 1e-9);
        require(std::abs(feather::integrateTrapezoid([](double x) { return x; }, 380., 780., 401) - 232000.) < 1e-8);
        require(std::abs(feather::integrateTrapezoid([](double x) { return x; }, 380., 780., 8) - 232000.) < 1e-8);
    });
    test("invalid and nonfinite integration input is rejected", [] {
        rejects([] { feather::integrateTrapezoid([](double) { return 1.; }, 780, 380, 401); });
        rejects([] { feather::integrateTrapezoid([](double) { return 1.; }, 380, 780, 1); });
        rejects([] { feather::integrateTrapezoid([](double) { return 1.; }, 380, 780, 1000001); });
        rejects([] { feather::integrateTrapezoid([](double) { return 1.; }, 0, std::numeric_limits<double>::infinity(), 4); });
        rejects([] { feather::integrateTrapezoid([](double) { return std::numeric_limits<double>::quiet_NaN(); }, 380, 780, 401); });
    });
    test("viewer options preserve finite-run and explicit GPU selection", [] {
        std::array<std::string_view, 7> args{"--frames", "90", "--width", "960", "--gpu-name", "test gpu", "--exercise-window"};
        auto options = feather::parseOptions(args);
        require(options.frames == 90 && options.width == 960 && options.gpuName == "test gpu" && options.exerciseWindow);
    });
    test("benchmark options parse directory, warm-up, frames and samples", [] {
        std::array<std::string_view, 8> args{"--benchmark", "out/dir", "--warmup", "0", "--frames", "5", "--samples", "401"};
        auto options = feather::parseOptions(args);
        require(options.benchmarkDir == "out/dir" && options.warmup == 0 && options.frames == 5 && options.samples == 401 && !options.sizeSet);
        std::array bad{std::string_view("--samples"), std::string_view("12")};
        rejects([&] { feather::parseOptions(bad); });
    });
    test("bad viewer arguments fail before Vulkan startup", [] {
        for (auto value : {"0", "-1", "abc", "9999999999999999999999999"}) {
            std::array args{std::string_view("--frames"), std::string_view(value)};
            rejects([&] { feather::parseOptions(args); });
        }
        std::array missing{std::string_view("--gpu-name")};
        rejects([&] { feather::parseOptions(missing); });
        std::array unknown{std::string_view("--unknown")};
        rejects([&] { feather::parseOptions(unknown); });
        std::array tooSmall{std::string_view("--height"), std::string_view("1")};
        rejects([&] { feather::parseOptions(tooSmall); });
    });
    return failures == 0 ? 0 : 1;
}
