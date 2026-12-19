#include "preset.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace ja11 {
static constexpr std::array filterCodes{"PK", "LSC", "HSC"};

static void check(int value, int minimum, int maximum, const std::string& label) {
    if (value < minimum || value > maximum)
        throw std::runtime_error(label + " is outside the JA11 range.");
}

void validate(const Preset& preset) {
    check(preset.preamp, gainRange.minimum, gainRange.maximum, "Preamp");
    for (size_t i = 0; i < preset.bands.size(); ++i) {
        const auto& band = preset.bands[i];
        auto label = "Band " + std::to_string(i + 1);
        check(band.hz, frequencyRange.minimum, frequencyRange.maximum, label + " frequency");
        check(band.gain, gainRange.minimum, gainRange.maximum, label + " gain");
        check(band.q, qRange.minimum, qRange.maximum, label + " Q");
        check(static_cast<int>(band.shape), 0, 2, label + " filter");
    }
}

int scaledNumber(const std::string& text, ValueRange range, const std::string& label) {
    const auto [scale, minimum, maximum] = range;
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

std::string saveText(const Preset& preset) {
    validate(preset);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(1) << "Preamp: " << preset.preamp / 10.0 << " dB\n";
    for (size_t i = 0; i < preset.bands.size(); ++i) {
        const auto& band = preset.bands[i];
        out << "Filter " << i + 1 << ": ON " << filterCodes.at(static_cast<int>(band.shape))
            << " Fc " << band.hz << " Hz Gain " << std::setprecision(1) << band.gain / 10.0
            << " dB Q " << std::setprecision(2) << band.q / 100.0 << '\n';
    }
    return out.str();
}

static constexpr auto filterError = "Expected an enabled filter with frequency, gain and Q.";

static void parseFilter(std::istringstream& row, Preset& preset, std::array<bool, bandCount>& seen) {
    int index;
    char colon;
    std::string enabled, type, fc, frequency, hz, gainLabel, gain, unit, qLabel, q, extra;
    if (!(row >> index >> colon >> enabled >> type >> fc
            >> frequency >> hz >> gainLabel >> gain >> unit >> qLabel >> q)
        || colon != ':' || enabled != "ON" || fc != "Fc" || hz != "Hz" || gainLabel != "Gain"
        || unit != "dB" || qLabel != "Q" || row >> extra)
        throw std::runtime_error(filterError);
    check(index, 1, bandCount, "Filter number");
    if (seen[index - 1]) throw std::runtime_error("Duplicate filter number.");
    seen[index - 1] = true;
    const auto it = std::find(filterCodes.begin(), filterCodes.end(), type);
    if (it == filterCodes.end()) throw std::runtime_error("Use a PK, LSC or HSC filter.");
    preset.bands[index - 1] = {scaledNumber(frequency, frequencyRange, "Frequency"),
                               scaledNumber(gain, gainRange, "Band gain"),
                               scaledNumber(q, qRange, "Q"),
                               static_cast<Shape>(it - filterCodes.begin())};
}

Preset loadText(const std::string& text) {
    Preset preset;
    std::array<bool, bandCount> seen{};
    bool hasPreamp = false;
    std::istringstream input(text);
    if (text.starts_with("\xef\xbb\xbf")) input.seekg(3);
    for (std::string line; std::getline(input, line);) {
        std::istringstream row(line.substr(0, line.find('#')));
        std::string kind;
        if (!(row >> kind)) continue;
        if (kind == "Preamp:") {
            std::string value, unit, extra;
            if (hasPreamp || !(row >> value >> unit) || unit != "dB" || row >> extra)
                throw std::runtime_error("Expected one Preamp line in dB.");
            preset.preamp = scaledNumber(value, gainRange, "Preamp");
            hasPreamp = true;
        } else if (kind == "Filter") {
            parseFilter(row, preset, seen);
        } else {
            throw std::runtime_error(filterError);
        }
    }
    if (!hasPreamp || std::find(seen.begin(), seen.end(), false) != seen.end())
        throw std::runtime_error("A JA11 preset needs a preamp and five numbered filters.");
    return preset;
}
}
