#include "autoeq_dialog.hpp"
#include "autoeq.hpp"
#include "graph.hpp"
#include "file_text.hpp"
#include <wx/wx.h>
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
        list->Set(labels);
        if (row != wxNOT_FOUND) list->SetSelection(row);
    }

public:
    std::optional<Measurement> imported;

    ResponsePicker(wxWindow* parent, bool target, std::function<void()> onChange)
        : wxPanel(parent), isTarget(target), changed(std::move(onChange)) {
        auto* column = new wxBoxSizer(wxVERTICAL);
        auto* label = new wxStaticText(this, wxID_ANY, target ? "Target response" : "Source headphones");
        label->SetFont(label->GetFont().Bold());
        column->Add(label, 0, wxBOTTOM, FromDIP(4));
        search = new wxSearchCtrl(this, wxID_ANY);
        search->SetDescriptiveText(target ? "Find a target or headphones" : "Find headphones");
        column->Add(search, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
        list = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(255, 115)));
        list->SetName(label->GetLabel());
        column->Add(list, 1, wxEXPAND);
        auto* import = new wxButton(this, wxID_ANY, target ? "Import target CSV…" : "Import measurement CSV…");
        column->Add(import, 0, wxTOP, FromDIP(4));
        SetSizer(column);
        search->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            auto prior = selected();
            filter(prior ? &*prior : nullptr);
            changed();
        });
        list->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { changed(); });
        import->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            wxFileDialog file(this, "Import frequency response", "", "",
                              "Response data (*.csv;*.txt)|*.csv;*.txt", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
            if (file.ShowModal() != wxID_OK) return;
            try {
                auto m = parseMeasurement(readTextFile(file.GetPath(), limit), isTarget);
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
    wxStaticText* summary;
    wxButton *refresh, *generate, *accept;
    std::optional<GeneratedEq> preview;

    void invalidate() {
        preview.reset();
        graph->setCurve({});
        accept->Disable();
        const auto s = source->selected(), t = target->selected();
        if (s && s->kind == Kind::Imported && source->imported->correction.empty() &&
            t && t->kind == Kind::Recommended)
            target->selectFlat();
        generate->Enable(s && t);
        auto downloadable = [](const auto& item) {
            return item && (item->kind == Kind::Headphone || item->kind == Kind::TargetCurve);
        };
        refresh->Enable(downloadable(s) || downloadable(t));
        summary->SetLabel("");
    }

    void loadCatalog(const std::vector<Headphone>& entries) {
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
        auto p = fitMeasurement(*from, to ? &*to : nullptr, t->kind == Kind::Flat);
        auto name = s->name;
        if (t->kind != Kind::Recommended) name += " → " + t->name;
        preview = GeneratedEq{p, name};
        graph->setCurve(p);
        summary->SetLabel(wxString::Format("Preamp %+.1f dB", p.preamp / 10.0));
        accept->Enable();
        Layout();
    }

    wxButton* action(wxSizer* bar, const wxString& label, std::function<void()> run) {
        auto* button = new wxButton(this, wxID_ANY, label);
        button->Bind(wxEVT_BUTTON, [this, run](wxCommandEvent&) {
            try { run(); }
            catch (const std::exception& e) {
                wxMessageBox(wxString::FromUTF8(e.what()), "AutoEq", wxOK | wxICON_ERROR, this);
            }
        });
        bar->Add(button, 0, wxLEFT, FromDIP(4));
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
        pickers->AddSpacer(FromDIP(12));
        pickers->Add(target, 1, wxEXPAND);
        body->Add(pickers, 1, wxEXPAND);

        auto* heading = new wxBoxSizer(wxHORIZONTAL);
        auto* label = new wxStaticText(this, wxID_ANY, "EQ preview");
        label->SetFont(label->GetFont().Bold());
        heading->Add(label);
        heading->AddStretchSpacer();
        summary = new wxStaticText(this, wxID_ANY, "");
        heading->Add(summary);
        body->Add(heading, 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(8));
        graph = new ResponseGraph(this);
        body->Add(graph, 1, wxEXPAND);
        auto* footer = new wxBoxSizer(wxHORIZONTAL);
        action(footer, "Update catalog", [this] {
            auto text = download(this, upstream + "results/README.md");
            auto entries = headphoneIndex(text);
            cacheText(dir + "index.md", text);
            loadCatalog(entries);
        });
        refresh = action(footer, "Refresh data", [this] {
            invalidate();
            response(*source, true);
            response(*target, true);
            summary->SetLabel("Response data updated");
            Layout();
        });
        footer->AddStretchSpacer();
        footer->Add(new wxButton(this, wxID_CANCEL, "Cancel"));
        generate = action(footer, "Generate EQ", [this] { generatePreview(); });
        accept = new wxButton(this, wxID_OK, "Use in editor");
        footer->Add(accept, 0, wxLEFT, FromDIP(4));
        body->Add(footer, 0, wxEXPAND | wxTOP, FromDIP(10));
        auto* root = new wxBoxSizer(wxVERTICAL);
        root->Add(body, 1, wxEXPAND | wxALL, FromDIP(14));
        SetSizerAndFit(root);
        SetMinSize(GetSize());

        loadCatalog({});
        if (wxFileExists(dir + "index.md")) {
            try { loadCatalog(headphoneIndex(readTextFile(dir + "index.md", limit))); }
            catch (const std::exception&) { summary->SetLabel("Update the catalog to repair the local index."); }
        } else {
            summary->SetLabel("Update the catalog or import a measurement.");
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
