#include "autoeq.hpp"
#include "biquad.hpp"
#include <algorithm>
#include <cctype>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace ja11 {
std::vector<Headphone> headphoneIndex(const std::string& markdown) {
    std::istringstream input(markdown);
    std::vector<Headphone> entries;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (!line.starts_with("- [") || !line.ends_with(')')) continue;
        const auto split = line.rfind("](./");
        if (split == std::string::npos || split <= 3) continue;
        auto path = line.substr(split + 4, line.size() - split - 5);
        if (path.find('/') == std::string::npos || path.find("..") != std::string::npos ||
            path.find_first_of("?#\\\r\n ") != std::string::npos) continue;
        entries.push_back({line.substr(3, split - 3), path});
    }
    if (entries.empty()) throw std::runtime_error("The download has no AutoEq headphone entries.");
    return entries;
}

static std::vector<std::string> splitRow(std::string line) {
    std::replace(line.begin(), line.end(), '\t', ',');
    std::istringstream stream(line);
    std::vector<std::string> cells;
    for (std::string cell; std::getline(stream, cell, ',');) {
        const auto first = cell.find_first_not_of(" \r");
        cells.push_back(first == std::string::npos ? "" :
            cell.substr(first, cell.find_last_not_of(" \r") - first + 1));
    }
    return cells;
}

static double number(const std::string& cell) {
    std::istringstream in(cell);
    in.imbue(std::locale::classic());
    double value;
    char extra;
    if (!(in >> value) || in >> extra || !std::isfinite(value))
        throw std::runtime_error("Invalid number in response data.");
    return value;
}

static void validateMeasurement(const Measurement& m) {
    if (m.hz.size() != m.response.size() ||
        (!m.correction.empty() && m.hz.size() != m.correction.size()))
        throw std::runtime_error("Each frequency needs a corresponding response level.");
    if (m.hz.size() < 2 || m.hz.front() > 100 || m.hz.back() < 6000)
        throw std::runtime_error("Response data must cover at least 100 Hz to 6 kHz.");
    double previous = 0;
    for (size_t i = 0; i < m.hz.size(); ++i) {
        if (!std::isfinite(m.hz[i]) || m.hz[i] <= previous)
            throw std::runtime_error("Response frequencies must be positive and strictly increasing.");
        if (!(std::abs(m.response[i]) <= 300) ||
            (!m.correction.empty() && !(std::abs(m.correction[i]) <= 300)))
            throw std::runtime_error("Invalid response or correction level.");
        previous = m.hz[i];
    }
}

static std::vector<std::string> headerCells(const std::string& line) {
    auto cells = splitRow(line);
    for (auto& cell : cells)
        for (auto& c : cell) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return cells;
}

bool hasMeasuredAndTargetResponses(const std::string& csv) {
    const auto start = csv.starts_with("\xef\xbb\xbf") ? 3 : 0;
    const auto cells = headerCells(csv.substr(start, csv.find('\n') - start));
    auto has = [&](const char* label) { return std::find(cells.begin(), cells.end(), label) != cells.end(); };
    return has("frequency") && has("target") && (has("smoothed") || has("raw"));
}

Measurement parseMeasurement(const std::string& csv, bool target) {
    Measurement m;
    std::istringstream in(csv);
    const auto start = csv.starts_with("\xef\xbb\xbf") ? 3 : 0;
    in.seekg(start);
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error("Empty response file.");
    const auto cells = headerCells(line);
    auto column = [&](const char* label) {
        return static_cast<size_t>(std::find(cells.begin(), cells.end(), label) - cells.begin());
    };
    const auto hz = column("frequency");
    auto db = column(target ? "target" : "smoothed");
    if (target && db == cells.size()) db = column("smoothed");
    if (db == cells.size()) db = column("raw");
    const auto correction = column("equalization");
    const bool header = hz != cells.size();
    if (header && db == cells.size() && cells.size() == 2) db = 1 - hz;
    if (header && db == cells.size()) throw std::runtime_error("Missing response column.");
    if (!header) { in.clear(); in.seekg(start); }
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        const auto row = splitRow(line);
        if ((header && row.size() != cells.size()) || (!header && row.size() != 2))
            throw std::runtime_error("Expected frequency and response data in CSV or tab-separated columns.");
        const double f = number(row[header ? hz : 0]), level = number(row[header ? db : 1]);
        m.hz.push_back(f);
        m.response.push_back(level);
        if (header && correction < cells.size()) m.correction.push_back(number(row[correction]));
    }
    validateMeasurement(m);
    return m;
}

static double sample(const Measurement& m, const std::vector<double>& values, double hz) {
    auto end = std::lower_bound(m.hz.begin(), m.hz.end(), hz);
    if (end == m.hz.begin()) return values.front();
    if (end == m.hz.end()) return values.back();
    const size_t i = end - m.hz.begin();
    if (*end == hz) return values[i];
    const double low = std::log(m.hz[i-1]);
    const double t = (std::log(hz) - low) / (std::log(m.hz[i]) - low);
    return std::lerp(values[i-1], values[i], t);
}

namespace {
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

struct Candidate {
    Band band;
    std::array<float, points> curve;
    double energy;
};

std::vector<Candidate> seedFilters(const FitGrid& grid) {
    std::vector<Candidate> bank;
    // Spacing in warped frequency keeps narrow treble peaks within reach of a seed.
    const double low = std::tan(factor * 20 / 2), high = std::tan(factor * 20000 / 2);
    constexpr int intervals = 180;
    bank.reserve(3 * (intervals + 1) * 5 * 5);
    for (auto shape : {Shape::Peak, Shape::LowShelf, Shape::HighShelf}) {
        for (int k = 0; k <= intervals; ++k) {
            const double warped = low * std::pow(high / low, double(k) / intervals);
            const int hz = std::lround(2 * std::atan(warped) / factor);
            for (int q : {25, 70, 160, 400, 850}) {
                for (int gain : {5, 20, 50, 90, 120}) {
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
int parameter(const Band& b, int axis) {
    return axis == Frequency ? b.hz : axis == Gain ? b.gain : b.q;
}
void setParameter(Band& b, int axis, double value) {
    if (axis == Frequency) b.hz = std::lround(std::clamp(value, 20., 20000.));
    else if (axis == Gain) b.gain = std::lround(std::clamp(value, -120., 120.));
    else b.q = std::lround(std::clamp(value, 10., 1000.));
}

constexpr int parameters = 15;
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
            const int axis = j % 3;
            auto lo = preset.bands[j / 3], hi = lo;
            const int v = parameter(lo, axis);
            const int h = axis == Frequency ? std::max(1, v / 300) : 1;
            setParameter(lo, axis, v - h);
            setParameter(hi, axis, v + h);
            const auto a = grid.response(lo), b = grid.response(hi);
            const double span = parameter(hi, axis) - parameter(lo, axis);
            for (size_t i = 0; i < points; ++i) jacobian[j][i] = (b[i] - a[i]) / span;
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

double peakGain(const Preset& preset) {
    std::array<Biquad, 5> filters;
    std::transform(preset.bands.begin(), preset.bands.end(), filters.begin(), coefficients);
    auto response = [&](double hz) {
        const auto z = std::polar(1., -factor * hz);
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
}

Preset fitMeasurement(const Measurement& source, const Measurement* target, bool flat, FitQuality* quality) {
    validateMeasurement(source);
    if (target) validateMeasurement(*target);
    if (!target && !flat && source.correction.empty())
        throw std::runtime_error("This measurement needs a target. Choose Flat or load a target CSV.");
    const double low = std::max({20., source.hz.front(), target ? target->hz.front() : 20.});
    const double high = std::min({20000., source.hz.back(), target ? target->hz.back() : 20000.});
    FitGrid grid;
    grid.relative = target || flat;
    auto desired = [&](double hz) {
        if (!grid.relative) return sample(source, source.correction, hz);
        return (target ? sample(*target, target->response, hz) : 0.) - sample(source, source.response, hz);
    };
    for (size_t i = 0; i < points; ++i) {
        const double hz = low * std::pow(high / low, double(i) / (points - 1));
        grid.z[i] = std::polar(1., -factor * hz);
        grid.goal[i] = desired(hz);
    }
    // Measured SPL has an arbitrary level offset. Project it out of both the goal and the model.
    if (grid.relative) center(grid.goal);
    Preset preset;
    if (dot(grid.goal, grid.goal) > 1e-10) {
        const auto bank = seedFilters(grid);
        for (int i = 0; i < 5; ++i) {
            const auto error = grid.residual(preset);
            preset.bands[i] = bestSeed(bank, error, preset.bands[i], dot(error, error));
            refine(grid, preset, i + 1);
        }
        for (int sweep = 0; sweep < 2; ++sweep) {
            const auto before = preset;
            for (auto& band : preset.bands) {
                const auto error = grid.residual(preset);
                auto without = grid.response(band);
                for (size_t i = 0; i < points; ++i) without[i] += error[i];
                const auto seed = bestSeed(bank, without, band, dot(error, error));
                if (seed != band) {
                    band = seed;
                    refine(grid, preset, 5);
                }
            }
            if (before == preset) break;
        }
    }

    std::stable_sort(preset.bands.begin(), preset.bands.end(),
                     [](const Band& a, const Band& b) { return a.hz < b.hz; });
    double peak = peakGain(preset);
    if (grid.relative && peak > 12) {
        // A positive shelf and its complementary cut differ only by a constant level.
        // Preserve the fitted shape when the boost would exceed the available preamp.
        for (auto& band : preset.bands) {
            if (band.shape == Shape::Peak || band.gain <= 0) continue;
            band.shape = band.shape == Shape::LowShelf ? Shape::HighShelf : Shape::LowShelf;
            band.gain = -band.gain;
            peak = peakGain(preset);
            if (peak <= 12) break;
        }
    }
    double mean = 0, squares = 0;
    constexpr int checks = 2048;
    for (int i = 0; i < checks; ++i) {
        const double hz = low * std::pow(high / low, (i + .5) / checks);
        const double error = desired(hz) - responseDb(preset, hz);
        const double delta = error - mean;
        mean += delta / (i + 1);
        squares += delta * (error - mean);
    }
    preset.preamp = -std::min(120, int(std::ceil(peak * 10 - 1e-8)));
    if (quality) {
        quality->rmsDb = std::sqrt(std::max(0., squares / checks + (grid.relative ? 0. : mean * mean)));
        quality->peakDb = peak + preset.preamp / 10.;
    }
    validate(preset);
    return preset;
}
}
