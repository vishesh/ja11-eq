#pragma once
#include "eq/preset.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace ja11 {
struct FrequencyAxis {
    int left, width;
    double x(double hz) const { return left + std::log10(hz / 20.0) * width / 3; }
    double hz(double pixel) const { return 20 * std::pow(1000.0, (pixel - left) / width); }
};

struct GainAxis {
    int top, height;
    double extent;

    double y(double db) const { return top + (1 - db / extent) * height / 2; }

    int bandGain(int pixel) const {
        if (pixel <= std::lround(y(12))) return 120;
        if (pixel >= std::lround(y(-12))) return -120;
        const double db = extent * (1 - 2.0 * (pixel - top) / height);
        const double tick = std::round(db / (extent / 2)) * (extent / 2);
        // A tick and its mouse target must round to the same screen pixel.
        const double gain = pixel == std::lround(y(tick)) ? tick : db;
        return static_cast<int>(std::lround(10 * std::clamp(gain, -12.0, 12.0)));
    }
};

struct GraphSample {
    double x, total, band;
};

struct GraphData {
    std::vector<GraphSample> samples;
    double extent = 12;
};

// Omit the band index for the read-only AutoEq preview.
GraphData sampleGraph(const Preset& preset, FrequencyAxis frequency, std::optional<size_t> selected);
}
