#include "ui/editor.hpp"
#include "ui/native_ui.hpp"
#include <wx/wx.h>

namespace {
class App final : public wxApp {
    bool OnInit() override {
        SetAppName("JA11 EQ");
#ifdef __WXOSX_COCOA__
        setApplicationIcon();
#endif
        try {
            (new ja11::Editor)->Show();
            return true;
        } catch (const std::exception& e) {
            wxMessageBox(wxString::FromUTF8(e.what()), "Could not open JA11 EQ", wxOK | wxICON_ERROR);
            return false;
        }
    }
};
}
wxIMPLEMENT_APP(App);
