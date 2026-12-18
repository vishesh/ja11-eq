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
    Preset p;
    auto gain = read(link, Preamp);
    p.preamp = signedWord(gain.at(0), gain.at(1));
    for (size_t i = 0; i < p.bands.size(); ++i) {
        auto data = read(link, BandParams, static_cast<int>(i));
        p.bands[i] = {word(data.at(3), data.at(4)), signedWord(data.at(1), data.at(2)),
                      word(data.at(5), data.at(6)), static_cast<Shape>(data.at(7))};
    }
    validate(p);
    return p;
}

void applyCurve(Link& link, const Preset& p) {
    validate(p);
    if (activeProgram(link) != userProgram) {
        write(link, Program, {userProgram});
        link.waitForProgram();
        if (activeProgram(link) != userProgram)
            throw std::runtime_error("JA11 did not switch to User 1.");
    }
    write(link, Preamp, {hi(p.preamp), lo(p.preamp)});
    for (size_t i = 0; i < p.bands.size(); ++i) {
        const auto& b = p.bands[i];
        write(link, BandParams, {uint8_t(i), hi(b.gain), lo(b.gain), hi(b.hz), lo(b.hz),
                                 hi(b.q), lo(b.q), uint8_t(b.shape)});
    }
    if (readCurve(link) != p || activeProgram(link) != userProgram)
        throw std::runtime_error("Readback differs from the requested EQ. Read the DAC and retry.");
}
}
