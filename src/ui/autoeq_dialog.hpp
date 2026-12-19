#pragma once
#include "eq/preset.hpp"
#include <wx/window.h>
#include <optional>

namespace ja11 {
struct GeneratedEq { Preset curve; wxString headphone; };
std::optional<GeneratedEq> autoEqDialog(wxWindow* parent);
}
