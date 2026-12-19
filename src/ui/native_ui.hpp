#pragma once
#include <wx/artprov.h>
#include <wx/bmpbndl.h>

#ifdef __WXOSX_COCOA__
class wxWindow;
wxBitmapBundle systemIcon(const char* symbol, const wxArtID& fallback, int size);
void stylePresetList(wxWindow& list);
void setApplicationIcon();
#else
inline wxBitmapBundle systemIcon(const char*, const wxArtID& art, int size) {
    return wxArtProvider::GetBitmapBundle(art, wxART_TOOLBAR, {size, size});
}
#endif
