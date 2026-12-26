#include "fv/core/io/HeaderSections.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <set>
#include <string>
#include <utility>

namespace fv::io {

namespace {

void skipSpaces(std::string_view& s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
}

bool expect(std::string_view& s, char c) {
    skipSpaces(s);
    if (s.empty() || s.front() != c) return false;
    s.remove_prefix(1);
    return true;
}

std::optional<long long> number(std::string_view& s) {
    skipSpaces(s);
    long long value = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc{} || value < 1) return std::nullopt;
    s.remove_prefix(static_cast<std::size_t>(end - s.data()));
    return value;
}

struct KnownSection {
    std::string_view keyword;
    Rgba color;
    bool imageFrame;
};

// Colours chosen to stay distinguishable on grey and on viridis-like maps.
constexpr std::array<KnownSection, 6> kKnown{{
    {"DATASEC", {80, 220, 80, 255}, true},    // green
    {"BIASSEC", {255, 90, 70, 255}, true},    // red
    {"TRIMSEC", {60, 200, 255, 255}, true},   // cyan
    {"DETSEC", {255, 210, 40, 255}, false},   // yellow
    {"CCDSEC", {230, 90, 230, 255}, false},   // magenta
    {"AMPSEC", {150, 150, 255, 255}, false},  // light blue
}};

// For other *SEC keywords (PRESCAN/OVERSCAN variants, …).
constexpr std::array<Rgba, 4> kOtherColors{{
    {255, 150, 40, 255},
    {200, 255, 120, 255},
    {255, 255, 255, 255},
    {120, 255, 210, 255},
}};

const KnownSection* known(std::string_view keyword) {
    for (const auto& k : kKnown)
        if (k.keyword == keyword) return &k;
    return nullptr;
}

} // namespace

std::optional<HeaderSection> parseHeaderSection(std::string_view s) {
    HeaderSection sec;
    if (!expect(s, '[')) return std::nullopt;
    const auto x0 = number(s);
    if (!x0 || !expect(s, ':')) return std::nullopt;
    const auto x1 = number(s);
    if (!x1 || !expect(s, ',')) return std::nullopt;
    const auto y0 = number(s);
    if (!y0 || !expect(s, ':')) return std::nullopt;
    const auto y1 = number(s);
    if (!y1 || !expect(s, ']')) return std::nullopt;
    skipSpaces(s);
    if (!s.empty()) return std::nullopt;
    sec.x0 = *x0;
    sec.x1 = *x1;
    sec.y0 = *y0;
    sec.y1 = *y1;
    return sec;
}

Region sectionRegion(std::string name, const HeaderSection& section) {
    // FITS pixel n (1-based) is data pixel n - 1.
    return Region::pixelRect(std::move(name), section.x0 - 1, section.x1 - 1, section.y0 - 1, section.y1 - 1);
}

bool isImageFrameSection(std::string_view keyword) {
    const KnownSection* k = known(keyword);
    return k ? k->imageFrame : true;   // unknown *SEC keywords: assume this HDU's pixels
}

std::string sectionProblem(std::string_view text) {
    if (parseHeaderSection(text)) return {};
    std::string_view s = text;
    skipSpaces(s);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.size() < 2 || s.front() != '[' || s.back() != ']') return "is not enclosed in [ ]";
    s = s.substr(1, s.size() - 2);

    // Split into axes and fields, noting each kind of problem once.
    std::vector<std::string_view> axes;
    for (std::size_t start = 0;;) {
        const std::size_t comma = s.find(',', start);
        axes.push_back(s.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start));
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    std::vector<std::string> problems;
    const auto note = [&](std::string p) {
        if (std::find(problems.begin(), problems.end(), p) == problems.end()) problems.push_back(std::move(p));
    };
    if (axes.size() != 2) note("has " + std::to_string(axes.size()) + " axes instead of 2");
    for (std::string_view axis : axes) {
        std::size_t fields = 1;
        for (char c : axis) fields += c == ':' ? 1 : 0;
        if (fields == 3) note("has a third (step) field per axis, as in start:stop:step");
        else if (fields != 2) note("has an axis that is not a range a:b");
        for (std::size_t start = 0;;) {
            const std::size_t colon = axis.find(':', start);
            std::string_view field = axis.substr(start, colon == std::string_view::npos ? std::string_view::npos : colon - start);
            while (!field.empty() && std::isspace(static_cast<unsigned char>(field.front()))) field.remove_prefix(1);
            while (!field.empty() && std::isspace(static_cast<unsigned char>(field.back()))) field.remove_suffix(1);
            long long value = 0;
            const auto [end, ec] = std::from_chars(field.data(), field.data() + field.size(), value);
            if (field.empty() || ec != std::errc{} || end != field.data() + field.size())
                note("has values that are not integers");
            else if (value < 1)
                note("has zero or negative pixel indices (FITS pixels start at 1)");
            if (colon == std::string_view::npos) break;
            start = colon + 1;
        }
    }
    if (problems.empty()) return "is not of the form [x1:x2,y1:y2]";
    std::string out;
    for (std::size_t i = 0; i < problems.size(); ++i) out += (i == 0 ? "" : "; ") + problems[i];
    return out;
}

std::vector<UnreadableSection> unreadableHeaderSections(const Metadata& header) {
    std::vector<UnreadableSection> out;
    std::set<std::string> seen;
    for (const MetadataRecord& record : header.records()) {
        const std::string& key = record.key;
        if (key.size() < 4 || key.compare(key.size() - 3, 3, "SEC") != 0) continue;
        if (!seen.insert(key).second) continue;
        std::string_view value = record.value;
        skipSpaces(value);
        if (value.empty() || value.front() != '[') continue;   // not meant as a section (e.g. a number)
        std::string problem = sectionProblem(record.value);
        if (!problem.empty()) out.push_back({key, record.value, std::move(problem), {}});
    }
    return out;
}

std::vector<Region> headerSectionRegions(const Metadata& header) {
    std::vector<Region> regions;
    std::set<std::string> seen;
    std::size_t otherIndex = 0;
    for (const MetadataRecord& record : header.records()) {
        const std::string& key = record.key;
        if (key.size() < 4 || key.compare(key.size() - 3, 3, "SEC") != 0) continue;
        if (!seen.insert(key).second) continue;
        const auto section = parseHeaderSection(record.value);
        if (!section) continue;

        Region r = sectionRegion(key, *section);
        r.source = "header";
        r.description = record.value;
        if (const KnownSection* k = known(key)) {
            r.style.color = k->color;
            r.visible = k->imageFrame;
            r.style.dashed = !k->imageFrame;   // other coordinate frame: dashed
        } else {
            r.style.color = kOtherColors[otherIndex++ % kOtherColors.size()];
            r.visible = false;
        }
        regions.push_back(std::move(r));
    }
    return regions;
}

} // namespace fv::io
