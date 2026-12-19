#include "catalog.hpp"
#include "storage/text_file.hpp"
#include <wx/filename.h>
#include <curl/curl.h>
#include <cstdint>
#include <memory>
#include <stdexcept>

namespace ja11 {
namespace {
const std::string upstream = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/";

void cacheText(const wxString& path, const std::string& data) {
    if (!wxFileName(path).Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL))
        throw std::runtime_error("Cannot create the AutoEq cache directory.");
    writeTextFile(path, data, "Cannot save the AutoEq cache.");
}

size_t appendChunk(char* data, size_t size, size_t count, void* context) {
    auto& text = *static_cast<std::string*>(context);
    const auto bytes = size * count;
    if (bytes > responseFileLimit - text.size()) return 0;
    try { text.append(data, bytes); } catch (...) { return 0; }
    return bytes;
}

int checkCancellation(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<std::atomic_bool*>(context)->load() ? 1 : 0;
}

// The encoded result path distinguishes measurements from different labs.
// Keep the FNV-1a filename stable across launches and app updates.
wxString cacheFilename(const std::string& path) {
    uint64_t key = 14695981039346656037ULL;
    for (unsigned char c : path) key = (key ^ c) * 1099511628211ULL;
    return wxString::Format("%016llx.csv", static_cast<unsigned long long>(key));
}
}

void initializeDownloads() {
    static const auto init = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (init != CURLE_OK) throw std::runtime_error("Could not initialize HTTPS.");
}

std::string downloadText(const std::string& url, std::atomic_bool& cancel) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("Could not start the download.");
    std::string body;
    auto handle = curl.get();
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, appendChunk);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, checkCancellation);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &cancel);
    const auto error = curl_easy_perform(handle);
    if (error != CURLE_OK)
        throw std::runtime_error(std::string("Download failed: ") + curl_easy_strerror(error));
    return body;
}

std::vector<Headphone> AutoEqCatalog::cachedIndex() const {
    const auto path = directory + "index.md";
    if (!wxFileExists(path)) return {};
    return headphoneIndex(readTextFile(path, responseFileLimit));
}

std::vector<Headphone> AutoEqCatalog::updateIndex() const {
    const auto text = download(upstream + "results/README.md");
    auto entries = headphoneIndex(text);
    cacheText(directory + "index.md", text);
    return entries;
}

Measurement AutoEqCatalog::response(const std::string& path, const wxString& name,
                                    bool targetCurve, bool refresh) const {
    wxString cache;
    std::string url;
    if (targetCurve) {
        cache = directory + name + ".csv";
        url = upstream + "targets/" + path + ".csv";
    } else {
        cache = directory + cacheFilename(path);
        // AutoEq repeats the final directory name in the CSV filename.
        url = upstream + "results/" + path + path.substr(path.rfind('/')) + ".csv";
    }
    if (!refresh && wxFileExists(cache))
        return parseMeasurement(readTextFile(cache, responseFileLimit), targetCurve);

    const auto text = download(url);
    auto measurement = parseMeasurement(text, targetCurve);
    cacheText(cache, text);
    return measurement;
}
}
