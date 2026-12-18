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
    const int left = FromDIP(42), top = FromDIP(18);
    return {left, top, GetClientSize().x - left - FromDIP(23),
            GetClientSize().y - top - FromDIP(29)};
}

wxPoint ResponseGraph::handle(const ja11::Band& band) const {
    const auto r = plot();
    const GainAxis axis{r.y, r.height, extent};
    return {r.x + int(std::lround(std::log10(band.hz / 20.0) * r.width / 3)),
            int(std::lround(axis.y(band.gain / 10.0)))};
}

std::optional<size_t> ResponseGraph::hit(wxPoint point) const {
    std::optional<size_t> nearest;
    double radius = FromDIP(12);
    if (preset) {
        for (size_t i = 0; i < preset->bands.size(); ++i) {
            const auto delta = point - handle(preset->bands[i]);
            const double distance = std::hypot(delta.x, delta.y);
            if (distance <= radius) {
                nearest = i;
                radius = distance;
            }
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
    if (drag->adjustQ) {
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
    if (b != preset->bands[drag->index]) onEdit(drag->index, b);
}

ResponseGraph::ResponseGraph(wxWindow* parent, BandEdited edit)
    : wxPanel(parent), onEdit(std::move(edit)) {
    SetName("Estimated frequency response at 48 kHz");
    SetMinSize(FromDIP(wxSize(540, 185)));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &ResponseGraph::paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    if (!onEdit) return;
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        auto i = hit(e.GetPosition());
        if (!i || drag) return;
        drag = Drag{*i, preset->bands[*i], e.GetPosition(), e.ShiftDown()};
        CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (drag) move(e.GetPosition());
        else SetCursor(hit(e.GetPosition()) ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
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

void ResponseGraph::paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(wxColour("#142a2b")));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc) return;
    const auto r = plot();
    const int left = r.x, top = r.y, width = r.width, height = r.height;
    if (width < 2 || height < 2) return;
    std::vector<wxPoint2DDouble> curve;
    double autoExtent = 12;
    if (preset) {
        std::array<Biquad, 5> filters;
        std::transform(preset->bands.begin(), preset->bands.end(), filters.begin(), ja11::coefficients);
        for (int x = 0; x <= width; ++x) {
            const auto z = std::polar(1.0, -factor * 20 * std::pow(1000.0, double(x) / width));
            double db = preset->preamp / 10.0;
            for (auto& f : filters) db += f.db(z);
            curve.emplace_back(x, db);
            autoExtent = std::max(autoExtent, std::abs(db));
        }
        // Sample each handle frequency explicitly, even between adjacent screen pixels.
        for (const auto& band : preset->bands) {
            const double x = std::log10(band.hz / 20.0) * width / 3;
            const double db = ja11::responseDb(*preset, band.hz);
            auto pos = std::lower_bound(curve.begin(), curve.end(), x,
                [](const wxPoint2DDouble& point, double x) { return point.m_x < x; });
            curve.emplace(pos, x, db);
            autoExtent = std::max(autoExtent, std::abs(db));
        }
    }
    // Keep roundoff at a grid boundary from changing the scale on mouse-up.
    if (!drag) extent = 6 * std::ceil((autoExtent - 1e-7) / 6);
    const GainAxis axis{top, height, extent};
    gc->SetFont(GetFont().Smaller(), wxColour("#b9ceca"));
    for (int hz : {20, 100, 500, 1000, 5000, 20000}) {
        double x = left + std::log10(hz / 20.0) * width / 3;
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
        wxGraphicsPath path = gc->CreatePath();
        path.MoveToPoint(left, axis.y(curve.front().m_y));
        for (const auto& point : curve) path.AddLineToPoint(left + point.m_x, axis.y(point.m_y));
        gc->PushState();
        gc->Clip(left - 1, top - 1, width + 2, height + 2);
        gc->SetPen(wxPen(wxColour("#8fe4be"), FromDIP(2)));
        gc->StrokePath(path);
        gc->PopState();
        if (!onEdit) return;
        for (const auto& band : preset->bands) {
            const auto center = handle(band);
            const double responseY = axis.y(ja11::responseDb(*preset, band.hz));
            if (std::abs(center.y - responseY) <= FromDIP(9)) continue;
            gc->SetPen(wxPen(wxColour("#63887d"), 1, wxPENSTYLE_DOT));
            gc->StrokeLine(center.x, center.y, center.x, std::clamp(responseY, double(top), double(top + height)));
        }
        for (size_t i = 0; i < preset->bands.size(); ++i) {
            const auto center = handle(preset->bands[i]);
            const int radius = FromDIP(9);
            const bool active = drag && drag->index == i;
            gc->SetBrush(wxBrush(wxColour(active ? "#e5fff0" : "#244d46")));
            gc->SetPen(wxPen(wxColour("#a6e5cb")));
            gc->DrawEllipse(center.x - radius, center.y - radius, 2 * radius, 2 * radius);
            gc->SetFont(GetFont().Smaller().Bold(), wxColour(active ? "#142a2b" : "#ffffff"));
            const auto label = wxString::Format("%d", int(i + 1));
            wxDouble w, h;
            gc->GetTextExtent(label, &w, &h);
            gc->DrawText(label, center.x - w / 2, center.y - h / 2);
        }
    }
}
