#pragma once
#include <array>
#include <string>

namespace ja11 {
enum class Shape { Peak, LowShelf, HighShelf };

struct Band {
    int hz;
    int gain = 0; // tenths of a dB
    int q = 70;   // hundredths
    Shape shape = Shape::Peak;
    bool operator==(const Band&) const = default;
};

struct Preset {
    int preamp = 0; // tenths of a dB
    std::array<Band, 5> bands{{{80}, {250}, {1000}, {4000}, {12000}}};
    bool operator==(const Preset&) const = default;
};

void validate(const Preset& preset);
int scaledNumber(const std::string& text, int scale, int minimum, int maximum,
                 const std::string& label);
std::string saveText(const Preset& preset);
Preset loadText(const std::string& text);
}
