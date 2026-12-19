#include "autoeq.hpp"
#include "eq/biquad.hpp"
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace ja11 {
namespace {
// Interpolate in log frequency, matching the spacing of the fitting grid.
double sample(const Measurement& measurement, const std::vector<double>& values, double hz) {
    auto end = std::lower_bound(measurement.hz.begin(), measurement.hz.end(), hz);
    if (end == measurement.hz.begin()) return values.front();
    if (end == measurement.hz.end()) return values.back();
    const size_t i = end - measurement.hz.begin();
    if (*end == hz) return values[i];
    const double low = std::log(measurement.hz[i-1]);
    const double t = (std::log(hz) - low) / (std::log(measurement.hz[i]) - low);
    return std::lerp(values[i-1], values[i], t);
}

constexpr size_t points = 769;
using Curve = std::array<double, points>;

double dot(const Curve& a, const Curve& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.0);
}

void center(Curve& curve) {
    const double mean = std::accumulate(curve.begin(), curve.end(), 0.0) / points;
    for (double& db : curve) db -= mean;
}

struct FitGrid {
    std::array<std::complex<double>, points> z;
    Curve goal;
    bool relative;

    Curve response(const Band& band) const {
        Curve curve{};
        if (!band.gain) return curve;
        const auto filter = coefficients(band);
        for (size_t i = 0; i < points; ++i) curve[i] = filter.db(z[i]);
        if (relative) center(curve);
        return curve;
    }

    Curve residual(const Preset& preset) const {
        auto error = goal;
        for (const auto& band : preset.bands) {
            const auto curve = response(band);
            for (size_t i = 0; i < points; ++i) error[i] -= curve[i];
        }
        return error;
    }
};

// Fitting and error reporting sample the same goal at different frequencies.
struct FitGoal {
    const Measurement& source;
    const Measurement* target;
    bool relative;
    double lowHz = std::max({20., source.hz.front(), target ? target->hz.front() : 20.});
    double highHz = std::min({20000., source.hz.back(), target ? target->hz.back() : 20000.});

    double desired(double hz) const {
        if (!relative) return sample(source, source.correction, hz);
        return (target ? sample(*target, target->response, hz) : 0.) - sample(source, source.response, hz);
    }

    FitGrid makeGrid() const {
        FitGrid grid;
        grid.relative = relative;
        for (size_t i = 0; i < points; ++i) {
            const double hz = lowHz * std::pow(highHz / lowHz, double(i) / (points - 1));
            grid.z[i] = std::polar(1., -radiansPerHz * hz);
            grid.goal[i] = desired(hz);
        }
        // Measured SPL has an arbitrary offset. Remove it from the goal and each band.
        if (relative) center(grid.goal);
        return grid;
    }

    double rmsError(const Preset& preset) const {
        double mean = 0, squares = 0;
        constexpr int checks = 2048;
        for (int i = 0; i < checks; ++i) {
            const double hz = lowHz * std::pow(highHz / lowHz, (i + .5) / checks);
            const double error = desired(hz) - responseDb(preset, hz);
            const double delta = error - mean;
            mean += delta / (i + 1);
            squares += delta * (error - mean);
        }
        return std::sqrt(std::max(0., squares / checks + (relative ? 0. : mean * mean)));
    }
};

struct Candidate {
    Band band;
    std::array<float, points> curve;
    double energy;
};

std::vector<Candidate> seedFilters(const FitGrid& grid) {
    std::vector<Candidate> bank;
    // Spacing in warped frequency keeps narrow treble peaks within reach of a seed.
    const double low = std::tan(radiansPerHz * 20 / 2), high = std::tan(radiansPerHz * 20000 / 2);
    constexpr int intervals = 180;
    constexpr std::array shapes{Shape::Peak, Shape::LowShelf, Shape::HighShelf};
    constexpr std::array qValues{25, 70, 160, 400, 850};
    constexpr std::array gains{5, 20, 50, 90, 120};
    bank.reserve(shapes.size() * (intervals + 1) * qValues.size() * gains.size());
    for (auto shape : shapes) {
        for (int k = 0; k <= intervals; ++k) {
            const double warped = low * std::pow(high / low, double(k) / intervals);
            const int hz = std::lround(2 * std::atan(warped) / radiansPerHz);
            for (int q : qValues) {
                for (int gain : gains) {
                    Band band{hz, gain, q, shape};
                    const auto curve = grid.response(band);
                    auto& entry = bank.emplace_back();
                    entry.band = band;
                    std::copy(curve.begin(), curve.end(), entry.curve.begin());
                    entry.energy = dot(curve, curve);
                }
            }
        }
    }
    return bank;
}

// Boost and cut at the same frequency and Q have opposite dB responses.
Band bestSeed(const std::vector<Candidate>& bank, const Curve& error, Band incumbent, double loss) {
    const double energy = dot(error, error);
    for (const auto& candidate : bank) {
        const double projection = std::inner_product(error.begin(), error.end(), candidate.curve.begin(), 0.);
        const double score = energy + candidate.energy - 2 * std::abs(projection);
        if (score + 1e-10 >= loss) continue;
        loss = score;
        incumbent = candidate.band;
        if (projection < 0) incumbent.gain = -incumbent.gain;
    }
    return incumbent;
}

enum Parameter { Frequency, Gain, Quality };

int parameter(const Band& band, int axis) {
    if (axis == Frequency) return band.hz;
    if (axis == Gain) return band.gain;
    return band.q;
}

void setParameter(Band& band, int axis, double value) {
    auto rounded = [value](ValueRange range) {
        return std::lround(std::clamp<double>(value, range.minimum, range.maximum));
    };
    if (axis == Frequency) band.hz = rounded(frequencyRange);
    else if (axis == Gain) band.gain = rounded(gainRange);
    else band.q = rounded(qRange);
}

constexpr int parameters = 3 * bandCount;
using Vector = std::array<double, parameters>;
using Matrix = std::array<Vector, parameters>;

// Cholesky solve of the positive-definite damped normal equations.
Vector solve(Matrix matrix, Vector rhs, int n) {
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j <= i; ++j) {
            double v = matrix[i][j];
            for (int k = 0; k < j; ++k) v -= matrix[i][k] * matrix[j][k];
            matrix[i][j] = i == j ? std::sqrt(v) : v / matrix[j][j];
        }
        for (int j = 0; j < i; ++j) rhs[i] -= matrix[i][j] * rhs[j];
        rhs[i] /= matrix[i][i];
    }
    for (int i = n - 1; i >= 0; --i) {
        for (int j = i + 1; j < n; ++j) rhs[i] -= matrix[j][i] * rhs[j];
        rhs[i] /= matrix[i][i];
    }
    return rhs;
}

// Use the actual span after clamping so derivatives still work at the device limits.
Curve responseDerivative(const FitGrid& grid, Band band, int axis) {
    const int value = parameter(band, axis);
    const int step = axis == Frequency ? std::max(1, value / 300) : 1;
    auto lower = band, upper = band;
    setParameter(lower, axis, value - step);
    setParameter(upper, axis, value + step);
    const auto low = grid.response(lower), high = grid.response(upper);
    const double span = parameter(upper, axis) - parameter(lower, axis);
    Curve derivative;
    for (size_t i = 0; i < points; ++i) derivative[i] = (high[i] - low[i]) / span;
    return derivative;
}

// Refine overlapping filters together. Only device-representable improvements are accepted.
void refine(const FitGrid& grid, Preset& preset, int bands) {
    const int n = 3 * bands;
    double damping = 0.01;
    auto error = grid.residual(preset);
    double best = dot(error, error);
    for (int iter = 0; iter < 32 && best > 1e-10; ++iter) {
        std::array<Curve, parameters> jacobian;
        Matrix matrix{};
        Vector rhs{};
        for (int j = 0; j < n; ++j) {
            jacobian[j] = responseDerivative(grid, preset.bands[j / 3], j % 3);
            rhs[j] = dot(jacobian[j], error);
            for (int k = 0; k <= j; ++k) matrix[j][k] = dot(jacobian[j], jacobian[k]);
        }
        bool improved = false;
        for (int trial = 0; trial < 8; ++trial) {
            auto system = matrix;
            for (int j = 0; j < n; ++j) system[j][j] += damping * std::max(matrix[j][j], 1e-9);
            const auto step = solve(system, rhs, n);
            Preset candidate = preset;
            for (int j = 0; j < n; ++j) {
                auto& band = candidate.bands[j / 3];
                setParameter(band, j % 3, parameter(band, j % 3) + step[j]);
            }
            auto next = grid.residual(candidate);
            const double loss = dot(next, next);
            if (loss + 1e-10 < best) {
                preset = candidate;
                best = loss;
                error = next;
                damping = std::max(1e-5, damping / 3);
                improved = true;
                break;
            }
            damping *= 4;
        }
        if (!improved) break;
    }
}

Preset fitBands(const FitGrid& grid) {
    Preset preset;
    if (dot(grid.goal, grid.goal) <= 1e-10) return preset;

    // Add one filter at a time and refit all bands introduced so far.
    const auto bank = seedFilters(grid);
    for (int i = 0; i < bandCount; ++i) {
        const auto error = grid.residual(preset);
        preset.bands[i] = bestSeed(bank, error, preset.bands[i], dot(error, error));
        refine(grid, preset, i + 1);
    }

    // Revisit each choice now that the other filters can cover part of its range.
    for (int sweep = 0; sweep < 2; ++sweep) {
        const auto before = preset;
        for (auto& band : preset.bands) {
            const auto error = grid.residual(preset);
            auto without = grid.response(band);
            for (size_t i = 0; i < points; ++i) without[i] += error[i];
            const auto seed = bestSeed(bank, without, band, dot(error, error));
            if (seed != band) {
                band = seed;
                refine(grid, preset, bandCount);
            }
        }
        if (before == preset) break;
    }
    return preset;
}

double peakGain(const Preset& preset) {
    std::array<Biquad, bandCount> filters;
    std::transform(preset.bands.begin(), preset.bands.end(), filters.begin(), coefficients);
    auto response = [&](double hz) {
        const auto z = std::polar(1., -radiansPerHz * hz);
        double db = 0;
        for (const auto& filter : filters) db += filter.db(z);
        return db;
    };
    // Include the shelf plateaus outside the measurement range and refine resonant peaks.
    double maximum = std::max({0., response(0), response(24000)});
    for (const auto& band : preset.bands) maximum = std::max(maximum, response(band.hz));
    double prevHz = 0, middleHz = 1, prev = response(0), middle = response(1);
    for (int i = 1; i <= 2048; ++i) {
        const double hz = std::pow(24000., i / 2048.);
        const double db = response(hz);
        if (middle > prev && middle >= db) {
            double lo = prevHz, hi = hz;
            for (int k = 0; k < 14; ++k) {
                const double a = (2 * lo + hi) / 3, b = (lo + 2 * hi) / 3;
                if (response(a) < response(b)) lo = a;
                else hi = b;
            }
            maximum = std::max(maximum, response((lo + hi) / 2));
        }
        maximum = std::max(maximum, db);
        prevHz = middleHz;
        middleHz = hz;
        prev = middle;
        middle = db;
    }
    return maximum;
}

// A positive shelf and its complementary cut differ only by a constant level.
// For level-aligned fits we can trade one for the other to recover headroom.
double limitShelfBoost(Preset& preset, bool relative) {
    double peak = peakGain(preset);
    if (!relative || peak <= 12) return peak;
    for (auto& band : preset.bands) {
        if (band.shape == Shape::Peak || band.gain <= 0) continue;
        band.shape = band.shape == Shape::LowShelf ? Shape::HighShelf : Shape::LowShelf;
        band.gain = -band.gain;
        peak = peakGain(preset);
        if (peak <= 12) break;
    }
    return peak;
}
}

Preset fitMeasurement(const Measurement& source, const Measurement* target, bool flat, FitQuality* quality) {
    source.validate();
    if (target) target->validate();
    if (!target && !flat && source.correction.empty())
        throw std::runtime_error("This measurement needs a target. Choose Flat or load a target CSV.");

    const FitGoal goal{source, target, target || flat};
    auto preset = fitBands(goal.makeGrid());
    std::stable_sort(preset.bands.begin(), preset.bands.end(),
                     [](const Band& a, const Band& b) { return a.hz < b.hz; });
    const double peak = limitShelfBoost(preset, goal.relative);
    // Assess the fit before adding preamp attenuation for playback.
    const double rms = goal.rmsError(preset);
    preset.preamp = -std::min(120, int(std::ceil(peak * 10 - 1e-8)));
    if (quality) *quality = {rms, peak + preset.preamp / 10.};
    validate(preset);
    return preset;
}
}
