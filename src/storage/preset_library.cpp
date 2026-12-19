#include "preset_library.hpp"
#include "text_file.hpp"
#include <wx/base64.h>
#include <wx/config.h>
#include <wx/dir.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

namespace ja11 {
Preset readPreset(const wxString& path) {
    return loadText(readTextFile(path, 65536));
}

void writePreset(const wxString& path, const Preset& preset) {
    writeTextFile(path, saveText(preset), "Could not save the preset file.");
}

wxString presetFolder() {
    return wxConfigBase::Get()->Read("/PresetFolder", wxStandardPaths::Get().GetUserDataDir() + "/Presets");
}

bool rememberPresetFolder(const wxString& path) {
    auto* config = wxConfigBase::Get();
    return config->Write("/PresetFolder", path) && config->Flush();
}

void rememberPreset(const wxString& path) {
    // Use the encoded path as a single config key so reopening a file replaces its entry.
    const auto bytes = path.utf8_str();
    auto key = wxBase64Encode(bytes.data(), bytes.length());
    key.Replace("/", "_");
    key.Replace("=", "");
    auto* config = wxConfigBase::Get();
    if (!config->Write("/PresetFiles/" + key, path) || !config->Flush())
        throw std::runtime_error("Could not remember this preset in the sidebar.");
}

wxArrayString presetPaths(const wxString& presetDir) {
    wxArrayString paths;
    if (wxDirExists(presetDir)) {
        wxDir folder(presetDir);
        wxString name;
        for (bool more = folder.IsOpened() && folder.GetFirst(&name, "*.txt", wxDIR_FILES);
             more; more = folder.GetNext(&name)) {
            auto path = wxFileName(presetDir, name).GetFullPath();
            try {
                readPreset(path);
                paths.Add(path);
            } catch (const std::exception&) {
                // The folder can also contain unrelated text files.
                continue;
            }
        }
    }
    auto* config = wxConfigBase::Get();
    config->SetPath("/PresetFiles");
    wxString key;
    long cursor;
    for (bool more = config->GetFirstEntry(key, cursor); more; more = config->GetNextEntry(key, cursor)) {
        auto path = config->Read(key);
        if (wxFileExists(path) && paths.Index(path) == wxNOT_FOUND) paths.Add(path);
    }
    config->SetPath("/");
    paths.Sort([](const wxString& a, const wxString& b) {
        return wxFileName(a).GetName().CmpNoCase(wxFileName(b).GetName());
    });
    return paths;
}

// Only show the parent directory when two files have the same display name.
wxArrayString presetLabels(const wxArrayString& paths) {
    wxArrayString labels;
    for (const auto& path : paths) {
        auto name = wxFileName(path).GetName();
        labels.Add(name);
    }
    for (size_t i = 0; i < labels.size(); ++i) {
        if ((i && wxFileName(paths[i-1]).GetName().IsSameAs(labels[i], false)) ||
            (i + 1 < labels.size() && labels[i+1].IsSameAs(labels[i], false)))
            labels[i] += " (" + wxFileName(paths[i]).GetPath() + ")";
    }
    return labels;
}
}
