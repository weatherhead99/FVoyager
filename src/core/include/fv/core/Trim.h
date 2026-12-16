#pragma once
// Trimming what a frame shows by regions: show only a region (e.g. DATASEC
// or DETSEC: no prescan or overscan), or trim one off at the image edge
// (e.g. BIASSEC). Works on the layers' crops, so the pixels stay in the
// data and every layer of a mosaic is trimmed by its own sections. No GUI
// dependency.

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <optional>
#include <string>
#include <vector>

namespace fv {

enum class TrimMode {
    ShowOnly,   ///< crop each layer to the region
    Remove,     ///< cut the region off the edge of what each layer shows
};

/// One step, applied to the regions with this name.
struct Trim {
    TrimMode mode = TrimMode::ShowOnly;
    std::string region;
    friend bool operator==(const Trim&, const Trim&) = default;
};

/// Pixels of layer `layer` covered by the regions named `name` (frame
/// coordinates, as drawn), as their bounding box within the layer's image;
/// empty if none. A region with `layer` >= 0 applies to that layer only;
/// others (ROIs) to every layer they overlap, clipped to `shown` (the
/// layer's crop; all of it if unset) so that an ROI over one layer of a
/// mosaic does not pick up another layer's hidden pixels underneath.
FV_CORE_EXPORT PixelRect layerRegionPixels(const Frame& frame, std::size_t layer, const std::vector<Region>& regions,
                                           const std::string& name,
                                           const std::optional<PixelRect>& shown = std::nullopt);

/// `shown` with `cut` removed: the rows or columns `cut` covers are cut off
/// at an edge of `shown` that it touches, choosing the edge that keeps the
/// most pixels. `shown` if they do not overlap; nullopt if `cut` touches no
/// edge (it is inside) or covers everything.
FV_CORE_EXPORT std::optional<PixelRect> trimOff(const PixelRect& shown, const PixelRect& cut);

struct TrimResult {
    /// One per layer: the crop to show (nullopt: the whole image).
    std::vector<std::optional<PixelRect>> crops;
    /// Steps that could not be applied to a layer, e.g. "BIASSEC of AMP3: not at an edge".
    std::vector<std::string> notes;
};

/// Applies `trims` in order, starting from `base` (one crop per layer, as
/// the frame was shown before trimming). Layers a step does not apply to
/// (no such region) keep their crop.
FV_CORE_EXPORT TrimResult applyTrims(const Frame& frame, const std::vector<std::optional<PixelRect>>& base,
                                     const std::vector<Region>& regions, const std::vector<Trim>& trims);

} // namespace fv
