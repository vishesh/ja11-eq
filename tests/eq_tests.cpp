#include "protocol.hpp"
#include "biquad.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace ja11;
namespace {
void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
template<class F> void rejects(F f) {
    try { f(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Expected operation to fail.");
}

// A transport with independent register storage, including simulated ignored writes.
struct MemoryLink : Link {
    std::vector<Bytes> writes;
    Bytes gain{0, 0};
    std::array<Bytes, 5> bands;
    int program = 4;
    bool switchWorks = true, gainWorks = true;
    void send(const Bytes& report) override {
        if (report.at(1) == 0xbb) return;
        writes.push_back(report);
        auto reg = report.at(5);
        if (reg == Program) { if (switchWorks) program = report.at(7); return; }
        check(program == 3, "Wrote to factory program");
        Bytes data(report.begin() + 7, report.end() - 2);
        if (reg == BandParams) bands.at(data.at(0)) = data;
        else if (reg == Preamp) { if (gainWorks) gain = data; }
        else throw std::runtime_error("Unexpected command");
    }
    Bytes receive(Register reg, int band) override {
        if (reg == Program) return {uint8_t(program)};
        if (reg == Preamp) return gain;
        return bands.at(band);
    }
    void waitForProgram() override {}
};
}

int main() {
    try {
        Preset plotted;
        plotted.bands[0] = {100, 120, 70, Shape::LowShelf};
        check(std::abs(responseDb(plotted, 100) - 6) < 1e-7, "+12 dB shelf midpoint");
        plotted.preamp = -30;
        plotted.bands[1] = {100, 40, 100, Shape::Peak};
        check(std::abs(responseDb(plotted, 100) - 7) < 1e-7, "Response includes preamp and overlapping filters");
        Preset p;
        p.bands[0] = {20000, -120, 123, Shape::HighShelf};
        p.bands[4] = {20, 120, 1000, Shape::LowShelf};
        p.preamp = -35;
        check(loadText(saveText(p)) == p, "Text preset round trip failed");
        check(loadText("\xef\xbb\xbf" + saveText(p)) == p, "UTF-8 preset with BOM");
        rejects([&] { loadText(saveText(p) + "Filter 1: ON PK Fc 80 Hz Gain 0 dB Q 1\n"); });
        rejects([] { loadText("Preamp: 0 dB\n"); });
        for (auto value : {"nan", "1.25", "1dB", "13", "1e200", ""})
            rejects([&] { scaledNumber(value, 10, -120, 120, "Gain"); });

        MemoryLink link;
        applyCurve(link, p);
        check(link.writes.size() == 7, "Unexpected number of writes");
        check(link.writes[1] == Bytes{2,0xaa,10,0,0,23,2,0xff,0xdd,0,0xee}, "Preamp byte order");
        check(link.writes[2] == Bytes{2,0xaa,10,0,0,21,8,0,0xff,0x88,0x4e,0x20,0,123,2,0,0xee},
              "Band encoding");
        link.gain = {0xff, 0xf0}; // Reply from a JA11 with a negative preamp.
        check(readCurve(link).preamp == -16, "Signed preamp readback");
        MemoryLink blocked;
        blocked.switchWorks = false;
        rejects([&] { applyCurve(blocked, p); });
        check(blocked.writes.size() == 1, "Wrote bands after failed switch");
        blocked.switchWorks = true;
        blocked.gainWorks = false;
        rejects([&] { applyCurve(blocked, p); });
        MemoryLink untouched;
        p.bands[4].hz = 20001;
        rejects([&] { applyCurve(untouched, p); });
        check(untouched.writes.empty(), "Mutated device before validating all bands");

        Bytes response{2,0xbb,11,0,0,21,8,4,0,14,0,80,0,75,1,0,0xee,0,0,0};
        check(responsePayload(response, BandParams, 4) == Bytes{4,0,14,0,80,0,75,1}, "Padded report");
        check(responsePayload(response, BandParams, 3).empty(), "Accepted wrong band");
        check(responsePayload(response, Preamp, -1).empty(), "Accepted wrong register");
        response[16] = 0;
        check(responsePayload(response, BandParams, 4).empty(), "Accepted missing terminator");
        response.resize(8);
        check(responsePayload(response, BandParams, 4).empty(), "Accepted truncated reply");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
