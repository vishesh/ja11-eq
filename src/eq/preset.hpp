#pragma once
#include <array>
#include <string>

namespace ja11 {
enum class Shape { Peak, LowShelf, HighShelf };

// The device stores gain and Q as integers. Text files and editor fields use decimal units.
struct ValueRange {
    int scale, minimum, maximum;
};
constexpr ValueRange frequencyRange{1, 20, 20000};
constexpr ValueRange gainRange{10, -120, 120};
constexpr ValueRange qRange{100, 10, 1000};
constexpr int bandCount = 5;

struct Band {
    int hz;
    int gain = 0; // tenths of a dB
    int q = 70;   // hundredths
    Shape shape = Shape::Peak;
    bool operator==(const Band&) const = default;
};

struct Preset {
    int preamp = 0; // tenths of a dB
    std::array<Band, bandCount> bands{{{80}, {250}, {1000}, {4000}, {12000}}};
    bool operator==(const Preset&) const = default;
};

void validate(const Preset& preset);
int scaledNumber(const std::string& text, ValueRange range, const std::string& label);
std::string saveText(const Preset& preset);
Preset loadText(const std::string& text);
}
