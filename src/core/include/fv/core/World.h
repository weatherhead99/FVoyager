#pragma once
// A frame's world coordinates (docs/DESIGN.md §3, "World coordinates"):
// a map on top of frame coordinates, which stay in reference pixels. It
// comes from the first source that works: set by hand, an instrument
// profile, or the layers' header WCS (fv::Wcs). Nothing here knows about
// Frame or DIPlib; fv::worldLayers (Frame.h) turns a Frame into the input.

#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/Wcs.h"
#include "fv/core/export.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fv {

/// World coordinates that are a scale and an offset per frame axis:
/// world x = scaleX * frame x + offsetX, and the same for y. What profiles
/// (a focal plane in mm) and settings made by hand give.
struct FV_CORE_EXPORT LinearWorld {
    double scaleX = 1.0, offsetX = 0.0;
    double scaleY = 1.0, offsetY = 0.0;
    std::string unit;              ///< e.g. "mm"; empty: none
    std::string nameX = "x", nameY = "y";

    /// Finite values and non-zero scales.
    bool valid() const;
    Affine2D affine() const { return {scaleX, 0.0, 0.0, scaleY, offsetX, offsetY}; }
    friend bool operator==(const LinearWorld&, const LinearWorld&) = default;
};

enum class WorldSource { None, Manual, Profile, Header };
/// "none", "manual", "profile", "header" (the remote API's names).
FV_CORE_EXPORT const char* worldSourceName(WorldSource source);

/// How a frame's world coordinates are chosen.
struct WorldSettings {
    std::optional<LinearWorld> manual;    ///< set by hand: wins over everything
    std::optional<LinearWorld> profile;   ///< from an instrument profile
    bool useHeader = true;                ///< false: ignore the headers' WCS (a profile may say so)
    char headerAlt = ' ';                 ///< which header description: ' ' or 'A'..'Z'
    friend bool operator==(const WorldSettings&, const WorldSettings&) = default;
};

/// What resolveWorld looks at for one layer of a frame.
struct WorldLayer {
    std::string name;
    const Metadata* header = nullptr;   ///< null: no header
    Affine2D toFrame;                   ///< layer pixels -> frame coordinates
    PixelRect pixels;                   ///< the pixels shown (checked for agreement)
};

/// One world axis as it is shown.
struct WorldAxisInfo {
    std::string name;   ///< "x", "RA", "FOCX", ...
    std::string unit;   ///< "mm", "deg", ""
};

/// A frame's world coordinates, or none.
class FV_CORE_EXPORT FrameWorld {
public:
    FrameWorld() = default;   ///< none
    static FrameWorld fromLinear(const LinearWorld& world, WorldSource source);
    /// A layer's header WCS, seen through that layer's placement.
    static FrameWorld fromHeader(std::shared_ptr<const Wcs> wcs, const Affine2D& layerToFrame, std::string description);

    WorldSource source() const { return source_; }
    bool empty() const { return source_ == WorldSource::None; }
    /// e.g. "set by hand", "instrument profile", "header WCS 'A' of CCD07".
    const std::string& description() const { return description_; }
    /// Why the sources before this one gave nothing (a bad header WCS, layers
    /// whose WCS disagree, ...).
    const std::vector<std::string>& notes() const { return notes_; }
    void addNote(std::string note) { notes_.push_back(std::move(note)); }

    std::vector<WorldAxisInfo> axes() const;
    /// The header WCS behind it, if any.
    const Wcs* wcs() const { return wcs_.get(); }
    bool celestial() const { return wcs_ && wcs_->celestial(); }

    /// World coordinates of a frame point, on cube plane `plane` (the third
    /// pixel axis of a header WCS). nullopt if none (empty, or outside a
    /// projection).
    std::optional<std::vector<double>> toWorld(double frameX, double frameY, std::size_t plane = 0) const;
    /// The frame point of world coordinates: two values for a linear world,
    /// axes().size() for a header WCS. nullopt if none.
    std::optional<std::pair<double, double>> toFrame(std::span<const double> world) const;

    /// Frame point -> the first two world axes, when that is affine.
    std::optional<Affine2D> linearMap() const;
    /// linearMap() exists and has no rotation or shear: each world axis runs
    /// along one frame axis, so the canvas axes can be labelled with it.
    bool axisAligned() const;

private:
    WorldSource source_ = WorldSource::None;
    std::string description_;
    std::vector<std::string> notes_;
    LinearWorld linear_;
    std::shared_ptr<const Wcs> wcs_;
    Affine2D frameToLayer_;   ///< header: frame -> the WCS layer's pixels
};

/// An angle in degrees as sexagesimal text: hours "hh:mm:ss.ss" (the
/// angle wrapped to 0-360 and divided by 15) or signed degrees
/// "+dd:mm:ss.s"; `decimals` digits of seconds, rounding carried up.
FV_CORE_EXPORT std::string formatSexagesimal(double degrees, bool hours, int decimals);

/// World coordinates for the cursor readout, one "name value" per axis:
/// RA in hours and Dec in degrees as sexagesimal, other celestial axes
/// (GLON, ELAT, ...) in decimal degrees, the rest with 7 significant digits
/// and their unit, e.g. "RA 10:00:01.23  Dec +02:00:03.4" or
/// "FOCX 0.135 mm  FOCY 0.045 mm".
FV_CORE_EXPORT std::string formatWorld(const std::vector<WorldAxisInfo>& axes, std::span<const double> world);

/// One layer's outline in world coordinates: where it lands, for previews.
struct WorldOutline {
    std::string name;
    /// A closed polygon (the last point joins the first) in the first two
    /// world axes. Empty if fewer than three of its points could be mapped.
    std::vector<std::pair<double, double>> points;
};

/// Each layer's shown pixels, edges included (half a pixel beyond the
/// outer pixel centres), traced through its placement and `world` with
/// `perEdge` points per side, so a projection's curves show. With an empty
/// `world`, in frame coordinates.
FV_CORE_EXPORT std::vector<WorldOutline> worldOutlines(const FrameWorld& world, std::span<const WorldLayer> layers,
                                                       int perEdge = 8);

/// The frame's world coordinates from `settings` and its layers: set by
/// hand, else the profile, else the layers' header WCS (description
/// settings.headerAlt) when every layer with pixels has one and they agree
/// within half a frame pixel at the corners and centre of each layer's
/// shown pixels, else none. Sources passed over leave a note.
FV_CORE_EXPORT FrameWorld resolveWorld(std::span<const WorldLayer> layers, const WorldSettings& settings);

} // namespace fv
