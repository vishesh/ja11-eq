#pragma once
#include "eq/preset.hpp"
#include <wx/arrstr.h>

namespace ja11 {
Preset readPreset(const wxString& path);
void writePreset(const wxString& path, const Preset& preset);

wxString presetFolder();
bool rememberPresetFolder(const wxString& path);
void rememberPreset(const wxString& path);

// Includes individually opened files outside the configured folder.
wxArrayString presetPaths(const wxString& folder);
wxArrayString presetLabels(const wxArrayString& paths);
}
