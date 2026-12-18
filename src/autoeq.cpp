#include "autoeq.hpp"
#include "biquad.hpp"
#include <algorithm>
#include <cctype>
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
        if (!std::isfinite(m.response[i]) || std::abs(m.response[i]) > 300 ||
            (!m.correction.empty() && !std::isfinite(m.correction[i])))
            throw std::runtime_error("Invalid response or correction level.");
        previous = m.hz[i];
    }
}

Measurement parseMeasurement(const std::string& csv, bool target) {
    Measurement m;
    std::istringstream in(csv);
    const auto start = csv.starts_with("\xef\xbb\xbf") ? 3 : 0;
    in.seekg(start);
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error("Empty response file.");
    auto cells = splitRow(line);
    for (auto& cell : cells)
        for (auto& c : cell) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto column = [&](const char* label) {
        return static_cast<size_t>(std::find(cells.begin(), cells.end(), label) - cells.begin());
    };
    const auto hz = column("frequency");
    auto db = column(target ? "target" : "smoothed");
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

Preset fitMeasurement(const Measurement& source, const Measurement* target, bool flat) {
    validateMeasurement(source);
    if (target) validateMeasurement(*target);
    if (!target && !flat && source.correction.empty())
        throw std::runtime_error("This measurement needs a target. Choose Flat or load a target CSV.");
    constexpr size_t n = 121;
    std::array<std::complex<double>, n> z;
    std::array<double, n> residual;
    const double low = std::max({20., source.hz.front(), target ? target->hz.front() : 20.});
    const double high = std::min({20000., source.hz.back(), target ? target->hz.back() : 20000.});
    auto difference = [&](double f) {
        return (target ? sample(*target, target->response, f) : 0) - sample(source, source.response, f);
    };
    for (size_t i = 0; i < n; ++i) {
        const double hz = low * std::pow(high / low, double(i) / (n - 1));
        z[i] = std::polar(1., -factor * hz);
        residual[i] = std::clamp(target || flat ? difference(hz) - difference(1000)
                                                : sample(source, source.correction, hz), -12., 12.);
    }
    Preset p;
    // Coordinate descent on the quantized device settings, minimizing squared dB error
    // on a logarithmic grid. Refit each band against the residual of the other four.
    for (int pass = 0; pass < 3; ++pass) {
        for (auto& band : p.bands) {
            const auto old = coefficients(band);
            double best = 0;
            for (size_t i = 0; i < n; ++i) {
                best += residual[i] * residual[i];
                residual[i] += old.db(z[i]);
            }
            auto tryBand = [&](Band candidate) {
                auto filter = coefficients(candidate);
                double loss = 0;
                for (size_t i = 0; i < n && loss <= best; ++i) {
                    const auto error = residual[i] - filter.db(z[i]);
                    loss += error * error;
                }
                if (loss < best) { best = loss; band = candidate; }
            };
            for (auto shape : {Shape::Peak, Shape::LowShelf, Shape::HighShelf}) {
                for (int k = 0; k < 39; ++k) {
                    const int hz = int(std::round(24 * std::pow(2., k / 4.)));
                    for (int q : {50, 100, 200}) {
                        for (int gain = -120; gain <= 120; gain += 30)
                            tryBand({hz, gain, q, shape});
                    }
                }
            }
            for (int step : {10, 3, 1}) {
                const Band center = band;
                for (int f : {-1, 0, 1}) for (int g : {-1, 0, 1}) for (int q : {-1, 0, 1})
                    tryBand({std::clamp(int(std::round(center.hz * std::exp(f * step * .018))), 20, 20000),
                             std::clamp(center.gain + g * step, -120, 120),
                             std::clamp(center.q + q * step * 2, 10, 1000), center.shape});
            }
            const auto fitted = coefficients(band);
            for (size_t i = 0; i < n; ++i) residual[i] -= fitted.db(z[i]);
        }
    }
    double peak = 0;
    for (int i = 0; i <= 1024; ++i) {
        auto point = std::polar(1., -factor * 20 * std::pow(1000., i / 1024.));
        double gain = 0;
        for (const auto& b : p.bands) gain += coefficients(b).db(point);
        peak = std::max(peak, gain);
    }
    p.preamp = -std::min(120, int(std::ceil(peak * 10 - 1e-8)));
    validate(p);
    return p;
}
}
