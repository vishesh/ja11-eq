#include "autoeq.hpp"
#include <cmath>
#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>

namespace ja11 {
std::vector<Headphone> headphoneIndex(const std::string& markdown) {
    std::istringstream input(markdown);
    std::vector<Headphone> entries;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (!line.starts_with("- [") || !line.ends_with(')')) continue;
        const auto split = line.rfind("](./");
        if (split == std::string::npos || split <= 3) continue;
        auto path = line.substr(split + 4, line.size() - split - 5);
        if (path.find('/') == std::string::npos || path.find("..") != std::string::npos ||
            path.find_first_of("?#\\\r\n ") != std::string::npos) continue;
        entries.push_back({line.substr(3, split - 3), path});
    }
    if (entries.empty()) throw std::runtime_error("The download has no AutoEq headphone entries.");
    return entries;
}

static std::vector<std::string> splitRow(std::string line) {
    std::replace(line.begin(), line.end(), '\t', ',');
    std::istringstream stream(line);
    std::vector<std::string> cells;
    for (std::string cell; std::getline(stream, cell, ',');) {
        const auto first = cell.find_first_not_of(" \r");
        cells.push_back(first == std::string::npos ? "" :
            cell.substr(first, cell.find_last_not_of(" \r") - first + 1));
    }
    return cells;
}

static double number(const std::string& cell) {
    std::istringstream in(cell);
    in.imbue(std::locale::classic());
    double value;
    char extra;
    if (!(in >> value) || in >> extra || !std::isfinite(value))
        throw std::runtime_error("Invalid number in response data.");
    return value;
}

void Measurement::validate() const {
    if (hz.size() != response.size() ||
        (!correction.empty() && hz.size() != correction.size()))
        throw std::runtime_error("Each frequency needs a corresponding response level.");
    if (hz.size() < 2 || hz.front() > 100 || hz.back() < 6000)
        throw std::runtime_error("Response data must cover at least 100 Hz to 6 kHz.");
    double previous = 0;
    for (size_t i = 0; i < hz.size(); ++i) {
        if (!std::isfinite(hz[i]) || hz[i] <= previous)
            throw std::runtime_error("Response frequencies must be positive and strictly increasing.");
        if (!(std::abs(response[i]) <= 300) ||
            (!correction.empty() && !(std::abs(correction[i]) <= 300)))
            throw std::runtime_error("Invalid response or correction level.");
        previous = hz[i];
    }
}

static std::vector<std::string> headerCells(const std::string& line) {
    auto cells = splitRow(line);
    for (auto& cell : cells)
        for (auto& c : cell) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return cells;
}

bool hasMeasuredAndTargetResponses(const std::string& csv) {
    const auto start = csv.starts_with("\xef\xbb\xbf") ? 3 : 0;
    const auto cells = headerCells(csv.substr(start, csv.find('\n') - start));
    auto has = [&](const char* label) { return std::find(cells.begin(), cells.end(), label) != cells.end(); };
    return has("frequency") && has("target") && (has("smoothed") || has("raw"));
}

Measurement parseMeasurement(const std::string& csv, bool target) {
    Measurement measurement;
    std::istringstream in(csv);
    const auto start = csv.starts_with("\xef\xbb\xbf") ? 3 : 0;
    in.seekg(start);
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error("Empty response file.");
    const auto cells = headerCells(line);
    auto column = [&](const char* label) {
        return static_cast<size_t>(std::find(cells.begin(), cells.end(), label) - cells.begin());
    };
    const auto hz = column("frequency");
    // A target import may also be a measured headphone without a target column.
    auto db = column(target ? "target" : "smoothed");
    if (target && db == cells.size()) db = column("smoothed");
    if (db == cells.size()) db = column("raw");
    const auto correction = column("equalization");
    const bool header = hz != cells.size();
    if (header && db == cells.size() && cells.size() == 2) db = 1 - hz;
    if (header && db == cells.size()) throw std::runtime_error("Missing response column.");
    if (!header) { in.clear(); in.seekg(start); }
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        const auto row = splitRow(line);
        if ((header && row.size() != cells.size()) || (!header && row.size() != 2))
            throw std::runtime_error("Expected frequency and response data in CSV or tab-separated columns.");
        const double frequency = number(row[header ? hz : 0]);
        const double level = number(row[header ? db : 1]);
        measurement.hz.push_back(frequency);
        measurement.response.push_back(level);
        if (header && correction < cells.size()) measurement.correction.push_back(number(row[correction]));
    }
    measurement.validate();
    return measurement;
}
}
