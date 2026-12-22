#pragma once
// Colour map files: reading the formats colour maps are shared in, and
// saving FVoyager's own as ParaView JSON. See DESIGN.md, §5 Colour maps.

#include "fv/core/ColorMap.h"
#include "fv/core/export.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

/// Reads a colour map file. The format is chosen by extension, else by
/// content:
/// - `.json`: ParaView JSON (`RGBPoints`, alpha from `Points`);
/// - `.sao`: ds9 / SAOimage PSEUDOCOLOR (RED, GREEN, BLUE, optional ALPHA);
/// - `.cpt`: GMT colour palette tables (RGB only);
/// - `.lut`: ds9 text tables, or ImageJ binary LUTs (768 bytes, or 800
///   with an `ICOL` header);
/// - `.txt`, `.csv`, `.tsv`, `.dat` and others: tables of 3 or 4 columns
///   (r g b [a]), 0–1, or 0–255 when any value is above 1; an index
///   column first (ImageJ's text LUTs) is recognised and dropped.
/// Tables and `.cpt` files are thinned with thinColorStops(). The name is
/// the file's own (ParaView's `Name`), else the file name without its
/// extension. Throws std::invalid_argument saying what is wrong, and
/// std::runtime_error when the file cannot be read.
FV_CORE_EXPORT ColorMap readColorMap(const std::filesystem::path& path);

/// As readColorMap(), from a file's bytes; `fileName` gives the extension
/// and the default name.
FV_CORE_EXPORT ColorMap parseColorMap(std::string_view bytes, std::string_view fileName);

/// The map as ParaView JSON: `[{"Name", "ColorSpace": "RGB", "RGBPoints":
/// [x, r, g, b, ...]}]`, with alpha as opacity `Points` (x, alpha, 0.5, 0)
/// when any stop is not opaque. Stops map one to one, so
/// parseColorMap() gives the same map back.
FV_CORE_EXPORT std::string colorMapJson(const ColorMap& map);

/// Writes colorMapJson() to `path`, whole or not at all. Throws
/// std::runtime_error when it cannot.
FV_CORE_EXPORT void writeColorMap(const ColorMap& map, const std::filesystem::path& path);

/// The fewest of `stops` that reproduce all of them, by linear
/// interpolation, to within `tolerance` colour levels in every channel
/// (Douglas–Peucker). The first and last are always kept, as are both
/// stops of a step (two at one position).
FV_CORE_EXPORT std::vector<ColorStop> thinColorStops(const std::vector<ColorStop>& stops, double tolerance = 1.0);

} // namespace fv
