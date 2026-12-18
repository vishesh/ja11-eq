#pragma once
#include "preset.hpp"
#include <wx/panel.h>
#include <optional>
#include <functional>

class ResponseGraph final : public wxPanel {
public:
    using BandEdited = std::function<void(size_t, const ja11::Band&)>;
private:
    BandEdited onEdit;
    enum class Grip { Band, Q, LowerEdge, UpperEdge };
    struct Target {
        size_t index;
        Grip grip;
    };
    struct Drag {
        Target target;
        ja11::Band start;
        wxPoint origin;
    };
    std::optional<Drag> drag;
    size_t selected = 0;
    double extent = 12;
    wxRect plot() const;
    wxPoint handle(const ja11::Band&) const;
    std::optional<Target> hit(wxPoint) const;
    void move(wxPoint);
    std::optional<ja11::Preset> preset;
    void paint(wxPaintEvent&);
public:
    explicit ResponseGraph(wxWindow* parent, BandEdited onEdit = {});
    void setCurve(std::optional<ja11::Preset> value);
    void selectBand(size_t index);
};
