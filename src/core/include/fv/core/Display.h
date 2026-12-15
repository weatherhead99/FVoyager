#pragma once
// Display maths: stretches, levels, statistics and histograms on a PlaneView.

#include "fv/core/ImagePlane.h"
#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace fv {

enum class Stretch { Linear, Sqrt, Log, Asinh };

FV_CORE_EXPORT std::string_view stretchName(Stretch stretch);
FV_CORE_EXPORT const std::vector<Stretch>& allStretches();
FV_CORE_EXPORT std::optional<Stretch> stretchFromName(std::string_view name);

/// Maps t in [0, 1] (clamped) to [0, 1]; monotonic, f(0) = 0, f(1) = 1.
FV_CORE_EXPORT double applyStretch(Stretch stretch, double t);

/// Data values mapped to the bottom and top of the colour map.
struct Levels {
    double low = 0.0;
    double high = 1.0;
    friend bool operator==(const Levels&, const Levels&) = default;
};

enum class AutoLevelMode { MinMax, Percentile };

struct PlaneStats {
    double min = 0.0;
    double max = 0.0;
    std::size_t validCount = 0;   ///< Pixels that are not NaN/Inf/blank
    std::size_t pixelCount = 0;
};

FV_CORE_EXPORT PlaneStats planeStats(const PlaneView& view);
/// Combined over several planes (e.g. the layers of a mosaic).
FV_CORE_EXPORT PlaneStats planeStats(const std::vector<PlaneView>& views);

/// Levels for display. Percentile mode samples at most ~1M pixels, so it
/// stays fast on large detectors. Always returns low < high.
FV_CORE_EXPORT Levels autoLevels(const PlaneView& view, AutoLevelMode mode,
                                 double lowPercent = 0.5, double highPercent = 99.5);
/// Levels for several planes together; the sample budget is shared in
/// proportion to their sizes.
FV_CORE_EXPORT Levels autoLevels(const std::vector<PlaneView>& views, AutoLevelMode mode,
                                 double lowPercent = 0.5, double highPercent = 99.5);

struct Histogram {
    double low = 0.0;
    double high = 0.0;
    std::vector<std::uint64_t> counts;

    double binWidth() const { return counts.empty() ? 0.0 : (high - low) / static_cast<double>(counts.size()); }
    double binCenter(std::size_t i) const { return low + (static_cast<double>(i) + 0.5) * binWidth(); }
};

/// Histogram of valid pixels in [low, high] (values outside are ignored;
/// `high` falls in the last bin).
FV_CORE_EXPORT Histogram computeHistogram(const PlaneView& view, double low, double high, std::size_t bins);
/// Sum of the histograms of several planes.
FV_CORE_EXPORT Histogram computeHistogram(const std::vector<PlaneView>& views, double low, double high,
                                          std::size_t bins);

/// Distribution of pixels over the colour map: the histogram of
/// t = stretch((v - low) / (high - low)) for pixels inside the levels, with
/// pixels outside them counted separately (they would otherwise pile up in
/// the end bins). Bin 0 is t = 0.
struct StretchedHistogram {
    std::vector<std::uint64_t> counts;
    std::uint64_t below = 0;    ///< valid samples < low
    std::uint64_t above = 0;    ///< valid samples > high
    std::uint64_t total = 0;    ///< all valid samples (inside + below + above)

    double belowFraction() const { return total ? static_cast<double>(below) / static_cast<double>(total) : 0.0; }
    double aboveFraction() const { return total ? static_cast<double>(above) / static_cast<double>(total) : 0.0; }

    /// Adds another histogram with the same bin count (e.g. another layer,
    /// possibly with its own levels). An empty histogram takes the other's bins.
    void add(const StretchedHistogram& other) {
        if (counts.empty()) counts.assign(other.counts.size(), 0);
        for (std::size_t i = 0; i < counts.size() && i < other.counts.size(); ++i) counts[i] += other.counts[i];
        below += other.below;
        above += other.above;
        total += other.total;
    }
};

/// Samples at most ~maxSamples pixels on a regular grid, like autoLevels,
/// so it is cheap enough to recompute while the levels are dragged;
/// maxSamples = 0 uses every pixel.
FV_CORE_EXPORT StretchedHistogram computeStretchedHistogram(const PlaneView& view, Levels levels, Stretch stretch,
                                                            std::size_t bins,
                                                            std::size_t maxSamples = 1'000'000);

} // namespace fv
