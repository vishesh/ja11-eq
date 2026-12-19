#pragma once
#include "eq/preset.hpp"
#include <vector>

namespace ja11 {
struct Headphone { std::string name, path; };
std::vector<Headphone> headphoneIndex(const std::string& markdown);

// Response and optional AutoEq correction are in dB on the same ascending Hz axis.
struct Measurement {
    std::vector<double> hz, response, correction;
    void validate() const;
};
Measurement parseMeasurement(const std::string& csv, bool target = false);
bool hasMeasuredAndTargetResponses(const std::string& csv);

struct FitQuality { double rmsDb, peakDb; };
// Without a target, use the supplied correction unless a flat response was requested.
Preset fitMeasurement(const Measurement& source, const Measurement* target, bool flat = false,
                      FitQuality* quality = nullptr);
}
