#pragma once
// World coordinates from a FITS header, through wcslib (docs/DESIGN.md §3,
// "World coordinates"). One Wcs is one coordinate description of a header:
// the primary (alt ' ') or an alternate ('A'..'Z').
//
// Pixel coordinates here are FVoyager's: 0-based, pixel (0, 0) is FITS
// pixel (1, 1). Pixel axes beyond the ones given (a cube's planes) are 0,
// the first plane.
//
// Built without wcslib (FV_HAVE_WCSLIB off), available() is false, headers
// list no alternates and fromHeader throws.

#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fv {

class FV_CORE_EXPORT WcsError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// One world axis.
struct WcsAxis {
    std::string type;   ///< CTYPEi, e.g. "RA---TAN", "LINEAR", "" if unset
    std::string unit;   ///< CUNITi after wcsfix, e.g. "deg", "mm", "" if unset
};

class FV_CORE_EXPORT Wcs {
public:
    /// True if FVoyager was built with wcslib.
    static bool available();

    /// The coordinate descriptions the header has: ' ' for the primary,
    /// 'A'..'Z' for alternates, in that order. Empty if there are none (or
    /// no wcslib). Headers that wcslib cannot parse at all give none.
    static std::vector<char> alternates(const Metadata& header);

    /// The description `alt` of the header, checked with wcsset. Throws
    /// WcsError if there is none, or it is invalid (with wcslib's reason).
    static Wcs fromHeader(const Metadata& header, char alt = ' ');

    Wcs(const Wcs&);
    Wcs& operator=(const Wcs&);
    Wcs(Wcs&&) noexcept;
    Wcs& operator=(Wcs&&) noexcept;
    ~Wcs();

    char alt() const;
    /// WCSNAMEa, if given.
    const std::string& name() const;
    /// Number of axes (pixel and world: wcslib's naxis).
    int axisCount() const;
    const std::vector<WcsAxis>& axes() const;
    /// Indices of the celestial longitude and latitude world axes, or -1.
    int longitudeAxis() const;
    int latitudeAxis() const;
    bool celestial() const { return longitudeAxis() >= 0 && latitudeAxis() >= 0; }
    /// The celestial system in ds9's names: "icrs", "fk5" (equinox J2000),
    /// "fk4" (B1950), "galactic" or "ecliptic". Others (an FK5 of another
    /// equinox, GAPPT, ...) give a description that is none of those; a
    /// description that is not celestial gives "".
    const std::string& celestialSystem() const;
    /// No celestial or spectral axes, no distortions: world is an affine
    /// function of pixel.
    bool linear() const;

    /// World coordinates of a pixel; nullopt where it has none (outside a
    /// projection's valid region). `pixel` may give fewer axes than
    /// axisCount(); the rest are 0. The result has axisCount() values.
    std::optional<std::vector<double>> pixelToWorld(std::span<const double> pixel) const;
    std::optional<std::vector<double>> pixelToWorld(double x, double y) const;

    /// The pixel (0-based) of world coordinates; nullopt if none. `world`
    /// must give axisCount() values.
    std::optional<std::vector<double>> worldToPixel(std::span<const double> world) const;

    /// For a linear description of at least two axes, whose first two world
    /// axes depend only on the first two pixel axes: the map from pixel (x,
    /// y) to those world axes. nullopt otherwise.
    std::optional<Affine2D> linearMap() const;

private:
    struct Impl;
    explicit Wcs(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// The header records as FITS cards for a WCS parser: 80 characters each,
/// no END. Values that read as numbers or as T/F are written as they are,
/// the rest as quoted strings; COMMENT, HISTORY, blank, HIERARCH and
/// over-long records are left out. Exposed for tests.
FV_CORE_EXPORT std::string headerCards(const Metadata& header);

} // namespace fv
