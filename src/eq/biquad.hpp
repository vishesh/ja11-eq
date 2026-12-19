#pragma once
#include "preset.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <utility>

namespace ja11 {
constexpr double radiansPerHz = 2 * std::numbers::pi / 48000.0;
struct Biquad {
    double b0, b1, b2, a0, a1, a2;
    double db(std::complex<double> z) const {
        return 20 * std::log10(std::abs((b0 + z * (b1 + z * b2)) / (a0 + z * (a1 + z * a2))));
    }
};

inline Biquad coefficients(const ja11::Band& b) {
    const double a = std::pow(10.0, b.gain / 400.0);
    const double c = std::cos(radiansPerHz * b.hz);
    const double alpha = std::sin(radiansPerHz * b.hz) / (2 * b.q / 100.0);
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
    const auto z = std::polar(1.0, -radiansPerHz * hz);
    double db = p.preamp / 10.0;
    for (const auto& band : p.bands) db += coefficients(band).db(z);
    return db;
}

inline std::pair<double, double> peakBandwidthHz(const Band& band) {
    // Map the analog half-gain frequencies through the same bilinear transform as the filter.
    const double halfInverseQ = 50.0 / band.q;
    const double ratio = std::hypot(1.0, halfInverseQ) + halfInverseQ;
    const double center = std::tan(radiansPerHz * band.hz / 2);
    return {2 * std::atan(center / ratio) / radiansPerHz, 2 * std::atan(center * ratio) / radiansPerHz};
}

inline int peakQFromEdge(int centerHz, double edgeHz, bool upper) {
    const double ratio = std::tan(radiansPerHz * edgeHz / 2) / std::tan(radiansPerHz * centerHz / 2);
    const double inverseQ = upper ? ratio - 1 / ratio : 1 / ratio - ratio;
    return static_cast<int>(std::lround(100 / std::clamp(inverseQ, 0.1, 10.0)));
}
}
