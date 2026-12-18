#pragma once
#include "preset.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace ja11 {
using Bytes = std::vector<uint8_t>;
enum Register : uint8_t { BandParams = 0x15, Program = 0x16, Preamp = 0x17 };

class Link {
public:
    virtual ~Link() = default;
    virtual void send(const Bytes& report) = 0;
    virtual Bytes receive(Register reg, int band) = 0;
    virtual void waitForProgram() = 0;
};

Bytes responsePayload(std::span<const uint8_t> report, Register reg, int band);
int activeProgram(Link& link);
Preset readCurve(Link& link);
void applyCurve(Link& link, const Preset& p);
}
