#include "graph_data.hpp"
#include "eq/biquad.hpp"

namespace ja11 {
GraphData sampleGraph(const Preset& preset, FrequencyAxis freq, std::optional<size_t> selected) {
    GraphData data;
    auto& curve = data.samples;
    const auto [left, width] = freq;
    std::array<Biquad, bandCount> filters;
    std::transform(preset.bands.begin(), preset.bands.end(), filters.begin(), coefficients);
    auto sample = [&](double x, double hz) {
        const auto z = std::polar(1.0, -radiansPerHz * hz);
        GraphSample point{x, preset.preamp / 10.0, 0};
        for (size_t i = 0; i < filters.size(); ++i) {
            const double db = filters[i].db(z);
            point.total += db;
            if (i == selected) point.band = db;
        }
        data.extent = std::max({data.extent, std::abs(point.total), std::abs(point.band)});
        return point;
    };
    curve.reserve(width + 1 + filters.size());
    for (int x = 0; x <= width; ++x)
        curve.push_back(sample(left + x, freq.hz(left + x)));
    // Sample each handle frequency explicitly, even between adjacent screen pixels.
    for (const auto& band : preset.bands) {
        const double x = freq.x(band.hz);
        auto pos = std::lower_bound(curve.begin(), curve.end(), x,
            [](const GraphSample& point, double x) { return point.x < x; });
        curve.insert(pos, sample(x, band.hz));
    }
    // Keep roundoff at a grid boundary from changing the scale on mouse-up.
    data.extent = 6 * std::ceil((data.extent - 1e-7) / 6);
    return data;
}
}
