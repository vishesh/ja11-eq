#include "protocol.hpp"
#include <stdexcept>

namespace ja11 {
namespace {
constexpr uint8_t reportId = 2;
constexpr int userProgram = 3;

Bytes read(Link& link, Register reg, int band = -1) {
    link.send({reportId, 0xbb, 0x0b, 0, 0, reg, uint8_t(band >= 0),
               uint8_t(band >= 0 ? band : 0), 0xee});
    return link.receive(reg, band);
}

void write(Link& link, Register reg, const Bytes& data) {
    Bytes packet{reportId, 0xaa, 0x0a, 0, 0, reg, uint8_t(data.size())};
    packet.insert(packet.end(), data.begin(), data.end());
    packet.insert(packet.end(), {0, 0xee});
    link.send(packet);
}

// Register words are big-endian. Preamp and band gain are signed.
uint8_t hi(int n) { return uint8_t(uint16_t(n) >> 8); }
uint8_t lo(int n) { return uint8_t(n); }
int word(int high, int low) { return high * 256 + low; }
int signedWord(int high, int low) { return int16_t(word(high, low)); }
}

Bytes responsePayload(std::span<const uint8_t> report, Register reg, int band) {
    const size_t length = reg == BandParams ? 8 : reg == Preamp ? 2 : 1;
    if (report.size() < length + 9 || report[0] != reportId ||
        report[1] != 0xbb || report[2] != 0x0b || report[5] != reg ||
        report[6] != length || report[8 + length] != 0xee ||
        (reg == BandParams && report[7] != band)) return {};
    return {report.begin() + 7, report.begin() + 7 + length};
}

int activeProgram(Link& link) {
    int value = read(link, Program).at(0);
    if (value > 4) throw std::runtime_error("JA11 returned an unknown EQ program.");
    return value;
}

Preset readCurve(Link& link) {
    Preset preset;
    auto gain = read(link, Preamp);
    preset.preamp = signedWord(gain.at(0), gain.at(1));
    for (size_t i = 0; i < preset.bands.size(); ++i) {
        auto data = read(link, BandParams, static_cast<int>(i));
        auto& band = preset.bands[i];
        band.gain = signedWord(data.at(1), data.at(2));
        band.hz = word(data.at(3), data.at(4));
        band.q = word(data.at(5), data.at(6));
        band.shape = static_cast<Shape>(data.at(7));
    }
    validate(preset);
    return preset;
}

void applyCurve(Link& link, const Preset& preset) {
    validate(preset);
    if (activeProgram(link) != userProgram) {
        write(link, Program, {userProgram});
        link.waitForProgram();
        if (activeProgram(link) != userProgram)
            throw std::runtime_error("JA11 did not switch to User 1.");
    }
    write(link, Preamp, {hi(preset.preamp), lo(preset.preamp)});
    for (size_t i = 0; i < preset.bands.size(); ++i) {
        const auto& band = preset.bands[i];
        write(link, BandParams, {uint8_t(i), hi(band.gain), lo(band.gain), hi(band.hz), lo(band.hz),
                                 hi(band.q), lo(band.q), uint8_t(band.shape)});
    }
    if (readCurve(link) != preset || activeProgram(link) != userProgram)
        throw std::runtime_error("Readback differs from the requested EQ. Read the DAC and retry.");
}
}
