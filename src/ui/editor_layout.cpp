#include "editor.hpp"
#include "band_labels.hpp"
#include "graph.hpp"
#include "icons.hpp"
#include "native_ui.hpp"
#ifdef __WXGTK__
#include "app_icon.hpp"
#endif
#include <wx/wx.h>
#include <wx/accel.h>
#include <wx/dataview.h>
#include <wx/spinbutt.h>
#include <wx/statbmp.h>
#include <wx/toolbar.h>
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace ja11 {
namespace {
wxString decimal(int value, ValueRange range) {
    const int scale = range.scale;
    const int digits = scale == 1 ? 0 : scale == 10 ? 1 : 2;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(digits) << double(value) / scale;
    return wxString::FromUTF8(out.str());
}
}

wxSizer* Editor::buildField(wxTextCtrl*& text, const wxString& name, const wxString& tip,
                            ValueRange range, std::optional<size_t> band) {
    auto* input = new wxTextCtrl(panel, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(65, -1)), wxTE_RIGHT);
    text = input;
    input->SetName(name);
    input->SetToolTip(tip);
    input->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { onEdit(); });
    auto* spin = new wxSpinButton(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_VERTICAL);
    spin->SetName(name + " stepper");
    spin->SetToolTip(tip);
    spin->SetRange(-30000, 30000);
    auto step = [=, this](int count) {
        try {
            const int current = scaledNumber(input->GetValue().ToStdString(), range, "Value");
            const int next = std::clamp(current + count, range.minimum, range.maximum);
            if (band) graph->selectBand(*band);
            if (next != current) input->SetValue(decimal(next, range));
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

Preset Editor::readFields() const {
    Preset preset;
    preset.preamp = scaledNumber(preamp->GetValue().ToStdString(), gainRange, "Preamp");
    for (size_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        auto label = "Band " + std::to_string(i + 1);
        preset.bands[i] = {
            scaledNumber(row.frequency->GetValue().ToStdString(), frequencyRange, label + " frequency"),
            scaledNumber(row.gain->GetValue().ToStdString(), gainRange, label + " gain"),
            scaledNumber(row.q->GetValue().ToStdString(), qRange, label + " Q"),
            static_cast<Shape>(row.shape->GetSelection())};
    }
    return preset;
}

// ChangeValue avoids sending another edit event while reflecting a graph drag.
void Editor::fillBandValues(size_t index, const Band& band) {
    auto& row = rows[index];
    row.frequency->ChangeValue(wxString::Format("%d", band.hz));
    row.gain->ChangeValue(decimal(band.gain, gainRange));
    row.q->ChangeValue(decimal(band.q, qRange));
}

void Editor::fillFields(const Preset& preset) {
    preamp->ChangeValue(decimal(preset.preamp, gainRange));
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i].shape->SetSelection(static_cast<int>(preset.bands[i].shape));
        fillBandValues(i, preset.bands[i]);
    }
}

wxSizer* Editor::buildSidebar() {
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
    library->Bind(wxEVT_DATAVIEW_SELECTION_CHANGED, [this](wxDataViewEvent&) { onLibrarySelection(); });
    auto* chooseFolder = new wxButton(panel, wxID_ANY, "Choose preset folder…");
    chooseFolder->SetBitmap(systemIcon("folder", wxART_FOLDER_OPEN, 16));
    chooseFolder->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { choosePresetFolder(); });
    side->Add(chooseFolder, 0, wxTOP | wxEXPAND, FromDIP(6));
    return side;
}

void Editor::buildToolbar() {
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
        const auto& action = actions[i];
        keys[i].Set(wxACCEL_CMD | (action.shift ? wxACCEL_SHIFT : 0), action.key, action.id);
#ifdef __WXMAC__
        wxString shortcut = "Cmd+";
#else
        wxString shortcut = "Ctrl+";
#endif
        if (action.shift) shortcut += "Shift+";
        shortcut += action.key == WXK_RETURN ? wxString("Enter") : wxString(wxChar(action.key));
        if (action.id == Read || action.id == AutoEq) toolbar->AddSeparator();
        const auto help = wxString(action.label) + " (" + shortcut + ")";
        toolbar->AddTool(action.id, action.label, systemIcon(action.symbol, action.art, 18), help);
        Bind(wxEVT_MENU, [this](wxCommandEvent& e) { onCommand(e.GetId()); }, action.id);
    }
    toolbar->Realize();
    SetAcceleratorTable(wxAcceleratorTable(keys.size(), keys.data()));
}

wxSizer* Editor::buildHeader() {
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
    header->Add(buildField(preamp, "Preamp gain", "−12 to +12 dB in 0.1 dB steps", gainRange),
                0, wxALIGN_CENTER_VERTICAL);

    return header;
}

wxSizer* Editor::buildBandGrid() {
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
        for (auto shape : shapeLabels) row.shape->Append(shape);
        row.shape->SetName(name + "filter");
        row.shape->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { onEdit(); });
        grid->Add(row.shape, 1, wxEXPAND);
        grid->Add(buildField(row.frequency, name + "frequency", "20 to 20,000 Hz in whole hertz",
                             frequencyRange, i), 1, wxEXPAND);
        grid->Add(buildField(row.gain, name + "gain", "−12 to +12 dB in 0.1 dB steps", gainRange, i), 1, wxEXPAND);
        grid->Add(buildField(row.q, name + "Q", "0.10 to 10.00 in 0.01 steps", qRange, i), 1, wxEXPAND);
        for (wxWindow* control : std::array<wxWindow*, 4>{row.shape, row.frequency, row.gain, row.q}) {
            control->Bind(wxEVT_SET_FOCUS, [this, i](wxFocusEvent& e) {
                graph->selectBand(i);
                e.Skip();
            });
        }
    }
    return grid;
}

void Editor::buildLayout() {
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
    auto* header = buildHeader();
    buildToolbar();
    body->Add(header, 0, wxEXPAND);
    body->AddSpacer(FromDIP(10));
    graph = new ResponseGraph(panel, [this](size_t index, const Band& band) {
        fillBandValues(index, band);
        onEdit();
    });
    body->Add(graph, 1, wxEXPAND);
    body->AddSpacer(FromDIP(14));
    body->Add(buildBandGrid(), 0, wxEXPAND);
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
}
}
