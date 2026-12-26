#pragma once
// Regions of interest: user rectangles, circles and ellipses (fv::Region
// with source "roi") that can be drawn and edited in the viewer or from
// Python, with statistics of the pixels inside. No GUI dependency.

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace fv {

/// Region::source of ROIs.
inline constexpr const char* kRoiSource = "roi";

/// The colours ROIs are given in turn, the first one amber. Without the
/// green of header sections, and the cyan of the whole image's histogram.
FV_CORE_EXPORT const std::vector<Rgba>& roiColors();

/// The first of `colors` among those used least in `used`.
template <class Color>
const Color& leastUsedColor(const std::vector<Color>& colors, const std::vector<Color>& used) {
    const auto uses = [&](const Color& c) { return std::count(used.begin(), used.end(), c); };
    return *std::min_element(colors.begin(), colors.end(),
                             [&](const Color& a, const Color& b) { return uses(a) < uses(b); });
}

/// The look of the next ROI beside `others` (regions that are not ROIs do
/// not count): the colour of roiColors() they use least.
FV_CORE_EXPORT RegionStyle roiStyle(const std::vector<Region>& others = {});

/// `region` with its edges ordered and rounded to pixel edges (half
/// integers), at least one pixel wide and high, so it covers whole pixels.
/// A circle or ellipse is left as it is, with its radii at least half a
/// pixel: its pixels are those whose centres are inside.
FV_CORE_EXPORT Region snappedToPixels(Region region);

/// "roi1", "roi2", …: the first such name not used in `rois`.
FV_CORE_EXPORT std::string nextRoiName(const std::vector<Region>& rois);

/// Pixels of `layer` whose centres lie in the frame-coordinate rectangle
/// (for another shape, its bounding box), clipped to the layer's shown
/// pixels; empty if none (or no pixels, local or remote). Exact for
/// axis-aligned placements, the bounding box otherwise.
FV_CORE_EXPORT PixelRect layerPixelsInside(const Layer& layer, const Region& rect);

/// Calls fn(x, y) for each shown pixel of `layer` (layer pixel indices,
/// row by row) whose centre is inside `roi`: the whole of
/// layerPixelsInside for an unrotated rectangle, the centres
/// Region::contains for a circle or ellipse.
template <class F>
void forEachPixelInside(const Layer& layer, const Region& roi, F&& fn) {
    const PixelRect p = layerPixelsInside(layer, roi);
    if (p.empty()) return;
    const bool all = roi.isAxisRectangle();
    for (long long y = p.y0; y <= p.y1; ++y)
        for (long long x = p.x0; x <= p.x1; ++x) {
            if (!all) {
                const auto [fx, fy] = layer.toFrame.apply(static_cast<double>(x), static_cast<double>(y));
                if (!roi.contains(fx, fy)) continue;
            }
            fn(x, y);
        }
}

/// Statistics of an ROI's pixels on one plane, over the visible layers.
struct RoiStats {
    static constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    std::size_t pixels = 0;   ///< pixel centres inside, valid or not
    std::size_t count = 0;    ///< valid pixels (not NaN, Inf or BLANK)
    double sum = kNaN;        ///< statistics of the valid pixels; NaN if none
    double mean = kNaN;
    double median = kNaN;     ///< mean of the two middle values for an even count
    double stddev = kNaN;     ///< population standard deviation (numpy's default)
    double mad = kNaN;        ///< median absolute deviation from the median (unscaled)
    double madStd = kNaN;     ///< mad × kMadToSigma: estimates σ for Gaussian noise
    double skewness = kNaN;   ///< population skewness, m3 / m2^1.5; NaN if all values are equal
    double kurtosis = kNaN;   ///< excess kurtosis, m4 / m2² − 3 (0 for a Gaussian); NaN if all are equal
    double min = kNaN;
    double max = kNaN;

    /// 1 / Φ⁻¹(3/4): the MAD of Gaussian noise times this is its σ.
    static constexpr double kMadToSigma = 1.482602218505602;
};

/// Pixels of layers without plane `plane` are skipped.
FV_CORE_EXPORT RoiStats roiStats(const Frame& frame, const Region& roi, std::size_t plane = 0);

} // namespace fv
