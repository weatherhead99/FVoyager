#pragma once
// Regions of interest: user rectangles (fv::Region with source "roi") that
// can be drawn and edited in the viewer or from Python, with statistics of
// the pixels inside. No GUI dependency.

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace fv {

/// Region::source of ROIs.
inline constexpr const char* kRoiSource = "roi";

/// Default look of an ROI (header sections are green).
FV_CORE_EXPORT RegionStyle roiStyle();

/// `region` with its edges ordered and rounded to pixel edges (half
/// integers), at least one pixel wide and high, so it covers whole pixels.
FV_CORE_EXPORT Region snappedToPixels(Region region);

/// "roi1", "roi2", …: the first such name not used in `rois`.
FV_CORE_EXPORT std::string nextRoiName(const std::vector<Region>& rois);

/// Pixels of `layer` whose centres lie in the frame-coordinate rectangle,
/// clipped to the layer's shown pixels; empty if none (or no pixels, local
/// or remote). Exact for axis-aligned placements, the bounding box otherwise.
FV_CORE_EXPORT PixelRect layerPixelsInside(const Layer& layer, const Region& rect);

/// Statistics of an ROI's pixels on one plane, over the visible layers.
struct RoiStats {
    static constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    std::size_t pixels = 0;   ///< pixel centres inside, valid or not
    std::size_t count = 0;    ///< valid pixels (not NaN, Inf or BLANK)
    double sum = kNaN;        ///< statistics of the valid pixels; NaN if none
    double mean = kNaN;
    double median = kNaN;     ///< mean of the two middle values for an even count
    double stddev = kNaN;     ///< population standard deviation (numpy's default)
    double mad = kNaN;        ///< median absolute deviation from the median (unscaled;
                              ///< × 1.4826 estimates σ for Gaussian noise)
    double min = kNaN;
    double max = kNaN;
};

/// Pixels of layers without plane `plane` are skipped.
FV_CORE_EXPORT RoiStats roiStats(const Frame& frame, const Region& roi, std::size_t plane = 0);

} // namespace fv
