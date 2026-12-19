#pragma once
#include <wx/bmpbndl.h>
#include <wx/colour.h>
#include <wx/string.h>

inline wxBitmapBundle icon(const char* path, const wxColour& ink) {
    const wxString svg = "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<path fill='none' stroke='" + ink.GetAsString(wxC2S_HTML_SYNTAX) +
        "' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round' d='" +
        wxString::FromAscii(path) + "'/></svg>";
    return wxBitmapBundle::FromSVG(svg.utf8_str().data(), wxSize(22, 22));
}

namespace glyph {
constexpr auto plugged = "M7 7h10v4a5 5 0 0 1-10 0z M9 7V3m6 4V3 M12 16v5";
constexpr auto unplugged = "M7 7h10v4a5 5 0 0 1-10 0z M9 7V3m6 4V3 M12 16v5 M3 21L21 3";
constexpr auto unknown = "M8 8a4 4 0 1 1 6 3.5c-2 1-2 2-2 3 M12 18v.5";
}
