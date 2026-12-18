#include "device.hpp"
#include "graph.hpp"
#include "file_text.hpp"
#include "icons.hpp"
#include "native_ui.hpp"
#ifdef __WXGTK__
#include "app_icon.hpp"
#endif
#include <wx/dataview.h>
#include <wx/wupdlock.h>
#include <wx/accel.h>
#include <wx/statbmp.h>
#include <wx/toolbar.h>
#include <wx/spinbutt.h>
#include "autoeq_dialog.hpp"
#include <wx/config.h>
#include <wx/base64.h>
#include <wx/dir.h>
#include <wx/stdpaths.h>
#include <wx/wx.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <algorithm>
#include <chrono>
#include <future>
#include <iomanip>
#include <sstream>

namespace {
using namespace ja11;

wxString decimal(int value, int scale, int digits) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(digits) << double(value) / scale;
    return wxString::FromUTF8(out.str());
}

struct BandRow {
    wxChoice* shape;
    wxTextCtrl *frequency, *gain, *q;
};
enum Tool { Open = wxID_HIGHEST + 1, Save, Read, Apply, AutoEq, Reset };
enum class Operation { Read, Connect, Apply };
enum class Connection { Checking, Online, Offline, Unknown };

class Editor final : public wxFrame {
    wxPanel* panel;
    wxTextCtrl* preamp;
    std::array<BandRow, 5> rows{};
    ResponseGraph* graph;
    wxStaticText *status, *validation;
    wxToolBar* toolbar;
    wxStaticBitmap* connectionIcon;
    Connection connection = Connection::Checking;
    Operation operation = Operation::Read;
    std::optional<Preset> devicePreset;
    bool editingDevice = false;
    unsigned long revision = 0, readRevision = 0;
    wxTimer timer{this}, connectionTimer{this};
    UsbWorker usb;
    std::future<bool> discovery;
    std::future<Preset> pending;
    bool dirty = false;
    Preset baseline;
    wxString filename, draftName;
    wxDataViewListCtrl* library;
    wxBitmapBundle deviceImage, presetImage;
    bool updatingList = false;
    wxArrayString libraryPaths;
    wxString presetDir = wxConfigBase::Get()->Read("/PresetFolder", wxStandardPaths::Get().GetUserDataDir() + "/Presets");

    wxVariant libraryCell(const wxString& text, const wxBitmapBundle& image) const {
        wxVariant cell;
        cell << wxDataViewIconText(text, image);
        return cell;
    }

    int editorRow() const {
        if (editingDevice) return 0;
        const int index = libraryPaths.Index(filename);
        return index == wxNOT_FOUND ? wxNOT_FOUND : index + 1;
    }

    void selectLibraryRow() {
        const int row = editorRow();
        if (row == library->GetSelectedRow()) return;
        if (row == wxNOT_FOUND) library->UnselectAll();
        else library->SelectRow(row);
    }

    void refreshLibrary() {
        libraryPaths.Clear();
        if (wxDirExists(presetDir)) {
            wxDir folder(presetDir);
            wxString name;
            for (bool more = folder.IsOpened() && folder.GetFirst(&name, "*.txt", wxDIR_FILES);
                 more; more = folder.GetNext(&name)) {
                auto path = wxFileName(presetDir, name).GetFullPath();
                try { readPreset(path); libraryPaths.Add(path); }
                catch (const std::exception&) { continue; }
            }
        }
        auto* config = wxConfigBase::Get();
        config->SetPath("/PresetFiles");
        wxString key;
        long cursor;
        for (bool more = config->GetFirstEntry(key, cursor); more; more = config->GetNextEntry(key, cursor)) {
            auto path = config->Read(key);
            if (wxFileExists(path) && libraryPaths.Index(path) == wxNOT_FOUND) libraryPaths.Add(path);
        }
        config->SetPath("/");
        libraryPaths.Sort([](const wxString& a, const wxString& b) {
            return wxFileName(a).GetName().CmpNoCase(wxFileName(b).GetName());
        });
        wxArrayString labels;
        for (const auto& path : libraryPaths) {
            auto name = wxFileName(path).GetName();
            labels.Add(name);
        }
        for (size_t i = 0; i < labels.size(); ++i) {
            if ((i && wxFileName(libraryPaths[i-1]).GetName().IsSameAs(labels[i], false)) ||
                (i + 1 < labels.size() && labels[i+1].IsSameAs(labels[i], false)))
                labels[i] += " (" + wxFileName(libraryPaths[i]).GetPath() + ")";
        }
        wxWindowUpdateLocker freeze(library);
        updatingList = true;
        library->DeleteAllItems();
        auto addRow = [&](const wxString& text, const wxBitmapBundle& image) {
            wxVector<wxVariant> cells;
            cells.push_back(libraryCell(text, image));
            library->AppendItem(cells);
        };
        addRow("Device", deviceImage);
        for (const auto& label : labels) addRow(label, presetImage);
        selectLibraryRow();
        updatingList = false;
    }

    void remember(const wxString& path) {
        const auto bytes = path.utf8_str();
        auto key = wxBase64Encode(bytes.data(), bytes.length());
        key.Replace("/", "_");
        key.Replace("=", "");
        auto* config = wxConfigBase::Get();
        if (!config->Write("/PresetFiles/" + key, path) || !config->Flush())
            throw std::runtime_error("Could not remember this preset in the sidebar.");
        refreshLibrary();
    }

    static Preset readPreset(const wxString& path) {
        return loadText(readTextFile(path, 65536));
    }

    void openPreset(const wxString& path) {
        auto p = readPreset(path);
        showPreset(p, path);
        status->SetLabel("Loaded " + wxFileName(path).GetFullName() + " into the editor.");
    }

    wxSizer* field(wxTextCtrl*& text, const wxString& name, const wxString& tip,
                   int scale, int minimum, int maximum, std::optional<size_t> band = {}) {
        auto* input = new wxTextCtrl(panel, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(65, -1)), wxTE_RIGHT);
        text = input;
        input->SetName(name);
        input->SetToolTip(tip);
        input->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { edited(); });
        auto* spin = new wxSpinButton(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_VERTICAL);
        spin->SetName(name + " stepper");
        spin->SetToolTip(tip);
        spin->SetRange(-30000, 30000);
        auto step = [=, this](int count) {
            try {
                const int current = scaledNumber(input->GetValue().ToStdString(), scale, minimum, maximum, "Value");
                const int next = std::clamp(current + count, minimum, maximum);
                if (band) graph->selectBand(*band);
                if (next != current) input->SetValue(decimal(next, scale, scale == 1 ? 0 : scale == 10 ? 1 : 2));
            } catch (const std::runtime_error&) {
                // Keep an unfinished typed value available for correction.
            }
        };
        spin->Bind(wxEVT_SPIN_UP, [step](wxSpinEvent& e) { e.Veto(); step(1); });
        spin->Bind(wxEVT_SPIN_DOWN, [step](wxSpinEvent& e) { e.Veto(); step(-1); });
        auto scroll = [step, remainder = 0](wxMouseEvent& e) mutable {
            if (e.GetWheelAxis() != wxMOUSE_WHEEL_VERTICAL || e.GetWheelDelta() <= 0) { e.Skip(); return; }
            remainder += e.GetWheelRotation();
            const int ticks = remainder / e.GetWheelDelta();
            remainder %= e.GetWheelDelta();
            if (ticks) step(ticks);
        };
        input->Bind(wxEVT_MOUSEWHEEL, scroll);
        spin->Bind(wxEVT_MOUSEWHEEL, scroll);
        auto* pair = new wxBoxSizer(wxHORIZONTAL);
        pair->Add(input, 1, wxALIGN_CENTER_VERTICAL);
        pair->Add(spin, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(2));
        return pair;
    }

    Preset draft() const {
        Preset p;
        p.preamp = scaledNumber(preamp->GetValue().ToStdString(), 10, -120, 120, "Preamp");
        for (size_t i = 0; i < rows.size(); ++i) {
            auto& row = rows[i];
            auto label = "Band " + std::to_string(i + 1);
            p.bands[i] = {
                scaledNumber(row.frequency->GetValue().ToStdString(), 1, 20, 20000, label + " frequency"),
                scaledNumber(row.gain->GetValue().ToStdString(), 10, -120, 120, label + " gain"),
                scaledNumber(row.q->GetValue().ToStdString(), 100, 10, 1000, label + " Q"),
                static_cast<Shape>(row.shape->GetSelection())};
        }
        return p;
    }

    void updateTools() {
        const bool valid = validation->GetLabel().empty();
        const bool ready = connection == Connection::Online && !pending.valid();
        const bool interactive = panel->IsEnabled();
        for (auto tool : {Open, AutoEq, Reset}) toolbar->EnableTool(tool, interactive);
        toolbar->EnableTool(Save, valid && interactive);
        toolbar->EnableTool(Read, ready);
        toolbar->EnableTool(Apply, ready && valid);
    }

    void edited() {
        ++revision;
        if (!pending.valid()) status->SetLabel("");
        try {
            const auto p = draft();
            dirty = !draftName.empty() || p != baseline;
            graph->setCurve(p);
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

    void fillFields(const Preset& p) {
        preamp->ChangeValue(decimal(p.preamp, 10, 1));
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& b = p.bands[i];
            rows[i].shape->SetSelection(static_cast<int>(b.shape));
            rows[i].frequency->ChangeValue(wxString::Format("%d", b.hz));
            rows[i].gain->ChangeValue(decimal(b.gain, 10, 1));
            rows[i].q->ChangeValue(decimal(b.q, 100, 2));
        }
    }

    void showPreset(const Preset& p, const wxString& file = {}, const wxString& name = {}, bool device = false) {
        fillFields(p);
        editingDevice = device;
        filename = file;
        draftName = name;
        selectLibraryRow();
        baseline = p;
        edited();
    }

    void presetFile(bool save) {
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
                const auto p = draft();
                const auto contents = saveText(p);
                wxTempFile file(dialog.GetPath());
                if (!file.IsOpened() || !file.Write(contents.data(), contents.size()) || !file.Commit())
                    throw std::runtime_error("Could not save the preset file.");
                showPreset(p, dialog.GetPath());
                remember(dialog.GetPath());
                status->SetLabel("Preset saved to " + dialog.GetFilename());
            } else {
                openPreset(dialog.GetPath());
                remember(dialog.GetPath());
            }
        } catch (const std::exception& e) {
            wxMessageBox(wxString::FromUTF8(e.what()), "Preset file", wxOK | wxICON_ERROR, this);
        }
    }

    void deviceAction(Operation action) {
        if (pending.valid()) return;
        try {
            auto p = action == Operation::Apply ? draft() : Preset{};
            operation = action;
            pending = usb.submit([p, action] {
                auto device = openDevice();
                if (action == Operation::Apply) {
                    applyCurve(*device, p);
                    return p;
                }
                return readCurve(*device);
            });
            status->SetLabel(action == Operation::Apply ? "Applying EQ to User 1 and checking readback…" : "Reading active EQ…");
            if (action != Operation::Connect) panel->Disable();
            updateTools();
            readRevision = revision;
            timer.Start(80);
        } catch (const std::exception& e) {
            status->SetLabel(wxString::FromUTF8(e.what()));
        }
    }

    void setConnection(Connection state) {
        if (connection == state) return;
        connection = state;
        const bool online = state == Connection::Online;
        const bool offline = state == Connection::Offline;
        const auto ink = online ? wxColour("#299769") : panel->GetForegroundColour();
        connectionIcon->SetBitmap(icon(online ? glyph::plugged : offline ? glyph::unplugged : glyph::unknown, ink));
        const wxString tip = online ? "JA11 connected" : offline ? "JA11 disconnected" : "USB status unavailable";
        connectionIcon->SetToolTip(tip);
        connectionIcon->SetName(tip);
        devicePreset.reset();
        updateTools();
        if (online) deviceAction(Operation::Connect);
    }

    void checkConnection() {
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

    void finished(wxTimerEvent&) {
        if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        timer.Stop();
        panel->Enable();
        try {
            devicePreset = pending.get();
            if (operation != Operation::Connect || (!dirty && revision == readRevision)) {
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

    void command(int id) {
        if (!panel->IsEnabled() || !toolbar->GetToolEnabled(id)) return;
        switch (id) {
        case Open: presetFile(false); break;
        case Save: presetFile(true); break;
        case Read: deviceAction(Operation::Read); break;
        case Apply: deviceAction(Operation::Apply); break;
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
            edited();
            status->SetLabel("Reset to flat.");
            break;
        }
    }

    wxSizer* buildSidebar() {
        auto* side = new wxBoxSizer(wxVERTICAL);
        library = new wxDataViewListCtrl(panel, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(196, 200)),
                                         wxDV_NO_HEADER | wxBORDER_NONE);
        library->SetName("Presets");
        library->AppendIconTextColumn("Preset", wxDATAVIEW_CELL_INERT, FromDIP(182), wxALIGN_LEFT, 0);
        library->SetRowHeight(FromDIP(34));
#ifdef __WXOSX_COCOA__
        stylePresetList(*library);
#else
        library->SetBackgroundColour(panel->GetBackgroundColour());
#endif
        deviceImage = systemIcon("hifispeaker", wxART_HARDDISK, 16);
        presetImage = systemIcon("waveform", wxART_NORMAL_FILE, 16);
        side->Add(library, 1, wxEXPAND);
        library->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED, [this](wxDataViewEvent&) {
            const int row = library->GetSelectedRow();
            if (updatingList || row == wxNOT_FOUND || row == editorRow()) return;
            try {
                if (row == 0) {
                    if (devicePreset) showPreset(*devicePreset, {}, {}, true);
                    else if (connection == Connection::Online) deviceAction(Operation::Read);
                    else status->SetLabel("Connect the JA11 to load its active EQ.");
                } else if (static_cast<size_t>(row - 1) < libraryPaths.size()) {
                    const wxString path = libraryPaths[row - 1];
                    openPreset(path);
                }
            } catch (const std::exception& err) { status->SetLabel(wxString::FromUTF8(err.what())); }
            selectLibraryRow();
        });
        auto* chooseFolder = new wxButton(panel, wxID_ANY, "Choose preset folder…");
        chooseFolder->SetBitmap(systemIcon("folder", wxART_FOLDER_OPEN, 16));
        chooseFolder->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            wxDirDialog dialog(this, "Choose preset folder", presetDir, wxDD_DIR_MUST_EXIST);
            if (dialog.ShowModal() != wxID_OK) return;
            presetDir = dialog.GetPath();
            auto* config = wxConfigBase::Get();
            if (!config->Write("/PresetFolder", presetDir) || !config->Flush())
                status->SetLabel("Could not remember this preset folder for the next launch.");
            refreshLibrary();
        });
        side->Add(chooseFolder, 0, wxTOP | wxEXPAND, FromDIP(6));
        return side;
    }

    void buildToolbar() {
        toolbar = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT);
        struct Action { int id; const char* label; const char* symbol; wxArtID art; int key; bool shift; };
        const std::array<Action, 6> actions{{
            {Open, "Open preset", "folder", wxART_FILE_OPEN, 'O', false},
            {Save, "Save preset", "square.and.arrow.down", wxART_FILE_SAVE, 'S', false},
            {Read, "Read from DAC", "arrow.down.to.line", wxART_GO_DOWN, 'R', false},
            {Apply, "Apply to User 1", "arrow.up.to.line", wxART_GO_UP, WXK_RETURN, false},
            {AutoEq, "AutoEq", "slider.horizontal.3", wxART_HELP_SETTINGS, 'E', false},
            {Reset, "Reset editor to flat", "arrow.counterclockwise", wxART_UNDO, 'R', true}
        }};
        std::array<wxAcceleratorEntry, actions.size()> keys;
        for (size_t i = 0; i < actions.size(); ++i) {
            const auto& a = actions[i];
            keys[i].Set(wxACCEL_CMD | (a.shift ? wxACCEL_SHIFT : 0), a.key, a.id);
#ifdef __WXMAC__
            wxString shortcut = "Cmd+";
#else
            wxString shortcut = "Ctrl+";
#endif
            if (a.shift) shortcut += "Shift+";
            shortcut += a.key == WXK_RETURN ? wxString("Enter") : wxString(wxChar(a.key));
            if (a.id == Read || a.id == AutoEq) toolbar->AddSeparator();
            toolbar->AddTool(a.id, a.label, systemIcon(a.symbol, a.art, 18), wxString(a.label) + " (" + shortcut + ")");
            Bind(wxEVT_MENU, [this](wxCommandEvent& e) { command(e.GetId()); }, a.id);
        }
        toolbar->Realize();
        SetAcceleratorTable(wxAcceleratorTable(keys.size(), keys.data()));
    }

public:
    Editor() : wxFrame(nullptr, wxID_ANY, "JA11 EQ") {
#ifdef __WXMSW__
        SetIcon(wxICON(JA11_ICON));
#elif defined(__WXGTK__)
        wxIcon windowIcon;
        windowIcon.CopyFromBitmap(wxBitmap::NewFromPNGData(appIconPng, sizeof(appIconPng)));
        SetIcon(windowIcon);
#endif
        panel = new wxPanel(this);
        auto* outer = new wxBoxSizer(wxHORIZONTAL);
        auto* side = buildSidebar();
        outer->Add(side, 0, wxEXPAND | wxLEFT | wxTOP | wxBOTTOM, FromDIP(8));
        auto* body = new wxBoxSizer(wxVERTICAL);
        outer->AddSpacer(FromDIP(10));
        outer->Add(body, 1, wxEXPAND | wxTOP | wxRIGHT | wxBOTTOM, FromDIP(12));
        auto* header = new wxBoxSizer(wxHORIZONTAL);
        auto* title = new wxStaticText(panel, wxID_ANY, "JadeAudio JA11");
        title->SetFont(title->GetFont().Scaled(1.5).Bold());
        header->Add(title, 0, wxALIGN_CENTER_VERTICAL);
        auto ink = panel->GetForegroundColour();
        connectionIcon = new wxStaticBitmap(panel, wxID_ANY, icon(glyph::unknown, ink));
        connectionIcon->SetName("Checking JA11 connection");
        connectionIcon->SetToolTip("Checking JA11 connection");
        header->Add(connectionIcon, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
        header->AddStretchSpacer();
        header->Add(new wxStaticText(panel, wxID_ANY, "Preamp (dB)"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
        header->Add(field(preamp, "Preamp gain", "−12 to +12 dB in 0.1 dB steps", 10, -120, 120),
                    0, wxALIGN_CENTER_VERTICAL);

        buildToolbar();
        body->Add(header, 0, wxEXPAND);
        body->AddSpacer(FromDIP(10));
        graph = new ResponseGraph(panel, [this](size_t i, const Band& b) {
            rows[i].frequency->ChangeValue(wxString::Format("%d", b.hz));
            rows[i].gain->ChangeValue(decimal(b.gain, 10, 1));
            rows[i].q->ChangeValue(decimal(b.q, 100, 2));
            edited();
        });
        body->Add(graph, 1, wxEXPAND);
        body->AddSpacer(FromDIP(14));
        auto* grid = new wxFlexGridSizer(5, FromDIP(6), FromDIP(12));
        for (int col = 1; col < 5; ++col) grid->AddGrowableCol(col);
        for (auto label : {"Band", "Filter", "Frequency (Hz)", "Gain (dB)", "Q"}) {
            auto* heading = new wxStaticText(panel, wxID_ANY, label);
            heading->SetFont(heading->GetFont().Smaller().Bold());
            grid->Add(heading, 0, grid->GetItemCount() < 2 ? wxALIGN_LEFT : wxALIGN_RIGHT);
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            auto number = wxString::Format("%d", int(i + 1));
            grid->Add(new wxStaticText(panel, wxID_ANY, number), 0, wxALIGN_CENTER_VERTICAL);
            auto& row = rows[i];
            auto name = "Band " + number + " ";
            row.shape = new wxChoice(panel, wxID_ANY);
            for (auto shape : {"Peak", "Low shelf", "High shelf"}) row.shape->Append(shape);
            row.shape->SetName(name + "filter");
            row.shape->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { edited(); });
            grid->Add(row.shape, 1, wxEXPAND);
            grid->Add(field(row.frequency, name + "frequency", "20 to 20,000 Hz in whole hertz", 1, 20, 20000, i), 1, wxEXPAND);
            grid->Add(field(row.gain, name + "gain", "−12 to +12 dB in 0.1 dB steps", 10, -120, 120, i), 1, wxEXPAND);
            grid->Add(field(row.q, name + "Q", "0.10 to 10.00 in 0.01 steps", 100, 10, 1000, i), 1, wxEXPAND);
            for (wxWindow* control : std::array<wxWindow*, 4>{row.shape, row.frequency, row.gain, row.q}) {
                control->Bind(wxEVT_SET_FOCUS, [this, i](wxFocusEvent& e) {
                    graph->selectBand(i);
                    e.Skip();
                });
            }
        }
        body->Add(grid, 0, wxEXPAND);
        validation = new wxStaticText(panel, wxID_ANY, "");
        body->Add(validation, 0, wxEXPAND | wxTOP, FromDIP(8));
        validation->Hide();
        status = new wxStaticText(panel, wxID_ANY, "");
        body->Add(status, 0, wxEXPAND | wxTOP, FromDIP(8));
        panel->SetSizer(outer);
        auto* frameSizer = new wxBoxSizer(wxVERTICAL);
        frameSizer->Add(panel, 1, wxEXPAND);
        SetSizerAndFit(frameSizer);
        SetMinSize(GetSize());
        Centre();
        refreshLibrary();
        showPreset(Preset{});
        Bind(wxEVT_TIMER, &Editor::finished, this, timer.GetId());
        Bind(wxEVT_TIMER, [this](wxTimerEvent&) { checkConnection(); }, connectionTimer.GetId());
        checkConnection();
        connectionTimer.Start(1000);
    }
};

class App final : public wxApp {
    bool OnInit() override {
        SetAppName("JA11 EQ");
#ifdef __WXOSX_COCOA__
        setApplicationIcon();
#endif
        try {
            (new Editor)->Show();
            return true;
        } catch (const std::exception& e) {
            wxMessageBox(wxString::FromUTF8(e.what()), "Could not open JA11 EQ", wxOK | wxICON_ERROR);
            return false;
        }
    }
};
}
wxIMPLEMENT_APP(App);
