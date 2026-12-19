#pragma once
#include "autoeq.hpp"
#include <wx/string.h>
#include <atomic>
#include <functional>

namespace ja11 {
constexpr size_t responseFileLimit = 4 * 1024 * 1024;

// The caller owns the progress UI and runs downloadText on a worker thread.
void initializeDownloads();
std::string downloadText(const std::string& url, std::atomic_bool& cancel);

// Keep cached files usable offline. A refresh only replaces data that parses successfully.
struct AutoEqCatalog {
    wxString directory;
    std::function<std::string(const std::string&)> download;

    std::vector<Headphone> cachedIndex() const;
    std::vector<Headphone> updateIndex() const;
    Measurement response(const std::string& path, const wxString& name, bool targetCurve, bool refresh) const;
};
}
