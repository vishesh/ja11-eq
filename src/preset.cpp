#include "preset.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace ja11 {
static constexpr std::array shapes{"PK", "LSC", "HSC"};

static void check(int value, int minimum, int maximum, const std::string& label) {
    if (value < minimum || value > maximum)
        throw std::runtime_error(label + " is outside the JA11 range.");
}

void validate(const Preset& p) {
    check(p.preamp, -120, 120, "Preamp");
    for (size_t i = 0; i < p.bands.size(); ++i) {
        const auto& b = p.bands[i];
        auto label = "Band " + std::to_string(i + 1);
        check(b.hz, 20, 20000, label + " frequency");
        check(b.gain, -120, 120, label + " gain");
        check(b.q, 10, 1000, label + " Q");
        check(static_cast<int>(b.shape), 0, 2, label + " filter");
    }
}

int scaledNumber(const std::string& text, int scale, int minimum, int maximum,
                 const std::string& label) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double value;
    char extra;
    if (!(in >> value) || in >> extra || !std::isfinite(value)
        || value < double(minimum) / scale || value > double(maximum) / scale) {
        std::ostringstream msg;
        msg << label << " must be between " << double(minimum) / scale
            << " and " << double(maximum) / scale << ".";
        throw std::runtime_error(msg.str());
    }
    const double scaled = value * scale;
    if (std::abs(scaled - std::round(scaled)) > 1e-8)
        throw std::runtime_error(label + " has too many decimal places.");
    return static_cast<int>(std::round(scaled));
}

std::string saveText(const Preset& p) {
    validate(p);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(1) << "Preamp: " << p.preamp / 10.0 << " dB\n";
    for (size_t i = 0; i < p.bands.size(); ++i) {
        const auto& b = p.bands[i];
        out << "Filter " << i + 1 << ": ON " << shapes.at(static_cast<int>(b.shape))
            << " Fc " << b.hz << " Hz Gain " << std::setprecision(1) << b.gain / 10.0
            << " dB Q " << std::setprecision(2) << b.q / 100.0 << '\n';
    }
    return out.str();
}

Preset loadText(const std::string& text) {
    Preset p;
    std::array<bool, 5> seen{};
    bool hasPreamp = false;
    std::istringstream input(text);
    if (text.starts_with("\xef\xbb\xbf")) input.seekg(3);
    for (std::string line; std::getline(input, line);) {
        std::istringstream row(line.substr(0, line.find('#')));
        std::string kind, value, unit, extra;
        if (!(row >> kind)) continue;
        if (kind == "Preamp:") {
            if (hasPreamp || !(row >> value >> unit) || unit != "dB" || row >> extra)
                throw std::runtime_error("Expected one Preamp line in dB.");
            p.preamp = scaledNumber(value, 10, -120, 120, "Preamp");
            hasPreamp = true;
            continue;
        }
        int index;
        char colon;
        std::string enabled, type, fc, frequency, hz, gain, qLabel, q;
        if (kind != "Filter" || !(row >> index >> colon >> enabled >> type >> fc
                >> frequency >> hz >> gain >> value >> unit >> qLabel >> q)
            || colon != ':' || enabled != "ON" || fc != "Fc" || hz != "Hz" || gain != "Gain"
            || unit != "dB" || qLabel != "Q" || row >> extra)
            throw std::runtime_error("Expected an enabled filter with frequency, gain and Q.");
        check(index, 1, 5, "Filter number");
        if (seen[index - 1]) throw std::runtime_error("Duplicate filter number.");
        seen[index - 1] = true;
        const auto it = std::find(shapes.begin(), shapes.end(), type);
        if (it == shapes.end()) throw std::runtime_error("Use a PK, LSC or HSC filter.");
        p.bands[index - 1] = {scaledNumber(frequency, 1, 20, 20000, "Frequency"),
                              scaledNumber(value, 10, -120, 120, "Band gain"),
                              scaledNumber(q, 100, 10, 1000, "Q"),
                              static_cast<Shape>(it - shapes.begin())};
    }
    if (!hasPreamp || std::find(seen.begin(), seen.end(), false) != seen.end())
        throw std::runtime_error("A JA11 preset needs a preamp and five numbered filters.");
    return p;
}
}
