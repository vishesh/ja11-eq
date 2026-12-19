#pragma once
#include "device/device.hpp"
#include <wx/frame.h>
#include <wx/timer.h>
#include <wx/bmpbndl.h>
#include <optional>

class wxDataViewListCtrl;
class wxStaticBitmap;
class wxStaticText;
class wxChoice;
class wxTextCtrl;
class wxPanel;

namespace ja11 {
class ResponseGraph;

// Owns the current draft and coordinates the controls, preset library and USB jobs.
class Editor final : public wxFrame {
public:
    Editor();

private:
    struct BandRow {
        wxChoice* shape;
        wxTextCtrl *frequency, *gain, *q;
    };
    enum Tool { Open = wxID_HIGHEST + 1, Save, Read, Apply, AutoEq, Reset };
    enum class Operation { Read, Connect, Apply };
    enum class Connection { Checking, Online, Offline, Unknown };

    wxPanel* panel;
    wxTextCtrl* preamp;
    std::array<BandRow, bandCount> rows{};
    ResponseGraph* graph;
    wxStaticText *status, *validation;
    wxToolBar* toolbar;
    wxStaticBitmap* connectionIcon;

    wxDataViewListCtrl* library;
    wxBitmapBundle deviceImage, presetImage;
    bool updatingList = false;
    wxArrayString libraryPaths;
    wxString presetDir;

    Preset baseline;
    wxString filename, draftName;
    bool dirty = false;
    bool editingDevice = false;
    unsigned long revision = 0, revisionAtStart = 0;

    Connection connection = Connection::Checking;
    Operation operation = Operation::Read;
    std::optional<Preset> devicePreset;
    wxTimer operationTimer{this}, connectionTimer{this};
    UsbWorker usb;
    std::future<bool> discovery;
    std::future<Preset> pending;

    void buildLayout();
    wxSizer* buildSidebar();
    void buildToolbar();
    wxSizer* buildHeader();
    wxSizer* buildBandGrid();
    wxSizer* buildField(wxTextCtrl*& text, const wxString& name, const wxString& tip,
                        ValueRange range, std::optional<size_t> band = {});
    Preset readFields() const;
    void fillFields(const Preset& preset);
    void fillBandValues(size_t index, const Band& band);

    void onCommand(int id);
    void updateTools();
    void onEdit();
    void showPreset(const Preset& preset, const wxString& file = {}, const wxString& name = {}, bool device = false);
    int editorRow() const;
    void selectLibraryRow();
    void refreshLibrary();
    void onLibrarySelection();
    void choosePresetFolder();
    void openPreset(const wxString& path);
    void showPresetFileDialog(bool save);

    void updateConnectionIcon();
    void setConnection(Connection state);
    void checkConnection();
    void startDeviceAction(Operation action);
    void finishDeviceAction(wxTimerEvent&);
};
}
