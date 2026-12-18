#pragma once
#include "preset.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace ja11 {
constexpr double factor = 2 * std::numbers::pi / 48000.0;
struct Biquad {
    double b0, b1, b2, a0, a1, a2;
    double db(std::complex<double> z) const {
        return 20 * std::log10(std::abs((b0 + z * (b1 + z * b2)) / (a0 + z * (a1 + z * a2))));
    }
};

inline Biquad coefficients(const ja11::Band& b) {
    const double a = std::pow(10.0, b.gain / 400.0);
    const double c = std::cos(factor * b.hz);
    const double alpha = std::sin(factor * b.hz) / (2 * b.q / 100.0);
    if (b.shape == ja11::Shape::Peak)
        return {1 + alpha*a, -2*c, 1 - alpha*a, 1 + alpha/a, -2*c, 1 - alpha/a};
    const double s = 2 * std::sqrt(a) * alpha;
    const double plus = a + 1, minus = a - 1;
    if (b.shape == ja11::Shape::LowShelf)
        return {a*(plus-minus*c+s), 2*a*(minus-plus*c), a*(plus-minus*c-s),
                plus+minus*c+s, -2*(minus+plus*c), plus+minus*c-s};
    return {a*(plus+minus*c+s), -2*a*(minus+plus*c), a*(plus+minus*c-s),
            plus-minus*c+s, 2*(minus-plus*c), plus-minus*c-s};
}

inline double responseDb(const Preset& p, double hz) {
    const auto z = std::polar(1.0, -factor * hz);
    double db = p.preamp / 10.0;
    for (const auto& band : p.bands) db += coefficients(band).db(z);
    return db;
}
}
