#include "graph.hpp"
#include "band_labels.hpp"
#include "eq/biquad.hpp"
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/settings.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace ja11 {

wxRect ResponseGraph::plot() const {
    const int left = FromDIP(42), top = FromDIP(onEdit ? 29 : 18);
    return {left, top, GetClientSize().x - left - FromDIP(23),
            GetClientSize().y - top - FromDIP(29)};
}

wxPoint ResponseGraph::handle(const Band& band) const {
    const auto bounds = plot();
    const GainAxis axis{bounds.y, bounds.height, extent};
    const FrequencyAxis frequency{bounds.x, bounds.width};
    return {int(std::lround(frequency.x(band.hz))),
            int(std::lround(axis.y(band.gain / 10.0)))};
}

std::optional<ResponseGraph::Target> ResponseGraph::hitTest(wxPoint point) const {
    if (!preset) return {};
    std::optional<Target> nearest;
    double radius = FromDIP(12);
    for (size_t i = 0; i < preset->bands.size(); ++i) {
        const auto delta = point - handle(preset->bands[i]);
        const double distance = std::hypot(delta.x, delta.y);
        if (distance < radius || (distance == radius && i == selected)) {
            nearest = Target{i, Grip::Band};
            radius = distance;
        }
    }
    const auto& band = preset->bands[selected];
    if (band.shape != Shape::Peak || (nearest && radius <= FromDIP(9))) return nearest;
    const auto bounds = plot();
    const FrequencyAxis freq{bounds.x, bounds.width};
    const GainAxis gain{bounds.y, bounds.height, extent};
    const auto [low, high] = peakBandwidthHz(band);
    for (const bool upper : {false, true}) {
        const double edge = upper ? high : low;
        if (edge < 20 || edge > 20000) continue;
        const double distance = std::hypot(point.x - freq.x(edge), point.y - gain.y(band.gain / 20.0));
        if (distance < std::min(radius, double(FromDIP(7)))) {
            nearest = Target{selected, upper ? Grip::UpperEdge : Grip::LowerEdge};
            radius = distance;
        }
    }
    return nearest;
}

void ResponseGraph::dragTo(wxPoint point) {
    if (!drag || !preset) return;
    const auto bounds = plot();
    if (bounds.width < 2 || bounds.height < 2) return;
    const auto delta = point - drag->origin;
    auto band = drag->start;
    const auto grip = drag->target.grip;
    if (grip == Grip::LowerEdge || grip == Grip::UpperEdge) {
        const bool upper = grip == Grip::UpperEdge;
        const auto [low, high] = peakBandwidthHz(band);
        const FrequencyAxis freq{bounds.x, bounds.width};
        const double pixel = freq.x(upper ? high : low) + delta.x;
        // Keep the inverse filter calculation inside the digital frequency domain.
        const double edge = freq.hz(std::clamp(pixel, freq.x(0.01), freq.x(23999.99)));
        band.q = peakQFromEdge(band.hz, edge, upper);
    } else if (grip == Grip::Q) {
        // One plot height spans the full Q range on a logarithmic scale.
        const double exponent = std::clamp(-double(delta.y) / bounds.height, -1.0, 1.0);
        band.q = std::clamp(int(std::lround(band.q * std::pow(100.0, exponent))), qRange.minimum, qRange.maximum);
    } else {
        const double decades = std::clamp(3.0 * delta.x / bounds.width, -3.0, 3.0);
        band.hz = std::clamp(int(std::lround(band.hz * std::pow(10.0, decades))),
                             frequencyRange.minimum, frequencyRange.maximum);
        if (delta.y != 0) {
            const GainAxis axis{bounds.y, bounds.height, extent};
            band.gain = axis.bandGain(handle(drag->start).y + delta.y);
        }
    }
    if (band != preset->bands[drag->target.index]) onEdit(drag->target.index, band);
}

ResponseGraph::ResponseGraph(wxWindow* parent, BandEdited edit)
    : wxPanel(parent), onEdit(std::move(edit)) {
    SetName("Estimated frequency response at 48 kHz");
    SetMinSize(FromDIP(wxSize(540, onEdit ? 225 : 185)));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    updateColors();
    Bind(wxEVT_SYS_COLOUR_CHANGED, [this](wxSysColourChangedEvent& event) {
        updateColors();
        Refresh();
        event.Skip();
    });
    Bind(wxEVT_PAINT, &ResponseGraph::paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    if (!onEdit) return;
#ifdef __WXMAC__
    SetToolTip("Drag a peak’s width handles or Option-drag a band vertically to adjust Q");
#else
    SetToolTip("Drag a peak’s width handles or Alt-drag a band vertically to adjust Q");
#endif
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        auto target = hitTest(e.GetPosition());
        if (!target || drag) return;
        selectBand(target->index);
        if (target->grip == Grip::Band && (e.AltDown() || e.ShiftDown())) target->grip = Grip::Q;
        drag = Drag{*target, preset->bands[target->index], e.GetPosition()};
        CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (drag) dragTo(e.GetPosition());
        else if (auto target = hitTest(e.GetPosition()))
            SetCursor(wxCursor(target->grip == Grip::Band ? wxCURSOR_HAND : wxCURSOR_SIZEWE));
        else SetCursor(wxNullCursor);
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (!drag) return;
        dragTo(e.GetPosition());
        drag.reset();
        if (HasCapture()) ReleaseMouse();
        Refresh();
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) {
        drag.reset();
        Refresh();
    });
}

void ResponseGraph::setCurve(std::optional<Preset> value) {
    preset = std::move(value);
    Refresh();
}

void ResponseGraph::selectBand(size_t index) {
    if (selected == index) return;
    selected = index;
    Refresh();
}

// Keep the total curve teal and the selected band amber in both appearances.
void ResponseGraph::updateColors() {
    const bool dark = wxSystemSettings::GetAppearance().IsDark();
    colors.background = dark ? "#142a2b" : "#f7fbfa";
    colors.grid = dark ? "#365050" : "#cfdfda";
    colors.zeroLine = dark ? "#718d86" : "#829d95";
    colors.text = dark ? "#c4d8d4" : "#405c56";
    colors.band = dark ? "#f0bc78" : "#974907";
    colors.bandFill = dark ? wxColour(240, 188, 120, 32) : wxColour(214, 127, 33, 36);
    colors.total = dark ? "#8fe4be" : "#006a51";
    colors.guide = dark ? "#83a39a" : "#61867a";
    colors.handle = dark ? "#244d46" : "#e2f3ec";
    colors.outline = dark ? "#a6e5cb" : "#23735c";
    colors.number = dark ? "#ffffff" : "#153f35";
    colors.activeHandle = dark ? "#e5fff0" : "#174e40";
    colors.activeNumber = dark ? "#142a2b" : "#ffffff";
}

void ResponseGraph::paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(colors.background));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc) return;
    const auto bounds = plot();
    const int left = bounds.x, top = bounds.y, width = bounds.width, height = bounds.height;
    if (width < 2 || height < 2) return;
    const FrequencyAxis freq{left, width};
    GraphData data;
    if (preset) data = sampleGraph(*preset, freq, onEdit ? std::optional{selected} : std::nullopt);
    // Keep the vertical scale fixed until the pointer is released.
    if (!drag) extent = data.extent;
    const GainAxis axis{top, height, extent};
    drawGrid(*gc, freq, axis);
    if (data.samples.empty()) return;
    if (onEdit) drawLegend(*gc, freq);

    gc->PushState();
    gc->Clip(left - 1, top - 1, width + 2, height + 2);
    drawTraces(*gc, data.samples, freq, axis);
    if (onEdit) drawGuides(*gc, freq, axis);
    gc->PopState();

    if (!onEdit) return;
    // Draw the selected handle last so it stays visible when bands overlap.
    for (size_t i = 0; i < preset->bands.size(); ++i)
        if (i != selected) drawHandle(*gc, i);
    drawHandle(*gc, selected);
}

void ResponseGraph::drawGrid(wxGraphicsContext& gc, FrequencyAxis freq, GainAxis axis) const {
    const auto [left, width] = freq;
    const int top = axis.top, height = axis.height;
    gc.SetFont(GetFont().Smaller(), colors.text);
    for (int hz : {20, 100, 500, 1000, 5000, 20000}) {
        double x = freq.x(hz);
        wxString label = hz >= 1000 ? wxString::Format("%dk", hz / 1000) : wxString::Format("%d", hz);
        wxDouble w, h;
        gc.GetTextExtent(label, &w, &h);
        gc.SetPen(wxPen(colors.grid));
        gc.StrokeLine(x, top, x, top + height);
        gc.DrawText(label, x - w / 2, top + height + FromDIP(4));
    }
    for (int i = -2; i <= 2; ++i) {
        double db = i * extent / 2, line = axis.y(db);
        gc.SetPen(wxPen(i == 0 ? colors.zeroLine : colors.grid));
        gc.StrokeLine(left, line, left + width, line);
        wxString label = i ? wxString::Format("%+.0f", db) : wxString("0");
        wxDouble w, h;
        gc.GetTextExtent(label, &w, &h);
        gc.DrawText(label, left - w - FromDIP(8), line - h / 2);
    }
}

void ResponseGraph::drawLegend(wxGraphicsContext& gc, FrequencyAxis freq) const {
    const auto [left, width] = freq;
    const auto& band = preset->bands[selected];
    gc.SetFont(GetFont().Smaller(), colors.band);
    gc.DrawText(wxString::Format("%d · %s     %d Hz     %+.1f dB     Q %.2f", int(selected + 1),
                 wxString(shapeLabels[static_cast<int>(band.shape)]), band.hz, band.gain / 10.0, band.q / 100.0),
                 left, FromDIP(2));
    gc.SetFont(GetFont().Smaller(), colors.total);
    const auto total = wxString::Format("Total here  %+.1f dB", responseDb(*preset, band.hz));
    wxDouble w, h;
    gc.GetTextExtent(total, &w, &h);
    gc.DrawText(total, left + width - w, FromDIP(2));
}

void ResponseGraph::drawTraces(wxGraphicsContext& gc, const std::vector<GraphSample>& curve,
                               FrequencyAxis freq, GainAxis axis) const {
    const auto [left, width] = freq;
    auto trace = [&](double GraphSample::*level) {
        auto path = gc.CreatePath();
        path.MoveToPoint(left, axis.y(curve.front().*level));
        for (const auto& point : curve)
            path.AddLineToPoint(point.x, axis.y(point.*level));
        return path;
    };
    if (onEdit) {
        auto bandPath = trace(&GraphSample::band);
        gc.SetPen(wxPen(colors.band, 1, wxPENSTYLE_SHORT_DASH));
        gc.StrokePath(bandPath);
        bandPath.AddLineToPoint(left + width, axis.y(0));
        bandPath.AddLineToPoint(left, axis.y(0));
        bandPath.CloseSubpath();
        gc.SetBrush(wxBrush(colors.bandFill));
        gc.FillPath(bandPath);
    }
    gc.SetPen(wxPen(colors.total, FromDIP(2)));
    gc.StrokePath(trace(&GraphSample::total));
}

void ResponseGraph::drawGuides(wxGraphicsContext& gc, FrequencyAxis freq, GainAxis axis) const {
    const auto& band = preset->bands[selected];
    if (band.shape == Shape::Peak) {
        const auto [low, high] = peakBandwidthHz(band);
        const double x1 = freq.x(low), x2 = freq.x(high);
        const double y = axis.y(band.gain / 20.0), cap = FromDIP(3);
        gc.SetPen(wxPen(colors.band));
        gc.StrokeLine(x1, y, x2, y);
        gc.SetBrush(wxBrush(colors.band));
        for (const double x : {x1, x2})
            gc.DrawRectangle(x - cap, y - cap, 2 * cap, 2 * cap);
    }
    for (const auto& filter : preset->bands) {
        const auto center = handle(filter);
        const double y = axis.y(responseDb(*preset, filter.hz));
        if (std::abs(center.y - y) <= FromDIP(9)) continue;
        gc.SetPen(wxPen(colors.guide, 1, wxPENSTYLE_DOT));
        gc.StrokeLine(center.x, center.y, center.x, y);
        const int radius = FromDIP(3);
        gc.SetPen(wxPen(colors.total));
        gc.SetBrush(wxBrush(colors.background));
        gc.DrawEllipse(center.x - radius, y - radius, 2 * radius, 2 * radius);
    }
}

void ResponseGraph::drawHandle(wxGraphicsContext& gc, size_t i) const {
    const auto center = handle(preset->bands[i]);
    const int radius = FromDIP(9);
    const bool active = drag && drag->target.index == i;
    gc.SetBrush(wxBrush(active ? colors.activeHandle : colors.handle));
    gc.SetPen(wxPen(i == selected ? colors.band : colors.outline));
    gc.DrawEllipse(center.x - radius, center.y - radius, 2 * radius, 2 * radius);
    gc.SetFont(GetFont().Smaller().Bold(), active ? colors.activeNumber : colors.number);
    const auto label = wxString::Format("%d", int(i + 1));
    wxDouble w, h;
    gc.GetTextExtent(label, &w, &h);
    gc.DrawText(label, center.x - w / 2, center.y - h / 2);
}
}
