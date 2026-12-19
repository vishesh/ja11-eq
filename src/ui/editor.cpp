#include "editor.hpp"
#include "autoeq_dialog.hpp"
#include "graph.hpp"
#include "icons.hpp"
#include "storage/preset_library.hpp"
#include <wx/wx.h>
#include <wx/dataview.h>
#include <wx/filename.h>
#include <wx/statbmp.h>
#include <wx/settings.h>
#include <wx/toolbar.h>
#include <wx/wupdlock.h>
#include <chrono>

namespace ja11 {
Editor::Editor() : wxFrame(nullptr, wxID_ANY, "JA11 EQ"), presetDir(presetFolder()) {
    buildLayout();
    Bind(wxEVT_SYS_COLOUR_CHANGED, [this](wxSysColourChangedEvent& event) {
        updateConnectionIcon();
        event.Skip();
    });
    refreshLibrary();
    showPreset(Preset{});
    Bind(wxEVT_TIMER, &Editor::finishDeviceAction, this, operationTimer.GetId());
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { checkConnection(); }, connectionTimer.GetId());
    checkConnection();
    connectionTimer.Start(1000);
}

int Editor::editorRow() const {
    if (editingDevice) return 0;
    const int index = libraryPaths.Index(filename);
    return index == wxNOT_FOUND ? wxNOT_FOUND : index + 1;
}

void Editor::selectLibraryRow() {
    const int row = editorRow();
    if (row == library->GetSelectedRow()) return;
    if (row == wxNOT_FOUND) library->UnselectAll();
    else library->SelectRow(row);
}

void Editor::refreshLibrary() {
    libraryPaths = presetPaths(presetDir);
    const auto labels = presetLabels(libraryPaths);

    wxWindowUpdateLocker freeze(library);
    updatingList = true;
    library->DeleteAllItems();
    auto addRow = [&](const wxString& text, const wxBitmapBundle& image) {
        wxVector<wxVariant> cells;
        wxVariant cell;
        cell << wxDataViewIconText(text, image);
        cells.push_back(cell);
        library->AppendItem(cells);
    };
    // Row zero always represents the DAC. File rows follow in libraryPaths order.
    addRow("Device", deviceImage);
    for (const auto& label : labels) addRow(label, presetImage);
    selectLibraryRow();
    updatingList = false;
}

void Editor::onLibrarySelection() {
    const int row = library->GetSelectedRow();
    if (updatingList || row == wxNOT_FOUND || row == editorRow()) return;
    try {
        if (row == 0) {
            if (devicePreset) showPreset(*devicePreset, {}, {}, true);
            else if (connection == Connection::Online) startDeviceAction(Operation::Read);
            else status->SetLabel("Connect the JA11 to load its active EQ.");
        } else if (static_cast<size_t>(row - 1) < libraryPaths.size()) {
            const wxString path = libraryPaths[row - 1];
            openPreset(path);
        }
    } catch (const std::exception& error) {
        status->SetLabel(wxString::FromUTF8(error.what()));
    }
    selectLibraryRow();
}

void Editor::choosePresetFolder() {
    wxDirDialog dialog(this, "Choose preset folder", presetDir, wxDD_DIR_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    presetDir = dialog.GetPath();
    if (!rememberPresetFolder(presetDir))
        status->SetLabel("Could not remember this preset folder for the next launch.");
    refreshLibrary();
}

void Editor::openPreset(const wxString& path) {
    auto preset = readPreset(path);
    showPreset(preset, path);
    status->SetLabel("Loaded " + wxFileName(path).GetFullName() + " into the editor.");
}

void Editor::updateTools() {
    const bool valid = validation->GetLabel().empty();
    const bool ready = connection == Connection::Online && !pending.valid();
    const bool interactive = panel->IsEnabled();
    for (auto tool : {Open, AutoEq, Reset}) toolbar->EnableTool(tool, interactive);
    toolbar->EnableTool(Save, valid && interactive);
    toolbar->EnableTool(Read, ready);
    toolbar->EnableTool(Apply, ready && valid);
}

void Editor::onEdit() {
    ++revision;
    if (!pending.valid()) status->SetLabel("");
    try {
        const auto preset = readFields();
        dirty = !draftName.empty() || preset != baseline;
        graph->setCurve(preset);
        validation->SetLabel("");
    } catch (const std::exception& e) {
        dirty = true;
        validation->SetLabel(wxString::FromUTF8(e.what()));
        graph->setCurve(std::nullopt);
    }
    const bool hasError = !validation->GetLabel().empty();
    if (validation->IsShown() != hasError) {
        validation->Show(hasError);
        status->Show(!hasError);
        panel->Layout();
    }
    updateTools();
    auto name = filename.empty() ? draftName : wxFileName(filename).GetName();
    if (editingDevice) name = "Device";
    if (name.empty()) name = "Untitled";
    SetTitle(name + (dirty ? " *" : "") + "  |  JA11 EQ");
}

void Editor::showPreset(const Preset& preset, const wxString& file, const wxString& name, bool device) {
    fillFields(preset);
    editingDevice = device;
    filename = file;
    draftName = name;
    selectLibraryRow();
    baseline = preset;
    onEdit();
}

void Editor::showPresetFileDialog(bool save) {
    wxFileName previous(filename);
    if (!wxDirExists(presetDir)) wxFileName::Mkdir(presetDir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    wxString suggested = previous.GetFullName();
    if (save && !draftName.empty()) {
        suggested = draftName;
        for (auto ch : wxString("<>:\"/\\|?*")) suggested.Replace(wxString(ch), "_");
        suggested += ".txt";
    }
    wxFileDialog dialog(this, save ? "Save preset" : "Open preset", filename.empty() ? presetDir : previous.GetPath(),
                        save ? suggested : wxString{},
                        "EQ preset (*.txt)|*.txt", save ? wxFD_SAVE | wxFD_OVERWRITE_PROMPT
                                                      : wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    try {
        if (save) {
            const auto preset = readFields();
            writePreset(dialog.GetPath(), preset);
            showPreset(preset, dialog.GetPath());
        } else {
            openPreset(dialog.GetPath());
        }
        rememberPreset(dialog.GetPath());
        refreshLibrary();
        if (save) status->SetLabel("Preset saved to " + dialog.GetFilename());
    } catch (const std::exception& e) {
        wxMessageBox(wxString::FromUTF8(e.what()), "Preset file", wxOK | wxICON_ERROR, this);
    }
}

void Editor::startDeviceAction(Operation action) {
    if (pending.valid()) return;
    try {
        const bool applying = action == Operation::Apply;
        pending = applying ? usb.applyPreset(readFields()) : usb.readActivePreset();
        operation = action;
        status->SetLabel(applying ? "Applying EQ to User 1 and checking readback…" : "Reading active EQ…");
        if (action != Operation::Connect) panel->Disable();
        updateTools();
        revisionAtStart = revision;
        operationTimer.Start(80);
    } catch (const std::exception& e) {
        status->SetLabel(wxString::FromUTF8(e.what()));
    }
}

// The SVG bitmap captures its ink color, so it needs repainting on a theme change.
void Editor::updateConnectionIcon() {
    const bool online = connection == Connection::Online;
    const bool offline = connection == Connection::Offline;
    const bool dark = wxSystemSettings::GetAppearance().IsDark();
    const auto ink = online ? wxColour(dark ? "#78dbac" : "#08734e")
                            : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    connectionIcon->SetBitmap(icon(online ? glyph::plugged : offline ? glyph::unplugged : glyph::unknown, ink));
    wxString tip = "Checking JA11 connection";
    if (online) tip = "JA11 connected";
    else if (offline) tip = "JA11 disconnected";
    else if (connection == Connection::Unknown) tip = "USB status unavailable";
    connectionIcon->SetToolTip(tip);
    connectionIcon->SetName(tip);
}

void Editor::setConnection(Connection state) {
    if (connection == state) return;
    connection = state;
    updateConnectionIcon();
    devicePreset.reset();
    updateTools();
    if (state == Connection::Online) startDeviceAction(Operation::Connect);
}

void Editor::checkConnection() {
    using namespace std::chrono_literals;
    if (pending.valid()) return;
    try {
        if (discovery.valid()) {
            if (discovery.wait_for(0ms) != std::future_status::ready) return;
            setConnection(discovery.get() ? Connection::Online : Connection::Offline);
        }
        if (!pending.valid()) discovery = usb.submit(devicePresent);
    } catch (const std::exception&) {
        setConnection(Connection::Unknown);
    }
}

void Editor::finishDeviceAction(wxTimerEvent&) {
    if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    operationTimer.Stop();
    panel->Enable();
    try {
        devicePreset = pending.get();
        // An automatic read must not replace a draft edited while the USB job was running.
        if (operation != Operation::Connect || (!dirty && revision == revisionAtStart)) {
            showPreset(*devicePreset, {}, {}, true);
        }
        status->SetLabel(operation == Operation::Apply ? "Applied to User 1. All five bands and preamp verified."
                                                       : "Active EQ loaded from the DAC.");
    } catch (const std::exception& e) {
        devicePreset.reset();
        status->SetLabel(wxString::FromUTF8(e.what()));
    }
    updateTools();
}

void Editor::onCommand(int id) {
    if (!panel->IsEnabled() || !toolbar->GetToolEnabled(id)) return;
    switch (id) {
    case Open: showPresetFileDialog(false); break;
    case Save: showPresetFileDialog(true); break;
    case Read: startDeviceAction(Operation::Read); break;
    case Apply: startDeviceAction(Operation::Apply); break;
    case AutoEq: {
        auto generated = autoEqDialog(this);
        if (generated) {
            showPreset(generated->curve, {}, generated->headphone);
            status->SetLabel("AutoEq draft ready.");
        }
        break;
    }
    case Reset:
        fillFields(Preset{});
        onEdit();
        status->SetLabel("Reset to flat.");
        break;
    }
}

}
