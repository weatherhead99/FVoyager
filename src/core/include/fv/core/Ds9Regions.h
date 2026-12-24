#pragma once
// ds9 region files (.reg): reading them into Regions in frame coordinates,
// and writing Regions out (docs/DESIGN.md §5). No GUI dependency.

#include "fv/core/Geometry.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

class FrameWorld;
class Metadata;

/// How a region file's coordinates land on a frame.
///
/// ds9's image coordinates are the image's pixels counted from 1, placed
/// in the frame by `imageToFrame`: for a frame of one image, that layer's
/// placement, so they are its own pixels as in ds9; for a mosaic, identity,
/// so they are frame coordinates plus 1. Physical coordinates go through
/// `physicalToImage` first.
/// Celestial coordinates go through the header WCS of `world`, and only
/// when the file's system is the header's own (fk5 and icrs count as one);
/// no conversion between sky systems is made.
struct Ds9Coordinates {
    /// The frame's world coordinates; celestial regions need its header WCS.
    const FrameWorld* world = nullptr;
    /// Image pixels (from 0) -> frame coordinates.
    Affine2D imageToFrame;
    /// ds9 physical -> image coordinates (both from 1), from a header's
    /// LTM/LTV (ds9PhysicalToImage). Unset: physical is image.
    std::optional<Affine2D> physicalToImage;
    /// A frame point on the image (its centre, say): where the WCS's other
    /// axes, such as a cube's third, are read.
    double referenceX = 0.0, referenceY = 0.0;
};

/// ds9's physical -> image map from a header's LTM1_1, LTM1_2, LTM2_1,
/// LTM2_2, LTV1 and LTV2 (image = LTM physical + LTV). nullopt if the header
/// has none of them, or they make a singular map.
FV_CORE_EXPORT std::optional<Affine2D> ds9PhysicalToImage(const Metadata& header);

struct Ds9ReadResult {
    std::vector<Region> regions;
    /// One line per skipped shape or setting: "line 7: annulus regions are
    /// not supported".
    std::vector<std::string> warnings;
};

/// Reads a ds9 region file's text (format 4.x, and older files whose
/// shapes look the same). Shapes: circle, ellipse, box, polygon, point
/// (with ds9's point types), line, vector and text; annuli, pandas,
/// projections, rulers, compasses, segments and composites are skipped
/// with a warning. Properties read: text, tag, color, width, dash, fill,
/// font (text size), textangle, point, line and vector. Regions get
/// source "ds9"; a region without text is named after its tag, or its
/// shape, with the label hidden.
FV_CORE_EXPORT Ds9ReadResult readDs9Regions(std::string_view text, const Ds9Coordinates& coordinates);

/// What writeDs9Regions writes coordinates in.
enum class Ds9System {
    Image,   ///< ds9 image coordinates (see Ds9Coordinates)
    Sky,     ///< the header WCS's own celestial system, in degrees; sizes in arcseconds
};

struct Ds9WriteResult {
    std::string text;
    /// Regions left out (e.g. outside the sky projection), one line each.
    std::vector<std::string> warnings;
};

/// Writes regions as a ds9 region file (format 4.1), one shape a line.
/// Labels become text={...}; a hidden label's name becomes tag={...}.
/// Invisible regions are written too: the caller picks what to write.
FV_CORE_EXPORT Ds9WriteResult writeDs9Regions(std::span<const Region> regions, Ds9System system,
                                              const Ds9Coordinates& coordinates);

/// Why regions cannot be written in Ds9System::Sky for `world`, or nullopt
/// if they can: it needs a celestial header WCS in a system ds9 names.
FV_CORE_EXPORT std::optional<std::string> ds9SkyUnavailable(const FrameWorld* world);

} // namespace fv
