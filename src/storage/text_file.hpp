#pragma once
#include <wx/file.h>
#include <stdexcept>
#include <string>

namespace ja11 {
inline std::string readTextFile(const wxString& path, size_t limit) {
    wxFile file(path);
    if (!file.IsOpened()) throw std::runtime_error("Could not open " + path.ToStdString(wxConvUTF8));
    const auto size = file.Length();
    if (size < 0 || size > static_cast<wxFileOffset>(limit))
        throw std::runtime_error("Invalid file size for " + path.ToStdString(wxConvUTF8));
    std::string text(static_cast<size_t>(size), '\0');
    if (size && file.Read(text.data(), text.size()) != size)
        throw std::runtime_error("Incomplete read of " + path.ToStdString(wxConvUTF8));
    return text;
}

// Commit a complete replacement so a failed write leaves the previous file intact.
inline void writeTextFile(const wxString& path, const std::string& text, const char* error) {
    wxTempFile file(path);
    if (!file.IsOpened() || !file.Write(text.data(), text.size()) || !file.Commit())
        throw std::runtime_error(error);
}
}
