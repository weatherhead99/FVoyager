#pragma once
// The readout layout of one CCD amplifier image: where the serial and
// parallel prescan and overscan and the light-sensitive image area are,
// from the prescan and image sizes and the readout corner. No Qt, so it is
// unit-tested on its own (tests/test_ccd_layout.cpp).
//
// The serial register runs along x (rows are read out pixel by pixel along
// x), or along y when the file stores the detector transposed
// (serialAlongY). The readout corner is the corner of the image, in its
// own pixels (y up, FITS pixel (1, 1) at the bottom left), where the
// amplifier is; a layer flipped or turned on the canvas shows it elsewhere
// (shownCorner). Counting from that corner, along the serial direction:
// serial prescan, image columns, then serial overscan (whatever is left);
// along the parallel direction: parallel prescan, image rows, then parallel
// overscan. Serial regions span the image rows, parallel regions the image
// columns; the corners where both overscans meet are in neither. "Columns"
// and "rows" are the detector's: along y, the image columns run along y.

#include "fv/core/Geometry.h"
#include "fv/core/Region.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::plugins::ccdregions {

enum class Corner { BottomLeft, BottomRight, TopLeft, TopRight };

/// "bottom-left", ... (the remote API's names); parseCorner also accepts
/// "lower-left" etc. and the initials ("bl").
std::string cornerName(Corner corner);
std::optional<Corner> parseCorner(std::string_view text);

/// Where the corner `own` of a layer's own pixels appears on the canvas
/// through the layer's placement: flips and quarter turns move it. A
/// placement that is not axis-aligned keeps it.
Corner shownCorner(Corner own, const fv::Affine2D& toFrame);
/// The corner of the layer's own pixels that appears at `shown`.
Corner ownCorner(Corner shown, const fv::Affine2D& toFrame);

/// The detector, in physical (unbinned) pixels. With binning, each count is
/// divided by the factor of the image axis it runs along, rounded down.
struct Geometry {
    long long serialPrescan = 0;     ///< columns before the image, along the serial register
    long long parallelPrescan = 0;   ///< rows before the image, along the parallel direction
    long long columns = 0;           ///< image columns (along the serial register)
    long long rows = 0;              ///< image rows
    int binX = 1;                    ///< binning along the image's x axis (as CCDSUM's first value)
    int binY = 1;                    ///< binning along y
    bool serialAlongY = false;       ///< the serial register runs along y (the file is transposed)
    friend bool operator==(const Geometry&, const Geometry&) = default;
};

/// A rectangle of whole pixels, 0-based and inclusive, in the image's own
/// pixels (x0 <= x1, y0 <= y1).
struct Section {
    std::string name;   ///< "image area", "serial overscan", ...
    long long x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    friend bool operator==(const Section&, const Section&) = default;
};

/// "[x0+1:x1+1,y0+1:y1+1]", as DATASEC and BIASSEC are written.
std::string fitsSection(const Section& s);

struct Layout {
    std::string error;                 ///< why there is no layout (sizes do not fit)
    long long serialOverscan = 0;      ///< binned pixels left after prescan and image, along x
    long long parallelOverscan = 0;    ///< along y
    /// "serial prescan", "image area", "serial overscan", "parallel
    /// prescan", "parallel overscan" (empty ones left out).
    std::vector<Section> sections;
    const Section* find(std::string_view name) const;
};

/// The layout of an image of width x height pixels read out at `corner`.
Layout computeLayout(const Geometry& geometry, long long width, long long height, Corner corner);

/// Regions for a layout: one per section plus "DATASEC (CCD)" (the image
/// area) and "BIASSEC (CCD)" (the serial overscan), whose descriptions are
/// the FITS sections. source = "ccd"; `layer` as in fv::Region. The two
/// FITS equivalents start hidden (they repeat the other rectangles).
std::vector<fv::Region> layoutRegions(const Layout& layout, int layer);

inline constexpr const char* kSource = "ccd";
inline constexpr const char* kDatasec = "DATASEC (CCD)";
inline constexpr const char* kBiassec = "BIASSEC (CCD)";

} // namespace fv::plugins::ccdregions
