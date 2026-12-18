#pragma once
#include "preset.hpp"
#include <vector>

namespace ja11 {
struct Headphone { std::string name, path; };
std::vector<Headphone> headphoneIndex(const std::string& markdown);

// Both vectors share the same ascending frequency axis.
struct Measurement {
    std::vector<double> hz, response, correction;
};
Measurement parseMeasurement(const std::string& csv, bool target = false);
Preset fitMeasurement(const Measurement& source, const Measurement* target, bool flat = false);
}
