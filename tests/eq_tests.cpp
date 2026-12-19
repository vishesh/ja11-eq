#include "ui/graph_data.hpp"
#include "device/protocol.hpp"
#include "autoeq/autoeq.hpp"
#include "eq/biquad.hpp"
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

// Use analog prototypes and an independent sampling grid to check the digital fitter.
void checkReconstruction(const Measurement& raw, const std::array<Band, 5>& known) {
    auto reference = [&](double hz) {
        double level = 0;
        for (const auto& b : known) {
            const std::complex<double> s{0, std::tan(radiansPerHz * hz / 2) / std::tan(radiansPerHz * b.hz / 2)};
            const double a = std::pow(10., b.gain / 400.), q = b.q / 100.;
            auto h = (s*s + a*s/q + 1.) / (s*s + s/(a*q) + 1.);
            if (b.shape != Shape::Peak) {
                const auto low = s*s + std::sqrt(a)*s/q + a;
                const auto high = a*s*s + std::sqrt(a)*s/q + 1.;
                h = a * (b.shape == Shape::LowShelf ? low/high : high/low);
            }
            level += 20 * std::log10(std::abs(h));
        }
        return level;
    };
    Measurement measuredTarget;
    for (int i = 0; i <= 1900; ++i) {
        const double hz = 20 * std::pow(1000., i / 1900.);
        measuredTarget.hz.push_back(hz);
        measuredTarget.response.push_back(reference(hz) + 102);
    }
    FitQuality quality{};
    auto matched = fitMeasurement(raw, &measuredTarget, false, &quality);
    double sum = 0, squares = 0;
    constexpr int samples = 4096;
    for (int i = 0; i < samples; ++i) {
        const double hz = 20 * std::pow(1000., (i + .5) / samples);
        const double error = reference(hz) - responseDb(matched, hz);
        sum += error;
        squares += error * error;
    }
    const auto measuredRms = std::sqrt(std::max(0., squares / samples - std::pow(sum / samples, 2)));
    check(measuredRms < .03 && std::abs(quality.rmsDb - measuredRms) < .005,
          "Five-band reconstruction and reported level-aligned RMS");
    check(quality.peakDb < .01, "Level-aligned shelf fit has sufficient preamp headroom");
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

void checkBandResponse() {
    Preset plotted;
    plotted.bands[0] = {100, 120, 70, Shape::LowShelf};
    check(std::abs(responseDb(plotted, 100) - 6) < 1e-7, "+12 dB shelf midpoint");
    plotted.preamp = -30;
    plotted.bands[1] = {100, 40, 100, Shape::Peak};
    check(std::abs(responseDb(plotted, 100) - 7) < 1e-7, "Response includes preamp and overlapping filters");
    for (int hz : {20, 1000, 20000}) {
        for (int gain : {-120, 60}) {
            double lastWidth = 1e6;
            for (int q : {10, 70, 1000}) {
                Band b{hz, gain, q, Shape::Peak};
                const auto [low, high] = peakBandwidthHz(b);
                check(low < hz && hz < high && high - low < lastWidth, "Higher Q narrows the peak");
                check(peakQFromEdge(hz, low, false) == q && peakQFromEdge(hz, high, true) == q,
                      "Either half-gain handle recovers the same Q");
                check(peakQFromEdge(hz, high, false) == 1000 && peakQFromEdge(hz, low, true) == 1000,
                      "Dragging a width handle past the center stops at maximum Q");
                for (double edge : {low, high}) {
                    const auto db = coefficients(b).db(std::polar(1., -radiansPerHz * edge));
                    check(std::abs(db - gain / 20.0) < 1e-6, "Bandwidth ends at half gain");
                }
                lastWidth = high - low;
            }
        }
    }
}

void checkGraph() {
    for (double extent : {12., 18., 36.}) {
        const GainAxis axis{18, 360, extent};
        for (int gain : {-120, -60, 0, 60, 120})
            check(axis.bandGain(std::lround(axis.y(gain / 10.0))) == gain, "Band gain axis round trip");
        check(axis.bandGain(-1000) == 120 && axis.bandGain(1000) == -120, "Band gain drag limits");
    }
    const GainAxis oddHeight{18, 137, 12};
    for (int db : {-12, -6, 0, 6, 12})
        check(oddHeight.bandGain(std::lround(oddHeight.y(db))) == db * 10, "Gain at a rendered tick");

    // The narrow peak falls between pixels on this deliberately coarse plot.
    Preset preset;
    preset.preamp = 30;
    preset.bands[0] = {137, 120, 1000};
    const FrequencyAxis frequency{42, 10};
    const auto graph = sampleGraph(preset, frequency, 0);
    const auto peak = std::find_if(graph.samples.begin(), graph.samples.end(), [&](const GraphSample& sample) {
        return sample.x == frequency.x(137);
    });
    check(peak != graph.samples.end() && std::abs(peak->total - 15) < 1e-7 &&
          std::abs(peak->band - 12) < 1e-7, "Graph includes the exact band center and preamp");
    check(graph.extent == 18, "Graph rounds its vertical scale up to the next 6 dB");
    const auto preview = sampleGraph(preset, frequency, std::nullopt);
    for (const auto& sample : preview.samples)
        check(sample.band == 0, "Read-only graph omits the active band");
}

Preset examplePreset() {
    Preset preset;
    preset.bands[0] = {20000, -120, 123, Shape::HighShelf};
    preset.bands[4] = {20, 120, 1000, Shape::LowShelf};
    preset.preamp = -35;
    return preset;
}

void checkPresetText() {
    const auto preset = examplePreset();
    check(loadText(saveText(preset)) == preset, "Text preset round trip failed");
    check(loadText("\xef\xbb\xbf" + saveText(preset)) == preset, "UTF-8 preset with BOM");
    rejects([&] { loadText(saveText(preset) + "Filter 1: ON PK Fc 80 Hz Gain 0 dB Q 1\n"); });
    rejects([] { loadText("Preamp: 0 dB\n"); });
    for (auto value : {"nan", "1.25", "1dB", "13", "1e200", ""})
        rejects([&] { scaledNumber(value, gainRange, "Gain"); });
}

void checkMeasurementParsing() {
    auto models = headphoneIndex("# Index\r\n- [Model (2020)](./lab/rig/Model%20(2020))\r\n");
    check(models.size() == 1 && models.front().path == "lab/rig/Model%20(2020)", "Catalog parsing");
    rejects([] { headphoneIndex("<html>error</html>"); });
    const std::string mixed = "frequency,raw,smoothed,target\n20,85,87,93\n20000,90,90,90";
    check(hasMeasuredAndTargetResponses(mixed) && parseMeasurement(mixed).response.front() == 87 &&
          parseMeasurement(mixed, true).response.front() == 93, "ambiguous target import offers both curves");
    const std::string measured = "frequency,raw,smoothed\n20,85,87\n20000,90,90";
    check(!hasMeasuredAndTargetResponses(measured) && parseMeasurement(measured, true).response.front() == 87,
          "imported target headphone uses the same smoothed data as the catalog");
    check(parseMeasurement("\xef\xbb\xbf" "20,70\n20000,70").hz.front() == 20,
          "Headerless response with BOM");
    rejects([] { parseMeasurement("frequency,raw\n20,5\n20,6\n20000,0"); });
}

void checkFitting() {
    auto raw = parseMeasurement("frequency,raw\n20,90\n1000,90\n20000,90\n");
    auto target = parseMeasurement("20,70\n1000,70\n20000,70\n", true);
    rejects([] { fitMeasurement({}, nullptr, true); });
    auto incomplete = raw;
    incomplete.correction = {1};
    rejects([&] { fitMeasurement(incomplete, nullptr); });
    incomplete = raw;
    incomplete.response.pop_back();
    rejects([&] { fitMeasurement(raw, &incomplete); });
    const auto aligned = fitMeasurement(raw, &target);
    for (auto& band : aligned.bands) check(band.gain == 0, "Removed constant SPL offset");
    auto bassHeadphone = parseMeasurement(
        "frequency,smoothed,target,equalization\n20,6,0,-6\n80,5,0,-5\n1000,0,0,0\n20000,0,0,0");
    for (bool reverse : {false, true}) {
        const auto matched = reverse ? fitMeasurement(bassHeadphone, &raw)
                                     : fitMeasurement(raw, &bassHeadphone);
        const double change = responseDb(matched, 30) - responseDb(matched, 1000);
        check(reverse ? change < -4 : change > 4, "Fit measured target minus source");
    }
    rejects([&] { fitMeasurement(raw, nullptr); });
    auto result = parseMeasurement("frequency,raw,equalization\n20,0,6\n80,0,5\n200,0,1\n1000,0,0\n20000,0,0");
    auto fit = fitMeasurement(result, nullptr);
    double bass = 0;
    for (auto& b : fit.bands) bass += coefficients(b).db(std::polar(1., -radiansPerHz * 30));
    check(bass > 4 && fit.preamp < -40, "Fit bass correction and preamp");

    std::array<Band, 5> known{{
        {55, 80, 70, Shape::LowShelf}, {152, 60, 180, Shape::Peak},
        {1120, -80, 540, Shape::Peak}, {2670, 45, 240, Shape::Peak}, {12900, -90, 800, Shape::Peak}
    }};
    checkReconstruction(raw, known);
    known[0] = {109, 80, 70, Shape::HighShelf};
    known[4] = {19600, -90, 1000, Shape::Peak};
    checkReconstruction(raw, known);

    FitQuality quality{};
    auto stacked = parseMeasurement("frequency,smoothed,equalization\n20,0,18\n1000,0,18\n20000,0,18");
    const auto boosted = fitMeasurement(stacked, nullptr, false, &quality);
    check(quality.rmsDb < .1 && boosted.preamp == -120 && quality.peakDb > 5.9,
          "Per-band gain limits and preamp headroom on an 18 dB correction");
}

void checkDeviceWrites() {
    auto preset = examplePreset();
    MemoryLink link;
    applyCurve(link, preset);
    check(link.writes.size() == 7, "Unexpected number of writes");
    check(link.writes[1] == Bytes{2,0xaa,10,0,0,23,2,0xff,0xdd,0,0xee}, "Preamp byte order");
    check(link.writes[2] == Bytes{2,0xaa,10,0,0,21,8,0,0xff,0x88,0x4e,0x20,0,123,2,0,0xee},
          "Band encoding");
    link.gain = {0xff, 0xf0}; // Reply from a JA11 with a negative preamp.
    check(readCurve(link).preamp == -16, "Signed preamp readback");
    MemoryLink blocked;
    blocked.switchWorks = false;
    rejects([&] { applyCurve(blocked, preset); });
    check(blocked.writes.size() == 1, "Wrote bands after failed switch");
    blocked.switchWorks = true;
    blocked.gainWorks = false;
    rejects([&] { applyCurve(blocked, preset); });
    MemoryLink untouched;
    preset.bands[4].hz = 20001;
    rejects([&] { applyCurve(untouched, preset); });
    check(untouched.writes.empty(), "Mutated device before validating all bands");
}

void checkDeviceReplies() {
    Bytes response{2,0xbb,11,0,0,21,8,4,0,14,0,80,0,75,1,0,0xee,0,0,0};
    check(responsePayload(response, BandParams, 4) == Bytes{4,0,14,0,80,0,75,1}, "Padded report");
    check(responsePayload(response, BandParams, 3).empty(), "Accepted wrong band");
    check(responsePayload(response, Preamp, -1).empty(), "Accepted wrong register");
    response[16] = 0;
    check(responsePayload(response, BandParams, 4).empty(), "Accepted missing terminator");
    response.resize(8);
    check(responsePayload(response, BandParams, 4).empty(), "Accepted truncated reply");
}
}

int main() {
    try {
        checkBandResponse();
        checkGraph();
        checkPresetText();
        checkMeasurementParsing();
        checkFitting();
        checkDeviceWrites();
        checkDeviceReplies();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
