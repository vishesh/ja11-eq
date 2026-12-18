#include "autoeq_dialog.hpp"
#include "autoeq.hpp"
#include "graph.hpp"
#include "native_ui.hpp"
#include "file_text.hpp"
#include <wx/wx.h>
#include <wx/choicdlg.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/progdlg.h>
#include <wx/srchctrl.h>
#include <curl/curl.h>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>

namespace ja11 {
namespace {
constexpr size_t limit = 4 * 1024 * 1024;
const std::string upstream = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/";

void cacheText(const wxString& path, const std::string& data) {
    if (!wxFileName(path).Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL))
        throw std::runtime_error("Cannot create the AutoEq cache directory.");
    wxTempFile file(path);
    if (!file.IsOpened() || !file.Write(data.data(), data.size()) || !file.Commit())
        throw std::runtime_error("Cannot save the AutoEq cache.");
}

size_t append(char* data, size_t size, size_t count, void* context) {
    auto& text = *static_cast<std::string*>(context);
    const auto bytes = size * count;
    if (bytes > limit - text.size()) return 0;
    try { text.append(data, bytes); } catch (...) { return 0; }
    return bytes;
}

int progress(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<std::atomic_bool*>(context)->load() ? 1 : 0;
}

std::string download(wxWindow* parent, const std::string& url) {
    static const auto init = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (init != CURLE_OK) throw std::runtime_error("Could not initialize HTTPS.");
    wxProgressDialog dialog("AutoEq update", "Downloading data from AutoEq…", 100, parent,
                            wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE);
    std::atomic_bool cancel{false};
    auto task = std::async(std::launch::async, [&] {
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
        if (!curl) throw std::runtime_error("Could not start the download.");
        std::string body;
        auto h = curl.get();
        curl_easy_setopt(h, CURLOPT_URL, url.c_str());
        curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 8L);
        curl_easy_setopt(h, CURLOPT_TIMEOUT, 30L);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, append);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &body);
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress);
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, &cancel);
        const auto error = curl_easy_perform(h);
        if (error != CURLE_OK)
            throw std::runtime_error(std::string("Download failed: ") + curl_easy_strerror(error));
        return body;
    });
    while (task.wait_for(std::chrono::milliseconds(40)) != std::future_status::ready)
        if (!dialog.Pulse()) cancel = true;
    return task.get();
}

enum class Kind { Headphone, Recommended, Flat, TargetCurve, Imported };

struct ResponseChoice {
    Kind kind;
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
    std::vector<size_t> visible;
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
        import->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            wxFileDialog file(this, "Import frequency response", "", "",
                              "Response data (*.csv;*.txt)|*.csv;*.txt", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
            if (file.ShowModal() != wxID_OK) return;
            try {
                const auto csv = readTextFile(file.GetPath(), limit);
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
                auto m = parseMeasurement(csv, targetColumn);
                if (localFile) choices.erase(choices.begin());
                localFile = ResponseChoice{Kind::Imported, file.GetFilename(), file.GetPath().ToStdString(wxConvUTF8)};
                choices.insert(choices.begin(), *localFile);
                imported = std::move(m);
                search->ChangeValue("");
                filter(&*localFile);
                changed();
            } catch (const std::exception& e) {
                wxMessageBox(wxString::FromUTF8(e.what()), "Import response", wxOK | wxICON_ERROR, this);
            }
        });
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
            choices.push_back({Kind::Recommended, "AutoEq recommended", {}});
            if (!prior) prior = choices.back();
            choices.push_back({Kind::Flat, "Flat response", {}});
            choices.push_back({Kind::TargetCurve, "Harman over-ear 2018", "Harman%20over-ear%202018"});
            choices.push_back({Kind::TargetCurve, "Harman in-ear 2019", "Harman%20in-ear%202019"});
        }
        for (const auto& h : catalog)
            choices.push_back({Kind::Headphone, wxString::FromUTF8(h.name), h.path});
        filter(prior ? &*prior : nullptr);
    }

    void selectFlat() {
        search->ChangeValue("");
        ResponseChoice flat{Kind::Flat, "Flat response", {}};
        filter(&flat);
    }
};

class CatalogDialog final : public wxDialog {
    const wxString dir = wxStandardPaths::Get().GetUserLocalDataDir() + "/AutoEq/";
    ResponsePicker *source, *target;
    ResponseGraph* graph;
    wxPanel* bandTable;
    std::array<std::array<wxStaticText*, 4>, 5> bandCells{};
    wxStaticText* summary;
    wxButton *catalog, *primary;
    bool hasCatalog = false;
    std::optional<GeneratedEq> preview;

    bool canRefresh() const {
        auto downloadable = [](const auto& item) {
            return item && (item->kind == Kind::Headphone || item->kind == Kind::TargetCurve);
        };
        return downloadable(source->selected()) || downloadable(target->selected());
    }

    void invalidate() {
        preview.reset();
        graph->setCurve({});
        bandTable->Hide();
        primary->SetLabel("Preview EQ");
        const auto s = source->selected(), t = target->selected();
        if (s && s->kind == Kind::Imported && source->imported->correction.empty() &&
            t && t->kind == Kind::Recommended)
            target->selectFlat();
        primary->Enable(s && t);
        catalog->SetLabel(hasCatalog || canRefresh() ? "Catalog ▾" : "Download catalog");
        summary->SetLabel("");
        Layout();
    }

    void loadCatalog(const std::vector<Headphone>& entries) {
        hasCatalog = !entries.empty();
        source->setCatalog(entries);
        target->setCatalog(entries);
        invalidate();
    }

    std::optional<Measurement> response(ResponsePicker& picker, bool update) {
        const auto item = picker.selected();
        if (!item || item->kind == Kind::Recommended || item->kind == Kind::Flat) return {};
        if (item->kind == Kind::Imported) return picker.imported;
        const bool targetCurve = item->kind == Kind::TargetCurve;
        wxString cache;
        std::string url;
        if (targetCurve) {
            cache = dir + item->name + ".csv";
            url = upstream + "targets/" + item->path + ".csv";
        } else {
            uint64_t key = 14695981039346656037ULL;
            for (unsigned char c : item->path) key = (key ^ c) * 1099511628211ULL;
            cache = dir + wxString::Format("%016llx.csv", static_cast<unsigned long long>(key));
            url = upstream + "results/" + item->path + item->path.substr(item->path.rfind('/')) + ".csv";
        }
        if (!update && wxFileExists(cache)) return parseMeasurement(readTextFile(cache, limit), targetCurve);
        auto text = download(this, url);
        auto m = parseMeasurement(text, targetCurve);
        cacheText(cache, text);
        return m;
    }

    void generatePreview() {
        invalidate();
        const auto s = source->selected(), t = target->selected();
        if (!s || !t) return;
        const auto from = response(*source, false);
        const auto to = response(*target, false);
        wxBusyCursor wait;
        FitQuality quality{};
        auto p = fitMeasurement(*from, to ? &*to : nullptr, t->kind == Kind::Flat, &quality);
        auto name = s->name;
        if (t->kind != Kind::Recommended) name += " → " + t->name;
        preview = GeneratedEq{p, name};
        graph->setCurve(p);
        for (size_t i = 0; i < p.bands.size(); ++i) {
            const auto& band = p.bands[i];
            const auto shape = band.shape == Shape::Peak ? "Peak" : band.shape == Shape::LowShelf ? "Low shelf" : "High shelf";
            bandCells[i][0]->SetLabel(shape);
            bandCells[i][1]->SetLabel(wxString::Format("%d", band.hz));
            bandCells[i][2]->SetLabel(wxString::Format("%+.1f", band.gain / 10.0));
            bandCells[i][3]->SetLabel(wxString::Format("%.2f", band.q / 100.0));
        }
        bandTable->Show();
        auto details = wxString::Format("Fit %.2f dB RMS    ·    Preamp %+.1f dB", quality.rmsDb, p.preamp / 10.0);
        if (quality.peakDb > .01) details += wxString::Format("    ·    Peak %+.2f dB after preamp", quality.peakDb);
        summary->SetLabel(details);
        primary->SetLabel("Use in editor");
        Layout();
    }

    void updateCatalog() {
        auto text = download(this, upstream + "results/README.md");
        auto entries = headphoneIndex(text);
        cacheText(dir + "index.md", text);
        loadCatalog(entries);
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
        const auto id = catalog->GetPopupMenuSelectionFromUser(menu, 0, catalog->GetSize().y);
        if (id == update->GetId()) updateCatalog();
        if (id == refresh->GetId()) {
            invalidate();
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

public:
    explicit CatalogDialog(wxWindow* parent)
        : wxDialog(parent, wxID_ANY, "AutoEq", wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
        auto* body = new wxBoxSizer(wxVERTICAL);
        auto* pickers = new wxBoxSizer(wxHORIZONTAL);
        source = new ResponsePicker(this, false, [this] { invalidate(); });
        target = new ResponsePicker(this, true, [this] { invalidate(); });
        pickers->Add(source, 1, wxEXPAND);
        pickers->AddSpacer(FromDIP(18));
        pickers->Add(target, 1, wxEXPAND);
        body->Add(pickers, 1, wxEXPAND);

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
        bandTable = new wxPanel(this);
        auto* values = new wxFlexGridSizer(5, FromDIP(7), FromDIP(12));
        for (const auto* title : {"Band", "Filter", "Hz", "dB", "Q"}) {
            auto* label = new wxStaticText(bandTable, wxID_ANY, title);
            label->SetFont(label->GetFont().Smaller().Bold());
            values->Add(label, 0, values->GetItemCount() < 2 ? wxALIGN_LEFT : wxALIGN_RIGHT);
        }
        for (size_t i = 0; i < bandCells.size(); ++i) {
            values->Add(new wxStaticText(bandTable, wxID_ANY, wxString::Format("%d", int(i + 1))));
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
        result->Add(bandTable, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, FromDIP(14));
        body->Add(result, 1, wxEXPAND);
        auto* footer = new wxBoxSizer(wxHORIZONTAL);
        catalog = action(footer, "Download catalog", [this] { catalogActions(); });
        catalog->SetBitmap(systemIcon("arrow.triangle.2.circlepath", wxART_REDO, 14));
        footer->AddStretchSpacer();
        footer->Add(new wxButton(this, wxID_CANCEL, "Cancel"), 0, wxALIGN_CENTER_VERTICAL);
        footer->AddSpacer(FromDIP(6));
        primary = action(footer, "Preview EQ", [this] {
            if (preview) EndModal(wxID_OK);
            else generatePreview();
        });
        primary->SetDefault();
        body->Add(footer, 0, wxEXPAND | wxTOP, FromDIP(12));
        auto* root = new wxBoxSizer(wxVERTICAL);
        root->Add(body, 1, wxEXPAND | wxALL, FromDIP(18));
        SetSizerAndFit(root);
        SetMinSize(GetSize());

        loadCatalog({});
        if (wxFileExists(dir + "index.md")) {
            try { loadCatalog(headphoneIndex(readTextFile(dir + "index.md", limit))); }
            catch (const std::exception&) { summary->SetLabel("Update the catalog to repair the local index."); }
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
