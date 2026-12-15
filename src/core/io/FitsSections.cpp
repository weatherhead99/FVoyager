#include "fv/core/io/FitsSections.h"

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

std::optional<FitsSection> parseFitsSection(std::string_view s) {
    FitsSection sec;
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

Region sectionRegion(std::string name, const FitsSection& section) {
    // FITS pixel n (1-based) is data pixel n - 1.
    return Region::pixelRect(std::move(name), section.x0 - 1, section.x1 - 1, section.y0 - 1, section.y1 - 1);
}

bool isImageFrameSection(std::string_view keyword) {
    const KnownSection* k = known(keyword);
    return k ? k->imageFrame : true;   // unknown *SEC keywords: assume this HDU's pixels
}

std::vector<Region> headerSectionRegions(const Metadata& header) {
    std::vector<Region> regions;
    std::set<std::string> seen;
    std::size_t otherIndex = 0;
    for (const MetadataRecord& record : header.records()) {
        const std::string& key = record.key;
        if (key.size() < 4 || key.compare(key.size() - 3, 3, "SEC") != 0) continue;
        if (!seen.insert(key).second) continue;
        const auto section = parseFitsSection(record.value);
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
