#pragma once

#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    friend bool operator==(const Rgba&, const Rgba&) = default;
};

/// Packs to 0xAARRGGBB, the layout of QImage::Format_ARGB32.
constexpr std::uint32_t toArgb32(Rgba c) {
    return (std::uint32_t{c.a} << 24) | (std::uint32_t{c.r} << 16) | (std::uint32_t{c.g} << 8) | c.b;
}

struct ColorStop {
    double position = 0.0;   ///< 0..1
    Rgba color;
    friend bool operator==(const ColorStop&, const ColorStop&) = default;
};

/// Piecewise-linear colour gradient defined by stops, as edited by the
/// gradient editor. Stops are kept sorted by position; positions outside
/// the first/last stop take the end colours.
class FV_CORE_EXPORT ColorMap {
public:
    ColorMap();   ///< grey
    explicit ColorMap(std::vector<ColorStop> stops, std::string name = {});

    /// Built-in presets: grey, viridis, inferno, magma, plasma, thermal,
    /// flame, bipolar; "<preset>_r" is the preset reversed (matplotlib's
    /// convention; "grey_r" draws bright values dark). Unknown names return
    /// grey.
    static ColorMap preset(std::string_view name);
    static const std::vector<std::string>& presetNames();
    /// A presetNames() entry, optionally with the "_r" suffix.
    static bool isPresetName(std::string_view name);

    /// The map run backwards (stop at p moves to 1 - p). A preset's name
    /// gains or loses "_r", so reversing twice gives the preset back.
    ColorMap reversed() const;

    const std::string& name() const { return name_; }
    const std::vector<ColorStop>& stops() const { return stops_; }

    /// Replaces the stops (sorted; at least one required). Clears the preset
    /// name, since the map is now custom.
    void setStops(std::vector<ColorStop> stops);

    Rgba colorAt(double t) const;

    /// `size` ARGB32 entries sampling the map evenly from 0 to 1.
    std::vector<std::uint32_t> lut(std::size_t size) const;

    friend bool operator==(const ColorMap& a, const ColorMap& b) { return a.stops_ == b.stops_; }

private:
    std::vector<ColorStop> stops_;
    std::string name_;
};

} // namespace fv
