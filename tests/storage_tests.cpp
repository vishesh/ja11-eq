#include "autoeq/catalog.hpp"
#include "storage/preset_library.hpp"
#include "storage/text_file.hpp"
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/init.h>
#include <iostream>
#include <stdexcept>

using namespace ja11;
namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkPresets(const wxString& folder) {
    const auto path = wxFileName(folder, "Bass.txt").GetFullPath();
    Preset preset;
    preset.bands[0].gain = 25;
    writePreset(path, preset);
    check(readPreset(path) == preset, "Saved preset differs from input");
    writeTextFile(wxFileName(folder, "Notes.txt").GetFullPath(), "Notes", "Could not write fixture");
    rememberPreset(path);
    const auto paths = presetPaths(folder);
    check(paths.size() == 1 && paths.front() == path, "Expected one valid preset without duplicates");

    wxArrayString duplicates;
    duplicates.Add(path);
    duplicates.Add(wxFileName("Other", "bass.txt").GetFullPath());
    const auto labels = presetLabels(duplicates);
    check(labels[0] == "Bass (" + folder + ")" && labels[1] == "bass (Other)",
          "Matching preset names need folder labels");
}

void checkCatalog(const wxString& folder) {
    int requests = 0;
    AutoEqCatalog catalog{folder + "/AutoEq/", [&](const std::string& url) -> std::string {
        ++requests;
        if (url.ends_with("/results/README.md")) return "- [Test](./lab/Test)";
        if (url.ends_with("/results/lab/Test/Test.csv")) return "20,1\n20000,2";
        throw std::runtime_error("Unexpected URL");
    }};
    check(catalog.cachedIndex().empty(), "Expected an empty catalog");
    catalog.updateIndex();
    const auto index = catalog.cachedIndex();
    check(index.size() == 1 && index.front().path == "lab/Test", "Index cache failed");
    catalog.response("lab/Test", "Test", false, false);

    // A malformed refresh must leave the previous measurement available offline.
    catalog.download = [&](const std::string&) { ++requests; return "invalid"; };
    try {
        catalog.response("lab/Test", "Test", false, true);
        throw std::logic_error("Accepted invalid response");
    } catch (const std::runtime_error&) {
    }
    const auto cached = catalog.response("lab/Test", "Test", false, false);
    check(requests == 3 && cached.response.front() == 1, "Expected cached response after failed refresh");
}
}

int main() {
    // File and configuration services need wxWidgets even without a GUI.
    wxInitializer wx;
    if (!wx.IsOk()) return 1;
    const auto folder = wxFileName::CreateTempFileName("ja11");
    if (folder.empty() || !wxRemoveFile(folder) || !wxFileName::Mkdir(folder)) return 1;
    int result = 0;
    try {
        wxConfigBase::Set(new wxFileConfig("ja11-test", "", folder + "/config.ini"));
        checkPresets(folder);
        checkCatalog(folder);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    delete wxConfigBase::Set(nullptr);
    wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
    return result;
}
