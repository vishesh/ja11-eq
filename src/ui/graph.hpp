#pragma once
#include "graph_data.hpp"
#include <wx/panel.h>
#include <optional>
#include <functional>

class wxGraphicsContext;

namespace ja11 {
// Supplying an edit callback enables the handles and selected-band overlay.
class ResponseGraph final : public wxPanel {
public:
    using BandEdited = std::function<void(size_t, const Band&)>;
    explicit ResponseGraph(wxWindow* parent, BandEdited onEdit = {});
    void setCurve(std::optional<Preset> value);
    void selectBand(size_t index);

private:
    struct Palette {
        wxColour background, grid, zeroLine, text;
        wxColour band, bandFill, total, guide;
        wxColour handle, outline, number, activeHandle, activeNumber;
    };
    Palette colors;
    void updateColors();

    BandEdited onEdit;
    std::optional<Preset> preset;
    enum class Grip { Band, Q, LowerEdge, UpperEdge };
    struct Target {
        size_t index;
        Grip grip;
    };
    struct Drag {
        Target target;
        Band start;
        wxPoint origin;
    };
    std::optional<Drag> drag;
    size_t selected = 0;
    double extent = 12;
    wxRect plot() const;
    wxPoint handle(const Band&) const;
    std::optional<Target> hitTest(wxPoint) const;
    void dragTo(wxPoint);

    void paint(wxPaintEvent&);
    void drawGrid(wxGraphicsContext& gc, FrequencyAxis freq, GainAxis axis) const;
    void drawLegend(wxGraphicsContext& gc, FrequencyAxis freq) const;
    void drawTraces(wxGraphicsContext& gc, const std::vector<GraphSample>& curve,
                    FrequencyAxis freq, GainAxis axis) const;
    void drawGuides(wxGraphicsContext& gc, FrequencyAxis freq, GainAxis axis) const;
    void drawHandle(wxGraphicsContext& gc, size_t index) const;
};
}
