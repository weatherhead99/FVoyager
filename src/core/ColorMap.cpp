#include "fv/core/ColorMap.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fv {

namespace {

constexpr Rgba hex(std::uint32_t rgb) {
    return Rgba{static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8),
                static_cast<std::uint8_t>(rgb), 255};
}

/// Evenly spaced stops from a list of colours.
std::vector<ColorStop> evenStops(std::initializer_list<std::uint32_t> colours) {
    std::vector<ColorStop> stops;
    const double n = static_cast<double>(colours.size() - 1);
    std::size_t i = 0;
    for (std::uint32_t c : colours) stops.push_back({static_cast<double>(i++) / n, hex(c)});
    return stops;
}

std::vector<ColorStop> presetStops(std::string_view name) {
    // Perceptually uniform maps (matplotlib), sampled at 10 points.
    if (name == "viridis")
        return evenStops({0x440154, 0x482878, 0x3e4989, 0x31688e, 0x26828e,
                          0x1f9e89, 0x35b779, 0x6ece58, 0xb5de2b, 0xfde725});
    if (name == "inferno")
        return evenStops({0x000004, 0x1b0c41, 0x4a0c6b, 0x781c6d, 0xa52c60,
                          0xcf4446, 0xed6925, 0xfb9b06, 0xf7d13d, 0xfcffa4});
    if (name == "magma")
        return evenStops({0x000004, 0x180f3d, 0x440f76, 0x721f81, 0x9e2f7f,
                          0xcd4071, 0xf1605d, 0xfd9668, 0xfeca8d, 0xfcfdbf});
    if (name == "plasma")
        return evenStops({0x0d0887, 0x46039f, 0x7201a8, 0x9c179e, 0xbd3786,
                          0xd8576b, 0xed7953, 0xfb9f3a, 0xfdca26, 0xf0f921});
    // pyqtgraph's gradient presets.
    if (name == "thermal")
        return {{0.0, hex(0x000000)}, {0.3333, hex(0xb90000)}, {0.6666, hex(0xffdc00)}, {1.0, hex(0xffffff)}};
    if (name == "flame")
        return {{0.0, hex(0x000000)}, {0.2, hex(0x0700dc)}, {0.5, hex(0xec0086)},
                {0.8, hex(0xf6f600)}, {1.0, hex(0xffffff)}};
    if (name == "bipolar")
        return {{0.0, hex(0x00ffff)}, {0.25, hex(0x0000ff)}, {0.5, hex(0x000000)},
                {0.75, hex(0xff0000)}, {1.0, hex(0xffff00)}};
    return {{0.0, hex(0x000000)}, {1.0, hex(0xffffff)}};   // grey
}

std::uint8_t lerp(std::uint8_t a, std::uint8_t b, double f) {
    return static_cast<std::uint8_t>(std::lround(a + (b - a) * f));
}

} // namespace

ColorMap::ColorMap() : ColorMap(presetStops("grey"), "grey") {}

ColorMap::ColorMap(std::vector<ColorStop> stops, std::string name) {
    setStops(std::move(stops));   // clears name_
    name_ = std::move(name);
}

namespace {
constexpr std::string_view kReversedSuffix = "_r";

bool endsWithReversed(std::string_view name) {
    return name.size() > kReversedSuffix.size() && name.substr(name.size() - kReversedSuffix.size()) == kReversedSuffix;
}

bool isBasePreset(std::string_view name) {
    const auto& names = ColorMap::presetNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}
} // namespace

ColorMap ColorMap::preset(std::string_view name) {
    if (isBasePreset(name)) return ColorMap(presetStops(name), std::string(name));
    if (endsWithReversed(name)) {
        const std::string_view base = name.substr(0, name.size() - kReversedSuffix.size());
        if (isBasePreset(base)) return ColorMap(presetStops(base), std::string(base)).reversed();
    }
    return ColorMap(presetStops("grey"), "grey");
}

bool ColorMap::isPresetName(std::string_view name) {
    return isBasePreset(name) ||
           (endsWithReversed(name) && isBasePreset(name.substr(0, name.size() - kReversedSuffix.size())));
}

ColorMap ColorMap::reversed() const {
    std::vector<ColorStop> stops(stops_.rbegin(), stops_.rend());
    for (ColorStop& s : stops) s.position = 1.0 - s.position;
    std::string name;
    if (!name_.empty())
        name = endsWithReversed(name_) && isBasePreset(std::string_view(name_).substr(0, name_.size() - kReversedSuffix.size()))
                   ? name_.substr(0, name_.size() - kReversedSuffix.size())
                   : name_ + std::string(kReversedSuffix);
    return ColorMap(std::move(stops), std::move(name));
}

const std::vector<std::string>& ColorMap::presetNames() {
    static const std::vector<std::string> names{"grey",    "viridis", "inferno", "magma",
                                                "plasma",  "thermal", "flame",   "bipolar"};
    return names;
}

void ColorMap::setStops(std::vector<ColorStop> stops) {
    if (stops.empty()) throw std::invalid_argument("a colour map needs at least one stop");
    for (auto& s : stops) s.position = std::clamp(s.position, 0.0, 1.0);
    std::stable_sort(stops.begin(), stops.end(),
                     [](const ColorStop& a, const ColorStop& b) { return a.position < b.position; });
    stops_ = std::move(stops);
    name_.clear();
}

Rgba ColorMap::colorAt(double t) const {
    if (!(t > stops_.front().position)) return stops_.front().color;   // also catches NaN
    if (t >= stops_.back().position) return stops_.back().color;
    auto upper = std::upper_bound(stops_.begin(), stops_.end(), t,
                                  [](double v, const ColorStop& s) { return v < s.position; });
    const ColorStop& hi = *upper;
    const ColorStop& lo = *(upper - 1);
    const double span = hi.position - lo.position;
    const double f = span > 0.0 ? (t - lo.position) / span : 0.0;
    return Rgba{lerp(lo.color.r, hi.color.r, f), lerp(lo.color.g, hi.color.g, f),
                lerp(lo.color.b, hi.color.b, f), lerp(lo.color.a, hi.color.a, f)};
}

std::vector<std::uint32_t> ColorMap::lut(std::size_t size) const {
    std::vector<std::uint32_t> table(size);
    const double denom = size > 1 ? static_cast<double>(size - 1) : 1.0;
    for (std::size_t i = 0; i < size; ++i) table[i] = toArgb32(colorAt(static_cast<double>(i) / denom));
    return table;
}

} // namespace fv
