#include "biquad.hpp"
#include "graph.hpp"
#include "graph_axis.hpp"
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <numbers>
#include <vector>

using ja11::Biquad;
using ja11::factor;

wxRect ResponseGraph::plot() const {
    const int left = FromDIP(42), top = FromDIP(onEdit ? 29 : 18);
    return {left, top, GetClientSize().x - left - FromDIP(23),
            GetClientSize().y - top - FromDIP(29)};
}

wxPoint ResponseGraph::handle(const ja11::Band& band) const {
    const auto r = plot();
    const GainAxis axis{r.y, r.height, extent};
    const FrequencyAxis frequency{r.x, r.width};
    return {int(std::lround(frequency.x(band.hz))),
            int(std::lround(axis.y(band.gain / 10.0)))};
}

std::optional<ResponseGraph::Target> ResponseGraph::hit(wxPoint point) const {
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
    if (band.shape != ja11::Shape::Peak || (nearest && radius <= FromDIP(9))) return nearest;
    const auto r = plot();
    const FrequencyAxis freq{r.x, r.width};
    const GainAxis gain{r.y, r.height, extent};
    const auto [low, high] = ja11::peakBandwidthHz(band);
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

void ResponseGraph::move(wxPoint point) {
    if (!drag || !preset) return;
    const auto r = plot();
    if (r.width < 2 || r.height < 2) return;
    const auto delta = point - drag->origin;
    auto b = drag->start;
    const auto grip = drag->target.grip;
    if (grip == Grip::LowerEdge || grip == Grip::UpperEdge) {
        const bool upper = grip == Grip::UpperEdge;
        const auto [low, high] = ja11::peakBandwidthHz(b);
        const FrequencyAxis freq{r.x, r.width};
        const double pixel = freq.x(upper ? high : low) + delta.x;
        // Keep the inverse filter calculation inside the digital frequency domain.
        const double edge = freq.hz(std::clamp(pixel, freq.x(0.01), freq.x(23999.99)));
        b.q = ja11::peakQFromEdge(b.hz, edge, upper);
    } else if (grip == Grip::Q) {
        // One plot height spans the full Q range on a logarithmic scale.
        const double exponent = std::clamp(-double(delta.y) / r.height, -1.0, 1.0);
        b.q = std::clamp(int(std::lround(b.q * std::pow(100.0, exponent))), 10, 1000);
    } else {
        const double decades = std::clamp(3.0 * delta.x / r.width, -3.0, 3.0);
        b.hz = std::clamp(int(std::lround(b.hz * std::pow(10.0, decades))), 20, 20000);
        if (delta.y != 0) {
            const GainAxis axis{r.y, r.height, extent};
            b.gain = axis.bandGain(handle(drag->start).y + delta.y);
        }
    }
    if (b != preset->bands[drag->target.index]) onEdit(drag->target.index, b);
}

ResponseGraph::ResponseGraph(wxWindow* parent, BandEdited edit)
    : wxPanel(parent), onEdit(std::move(edit)) {
    SetName("Estimated frequency response at 48 kHz");
    SetMinSize(FromDIP(wxSize(540, onEdit ? 225 : 185)));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &ResponseGraph::paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    if (!onEdit) return;
#ifdef __WXMAC__
    SetToolTip("Drag a peak’s width handles or Option-drag a band vertically to adjust Q");
#else
    SetToolTip("Drag a peak’s width handles or Alt-drag a band vertically to adjust Q");
#endif
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        auto target = hit(e.GetPosition());
        if (!target || drag) return;
        selectBand(target->index);
        if (target->grip == Grip::Band && (e.AltDown() || e.ShiftDown())) target->grip = Grip::Q;
        drag = Drag{*target, preset->bands[target->index], e.GetPosition()};
        CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (drag) move(e.GetPosition());
        else if (auto target = hit(e.GetPosition()))
            SetCursor(wxCursor(target->grip == Grip::Band ? wxCURSOR_HAND : wxCURSOR_SIZEWE));
        else SetCursor(wxNullCursor);
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (!drag) return;
        move(e.GetPosition());
        drag.reset();
        if (HasCapture()) ReleaseMouse();
        Refresh();
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) {
        drag.reset();
        Refresh();
    });
}

void ResponseGraph::setCurve(std::optional<ja11::Preset> value) {
    preset = std::move(value);
    Refresh();
}

void ResponseGraph::selectBand(size_t index) {
    if (selected == index) return;
    selected = index;
    Refresh();
}

void ResponseGraph::paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(wxColour("#142a2b")));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc) return;
    const auto r = plot();
    const int left = r.x, top = r.y, width = r.width, height = r.height;
    if (width < 2 || height < 2) return;
    struct Sample { double x, total, band; };
    std::vector<Sample> curve;
    const FrequencyAxis freq{left, width};
    double autoExtent = 12;
    if (preset) {
        std::array<Biquad, 5> filters;
        std::transform(preset->bands.begin(), preset->bands.end(), filters.begin(), ja11::coefficients);
        auto sample = [&](double x, double hz) {
            const auto z = std::polar(1.0, -factor * hz);
            Sample point{x, preset->preamp / 10.0, 0};
            for (size_t i = 0; i < filters.size(); ++i) {
                const double db = filters[i].db(z);
                point.total += db;
                if (onEdit && i == selected) point.band = db;
            }
            autoExtent = std::max({autoExtent, std::abs(point.total), std::abs(point.band)});
            return point;
        };
        curve.reserve(width + 1 + filters.size());
        for (int x = 0; x <= width; ++x)
            curve.push_back(sample(left + x, freq.hz(left + x)));
        // Sample each handle frequency explicitly, even between adjacent screen pixels.
        for (const auto& band : preset->bands) {
            const double x = freq.x(band.hz);
            auto pos = std::lower_bound(curve.begin(), curve.end(), x,
                [](const Sample& point, double x) { return point.x < x; });
            curve.insert(pos, sample(x, band.hz));
        }
    }
    // Keep roundoff at a grid boundary from changing the scale on mouse-up.
    if (!drag) extent = 6 * std::ceil((autoExtent - 1e-7) / 6);
    const GainAxis axis{top, height, extent};
    gc->SetFont(GetFont().Smaller(), wxColour("#b9ceca"));
    for (int hz : {20, 100, 500, 1000, 5000, 20000}) {
        double x = freq.x(hz);
        wxString label = hz >= 1000 ? wxString::Format("%dk", hz / 1000) : wxString::Format("%d", hz);
        wxDouble w, h;
        gc->GetTextExtent(label, &w, &h);
        gc->SetPen(wxPen(wxColour("#304847")));
        gc->StrokeLine(x, top, x, top + height);
        gc->DrawText(label, x - w / 2, top + height + FromDIP(4));
    }
    for (int i = -2; i <= 2; ++i) {
        double db = i * extent / 2, line = axis.y(db);
        gc->SetPen(wxPen(wxColour(i == 0 ? "#637f78" : "#304847")));
        gc->StrokeLine(left, line, left + width, line);
        wxString label = i ? wxString::Format("%+.0f", db) : wxString("0");
        wxDouble w, h;
        gc->GetTextExtent(label, &w, &h);
        gc->DrawText(label, left - w - FromDIP(8), line - h / 2);
    }
    if (!curve.empty()) {
        const wxColour accent("#f0bc78"), totalColour("#8fe4be");
        const auto& band = preset->bands[selected];
        if (onEdit) {
            gc->SetFont(GetFont().Smaller(), accent);
            const char* shapes[] = {"Peak", "Low shelf", "High shelf"};
            gc->DrawText(wxString::Format("%d · %s     %d Hz     %+.1f dB     Q %.2f", int(selected + 1),
                         wxString(shapes[static_cast<int>(band.shape)]), band.hz, band.gain / 10.0, band.q / 100.0),
                         left, FromDIP(2));
            gc->SetFont(GetFont().Smaller(), totalColour);
            const auto total = wxString::Format("Total here  %+.1f dB", ja11::responseDb(*preset, band.hz));
            wxDouble w, h;
            gc->GetTextExtent(total, &w, &h);
            gc->DrawText(total, left + width - w, FromDIP(2));
        }
        auto trace = [&](double Sample::*level) {
            auto path = gc->CreatePath();
            path.MoveToPoint(left, axis.y(curve.front().*level));
            for (const auto& point : curve)
                path.AddLineToPoint(point.x, axis.y(point.*level));
            return path;
        };
        gc->PushState();
        gc->Clip(left - 1, top - 1, width + 2, height + 2);
        if (onEdit) {
            auto bandPath = trace(&Sample::band);
            gc->SetPen(wxPen(accent, 1, wxPENSTYLE_SHORT_DASH));
            gc->StrokePath(bandPath);
            bandPath.AddLineToPoint(left + width, axis.y(0));
            bandPath.AddLineToPoint(left, axis.y(0));
            bandPath.CloseSubpath();
            gc->SetBrush(wxBrush(wxColour(240, 188, 120, 32)));
            gc->FillPath(bandPath);
        }
        gc->SetPen(wxPen(totalColour, FromDIP(2)));
        gc->StrokePath(trace(&Sample::total));
        if (onEdit) {
            if (band.shape == ja11::Shape::Peak) {
                const auto [low, high] = ja11::peakBandwidthHz(band);
                const double x1 = freq.x(low), x2 = freq.x(high);
                const double y = axis.y(band.gain / 20.0), cap = FromDIP(3);
                gc->SetPen(wxPen(accent));
                gc->StrokeLine(x1, y, x2, y);
                gc->SetBrush(wxBrush(accent));
                for (const double x : {x1, x2})
                    gc->DrawRectangle(x - cap, y - cap, 2 * cap, 2 * cap);
            }
            for (const auto& b : preset->bands) {
                const auto center = handle(b);
                const double y = axis.y(ja11::responseDb(*preset, b.hz));
                if (std::abs(center.y - y) <= FromDIP(9)) continue;
                gc->SetPen(wxPen(wxColour("#63887d"), 1, wxPENSTYLE_DOT));
                gc->StrokeLine(center.x, center.y, center.x, y);
                const int radius = FromDIP(3);
                gc->SetPen(wxPen(totalColour));
                gc->SetBrush(wxBrush(wxColour("#142a2b")));
                gc->DrawEllipse(center.x - radius, y - radius, 2 * radius, 2 * radius);
            }
        }
        gc->PopState();
        if (!onEdit) return;
        auto drawHandle = [&](size_t i) {
            const auto center = handle(preset->bands[i]);
            const int radius = FromDIP(9);
            const bool active = drag && drag->target.index == i;
            gc->SetBrush(wxBrush(wxColour(active ? "#e5fff0" : "#244d46")));
            gc->SetPen(wxPen(i == selected ? accent : wxColour("#a6e5cb")));
            gc->DrawEllipse(center.x - radius, center.y - radius, 2 * radius, 2 * radius);
            gc->SetFont(GetFont().Smaller().Bold(), wxColour(active ? "#142a2b" : "#ffffff"));
            const auto label = wxString::Format("%d", int(i + 1));
            wxDouble w, h;
            gc->GetTextExtent(label, &w, &h);
            gc->DrawText(label, center.x - w / 2, center.y - h / 2);
        };
        for (size_t i = 0; i < preset->bands.size(); ++i)
            if (i != selected) drawHandle(i);
        drawHandle(selected);
    }
}
