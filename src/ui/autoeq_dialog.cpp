#include "autoeq_dialog.hpp"
#include "autoeq/catalog.hpp"
#include "band_labels.hpp"
#include "graph.hpp"
#include "native_ui.hpp"
#include "storage/text_file.hpp"
#include <wx/wx.h>
#include <wx/choicdlg.h>
#include <wx/stdpaths.h>
#include <wx/progdlg.h>
#include <wx/srchctrl.h>
#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>

namespace ja11 {
namespace {
std::string downloadWithProgress(wxWindow* parent, const std::string& url) {
    initializeDownloads();
    wxProgressDialog dialog("AutoEq update", "Downloading data from AutoEq…", 100, parent,
                            wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE);
    std::atomic_bool cancel{false};
    auto task = std::async(std::launch::async, [&] {
        return downloadText(url, cancel);
    });
    while (task.wait_for(std::chrono::milliseconds(40)) != std::future_status::ready)
        if (!dialog.Pulse()) cancel = true;
    return task.get();
}

enum class ResponseKind { Headphone, Recommended, Flat, TargetCurve, Imported };

struct ResponseChoice {
    ResponseKind kind;
    wxString name;
    std::string path;
    bool operator==(const ResponseChoice&) const = default;
};

class ResponsePicker final : public wxPanel {
    wxSearchCtrl* search;
    wxListBox* list;
    bool isTarget;
    std::function<void()> changed;
    std::vector<ResponseChoice> choices;
    std::vector<size_t> visible; // List row to unfiltered choice index.
    std::optional<ResponseChoice> localFile;

    void filter(const ResponseChoice* keep) {
        visible.clear();
        wxArrayString labels;
        int row = wxNOT_FOUND;
        const auto query = search->GetValue().Lower();
        for (size_t i = 0; i < choices.size(); ++i) {
            const auto& item = choices[i];
            if (!item.name.Lower().Contains(query)) continue;
            if (keep && item.kind == keep->kind && item.path == keep->path)
                row = static_cast<int>(visible.size());
            visible.push_back(i);
            labels.Add(item.name);
        }
        if (labels.empty()) labels.Add(query.empty() ? "No headphones in catalog" : "No matches");
        list->Set(labels);
        list->Enable(!visible.empty());
        if (row != wxNOT_FOUND) list->SetSelection(row);
    }

    void importResponse() {
        wxFileDialog file(this, "Import frequency response", "", "",
                          "Response data (*.csv;*.txt)|*.csv;*.txt", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (file.ShowModal() != wxID_OK) return;
        try {
            const auto csv = readTextFile(file.GetPath(), responseFileLimit);
            bool targetColumn = isTarget;
            if (isTarget && hasMeasuredAndTargetResponses(csv)) {
                wxArrayString options;
                options.Add("Measured headphone response");
                options.Add("Reference target curve");
                wxSingleChoiceDialog choose(this, "Which response should the EQ match?",
                                            file.GetFilename(), options);
                if (choose.ShowModal() != wxID_OK) return;
                targetColumn = choose.GetSelection() == 1;
            }
            auto measurement = parseMeasurement(csv, targetColumn);
            if (localFile) choices.erase(choices.begin());
            localFile = ResponseChoice{ResponseKind::Imported, file.GetFilename(), file.GetPath().ToStdString(wxConvUTF8)};
            choices.insert(choices.begin(), *localFile);
            imported = std::move(measurement);
            search->ChangeValue("");
            filter(&*localFile);
            changed();
        } catch (const std::exception& e) {
            wxMessageBox(wxString::FromUTF8(e.what()), "Import response", wxOK | wxICON_ERROR, this);
        }
    }

public:
    std::optional<Measurement> imported;

    ResponsePicker(wxWindow* parent, bool target, std::function<void()> onChange)
        : wxPanel(parent), isTarget(target), changed(std::move(onChange)) {
        auto* column = new wxBoxSizer(wxVERTICAL);
        auto* label = new wxStaticText(this, wxID_ANY, target ? "Target response" : "Source headphones");
        label->SetFont(label->GetFont().Bold());
        auto* heading = new wxBoxSizer(wxHORIZONTAL);
        heading->Add(label, 0, wxALIGN_CENTER_VERTICAL);
        heading->AddStretchSpacer();
        auto* import = new wxButton(this, wxID_ANY, "Import…", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        import->SetWindowVariant(wxWINDOW_VARIANT_SMALL);
        import->SetToolTip(target ? "Import a target response CSV" : "Import a headphone measurement CSV");
        heading->Add(import, 0, wxALIGN_CENTER_VERTICAL);
        column->Add(heading, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
        search = new wxSearchCtrl(this, wxID_ANY);
        search->SetDescriptiveText(target ? "Search targets and headphones" : "Search headphones");
        column->Add(search, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
        list = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(275, 138)),
                             0, nullptr, wxLB_SINGLE | wxBORDER_SIMPLE);
        list->SetName(label->GetLabel());
        column->Add(list, 1, wxEXPAND);
        SetSizer(column);
        search->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            auto prior = selected();
            filter(prior ? &*prior : nullptr);
            if (selected() != prior) changed();
        });
        list->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { changed(); });
        import->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { importResponse(); });
    }

    std::optional<ResponseChoice> selected() const {
        const int row = list->GetSelection();
        if (row < 0 || static_cast<size_t>(row) >= visible.size()) return {};
        return choices[visible[row]];
    }

    void setCatalog(const std::vector<Headphone>& catalog) {
        auto prior = selected();
        choices.clear();
        if (localFile) choices.push_back(*localFile);
        if (isTarget) {
            choices.push_back({ResponseKind::Recommended, "AutoEq recommended", {}});
            if (!prior) prior = choices.back();
            choices.push_back({ResponseKind::Flat, "Flat response", {}});
            choices.push_back({ResponseKind::TargetCurve, "Harman over-ear 2018", "Harman%20over-ear%202018"});
            choices.push_back({ResponseKind::TargetCurve, "Harman in-ear 2019", "Harman%20in-ear%202019"});
        }
        for (const auto& headphone : catalog)
            choices.push_back({ResponseKind::Headphone, wxString::FromUTF8(headphone.name), headphone.path});
        filter(prior ? &*prior : nullptr);
    }

    void selectFlat() {
        search->ChangeValue("");
        ResponseChoice flat{ResponseKind::Flat, "Flat response", {}};
        filter(&flat);
    }
};

class CatalogDialog final : public wxDialog {
    AutoEqCatalog catalogData{
        wxStandardPaths::Get().GetUserLocalDataDir() + "/AutoEq/",
        [this](const std::string& url) { return downloadWithProgress(this, url); }
    };
    ResponsePicker *source, *target;
    ResponseGraph* graph;
    wxPanel* bandTable;
    std::array<std::array<wxStaticText*, 4>, bandCount> bandCells{};
    wxStaticText* summary;
    wxButton *catalogButton, *previewButton;
    bool hasCatalog = false;
    std::optional<GeneratedEq> preview;

    bool canRefresh() const {
        auto downloadable = [](const auto& item) {
            return item && (item->kind == ResponseKind::Headphone || item->kind == ResponseKind::TargetCurve);
        };
        return downloadable(source->selected()) || downloadable(target->selected());
    }

    void clearPreview() {
        preview.reset();
        graph->setCurve({});
        bandTable->Hide();
        previewButton->SetLabel("Preview EQ");
        const auto sourceChoice = source->selected(), targetChoice = target->selected();
        if (sourceChoice && sourceChoice->kind == ResponseKind::Imported && source->imported->correction.empty() &&
            targetChoice && targetChoice->kind == ResponseKind::Recommended)
            target->selectFlat();
        previewButton->Enable(sourceChoice && targetChoice);
        catalogButton->SetLabel(hasCatalog || canRefresh() ? "Catalog ▾" : "Download catalog");
        summary->SetLabel("");
        Layout();
    }

    void loadCatalog(const std::vector<Headphone>& entries) {
        hasCatalog = !entries.empty();
        source->setCatalog(entries);
        target->setCatalog(entries);
        clearPreview();
    }

    std::optional<Measurement> response(ResponsePicker& picker, bool update) {
        const auto item = picker.selected();
        if (!item || item->kind == ResponseKind::Recommended || item->kind == ResponseKind::Flat) return {};
        if (item->kind == ResponseKind::Imported) return picker.imported;
        return catalogData.response(item->path, item->name, item->kind == ResponseKind::TargetCurve, update);
    }

    void generatePreview() {
        clearPreview();
        const auto sourceChoice = source->selected(), targetChoice = target->selected();
        if (!sourceChoice || !targetChoice) return;
        const auto from = response(*source, false);
        const auto to = response(*target, false);
        wxBusyCursor wait;
        FitQuality quality{};
        auto preset = fitMeasurement(*from, to ? &*to : nullptr, targetChoice->kind == ResponseKind::Flat, &quality);
        auto name = sourceChoice->name;
        if (targetChoice->kind != ResponseKind::Recommended) name += " → " + targetChoice->name;
        preview = GeneratedEq{preset, name};
        showPreview(preset, quality);
    }

    void showPreview(const Preset& preset, const FitQuality& quality) {
        graph->setCurve(preset);
        for (size_t i = 0; i < preset.bands.size(); ++i) {
            const auto& band = preset.bands[i];
            bandCells[i][0]->SetLabel(shapeLabels[static_cast<int>(band.shape)]);
            bandCells[i][1]->SetLabel(wxString::Format("%d", band.hz));
            bandCells[i][2]->SetLabel(wxString::Format("%+.1f", band.gain / 10.0));
            bandCells[i][3]->SetLabel(wxString::Format("%.2f", band.q / 100.0));
        }
        bandTable->Show();
        auto details = wxString::Format("Fit %.2f dB RMS    ·    Preamp %+.1f dB", quality.rmsDb, preset.preamp / 10.0);
        if (quality.peakDb > .01) details += wxString::Format("    ·    Peak %+.2f dB after preamp", quality.peakDb);
        summary->SetLabel(details);
        previewButton->SetLabel("Use in editor");
        Layout();
    }

    void updateCatalog() {
        loadCatalog(catalogData.updateIndex());
    }

    void catalogActions() {
        const bool refreshable = canRefresh();
        if (!hasCatalog && !refreshable) {
            updateCatalog();
            return;
        }
        wxMenu menu;
        auto* update = menu.Append(wxID_ANY, "Update headphone list");
        auto* refresh = menu.Append(wxID_ANY, "Refresh selected responses");
        refresh->Enable(refreshable);
        const auto id = catalogButton->GetPopupMenuSelectionFromUser(menu, 0, catalogButton->GetSize().y);
        if (id == update->GetId()) updateCatalog();
        if (id == refresh->GetId()) {
            clearPreview();
            response(*source, true);
            response(*target, true);
            summary->SetLabel("Response data updated");
            Layout();
        }
    }

    wxButton* action(wxSizer* bar, const wxString& label, std::function<void()> run) {
        auto* button = new wxButton(this, wxID_ANY, label);
        button->Bind(wxEVT_BUTTON, [this, run](wxCommandEvent&) {
            try { run(); }
            catch (const std::exception& e) {
                wxMessageBox(wxString::FromUTF8(e.what()), "AutoEq", wxOK | wxICON_ERROR, this);
            }
        });
        bar->Add(button, 0, wxALIGN_CENTER_VERTICAL);
        return button;
    }

    void buildPickers(wxSizer* body) {
        auto* pickers = new wxBoxSizer(wxHORIZONTAL);
        source = new ResponsePicker(this, false, [this] { clearPreview(); });
        target = new ResponsePicker(this, true, [this] { clearPreview(); });
        pickers->Add(source, 1, wxEXPAND);
        pickers->AddSpacer(FromDIP(18));
        pickers->Add(target, 1, wxEXPAND);
        body->Add(pickers, 1, wxEXPAND);
    }

    void buildPreview(wxSizer* body) {
        auto* heading = new wxBoxSizer(wxHORIZONTAL);
        auto* label = new wxStaticText(this, wxID_ANY, "Preview");
        label->SetFont(label->GetFont().Bold());
        heading->Add(label);
        heading->AddStretchSpacer();
        summary = new wxStaticText(this, wxID_ANY, "");
        summary->SetToolTip("RMS fit error over the shared measurement range at 48 kHz. Headphone and target-curve matches are level-aligned.");
        heading->Add(summary);
        body->AddSpacer(FromDIP(14));
        body->Add(heading, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
        graph = new ResponseGraph(this);
        graph->SetMinSize(FromDIP(wxSize(365, 185)));
        auto* result = new wxBoxSizer(wxHORIZONTAL);
        result->Add(graph, 1, wxEXPAND);
        buildBandTable();
        result->Add(bandTable, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, FromDIP(14));
        body->Add(result, 1, wxEXPAND);
    }

    void buildBandTable() {
        bandTable = new wxPanel(this);
        auto* values = new wxFlexGridSizer(5, FromDIP(7), FromDIP(12));
        for (const auto* title : {"Band", "Filter", "Hz", "dB", "Q"}) {
            auto* label = new wxStaticText(bandTable, wxID_ANY, title);
            label->SetFont(label->GetFont().Smaller().Bold());
            values->Add(label, 0, values->GetItemCount() < 2 ? wxALIGN_LEFT : wxALIGN_RIGHT);
        }
        for (size_t i = 0; i < bandCells.size(); ++i) {
            values->Add(new wxStaticText(bandTable, wxID_ANY, wxString::Format("%d", int(i + 1))));
            // Reserve room for the widest values before the first preview.
            const wxString samples[] = {"High shelf", "20000", "+12.0", "10.00"};
            for (size_t j = 0; j < bandCells[i].size(); ++j) {
                auto* cell = new wxStaticText(bandTable, wxID_ANY, samples[j], wxDefaultPosition,
                                              wxDefaultSize, j ? wxALIGN_RIGHT : wxALIGN_LEFT);
                cell->SetMinSize(cell->GetBestSize());
                bandCells[i][j] = cell;
                values->Add(cell, 0, wxEXPAND);
            }
        }
        bandTable->SetSizer(values);
    }

    void buildFooter(wxSizer* body) {
        auto* footer = new wxBoxSizer(wxHORIZONTAL);
        catalogButton = action(footer, "Download catalog", [this] { catalogActions(); });
        catalogButton->SetBitmap(systemIcon("arrow.triangle.2.circlepath", wxART_REDO, 14));
        footer->AddStretchSpacer();
        footer->Add(new wxButton(this, wxID_CANCEL, "Cancel"), 0, wxALIGN_CENTER_VERTICAL);
        footer->AddSpacer(FromDIP(6));
        previewButton = action(footer, "Preview EQ", [this] {
            if (preview) EndModal(wxID_OK);
            else generatePreview();
        });
        previewButton->SetDefault();
        body->Add(footer, 0, wxEXPAND | wxTOP, FromDIP(12));
    }

public:
    explicit CatalogDialog(wxWindow* parent)
        : wxDialog(parent, wxID_ANY, "AutoEq", wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
        auto* body = new wxBoxSizer(wxVERTICAL);
        buildPickers(body);
        buildPreview(body);
        buildFooter(body);
        auto* root = new wxBoxSizer(wxVERTICAL);
        root->Add(body, 1, wxEXPAND | wxALL, FromDIP(18));
        SetSizerAndFit(root);
        SetMinSize(GetSize());

        loadCatalog({});
        try {
            const auto entries = catalogData.cachedIndex();
            if (!entries.empty()) loadCatalog(entries);
        } catch (const std::exception&) {
            summary->SetLabel("Update the catalog to repair the local index.");
        }
        Layout();
        CentreOnParent();
    }

    std::optional<GeneratedEq> choose() {
        return ShowModal() == wxID_OK ? preview : std::nullopt;
    }
};
}

std::optional<GeneratedEq> autoEqDialog(wxWindow* parent) {
    CatalogDialog dialog(parent);
    return dialog.choose();
}
}
