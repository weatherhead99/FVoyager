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

/// The inverse of applyStretch: the t that the stretch maps to s. Unlike
/// applyStretch it doesn't clamp: it extends the stretch past [0, 1] so a
/// window/level drag can widen the levels (docs/DESIGN.md §5, "Right-drag
/// contrast/bias and window/level"). Linear, log and asinh use the same
/// formula outside [0, 1]; sqrt gives −s² below 0. Increasing in s; for
/// log it tends to −1/1000 as s falls.
FV_CORE_EXPORT double inverseStretch(Stretch stretch, double s);

/// ds9's colour-map contrast and bias, applied after the stretch: a
/// stretched value s picks the colour at (s − bias) · contrast + 0.5,
/// clipped to [0, 1]. Contrast 1 and bias 0.5 leave the colours as they
/// are; a contrast of zero or less, or not finite, is treated as 1.
inline constexpr double kDefaultColorContrast = 1.0;
inline constexpr double kDefaultColorBias = 0.5;
FV_CORE_EXPORT double applyContrastBias(double s, double contrast, double bias);

/// Data values mapped to the bottom and top of the colour map.
struct Levels {
    double low = 0.0;
    double high = 1.0;
    friend bool operator==(const Levels&, const Levels&) = default;
};

/// Window/level from a contrast/bias drag: the levels at which, with
/// `stretch`, the colour map's ends fall on the same values as they would
/// with `contrast` and `bias` applied on top of `start`. Exact for a linear
/// stretch; for the others the ends match and the colours between are
/// spread a little differently. Contrast 1 and bias 0.5 give `start` back,
/// as does a contrast of zero or less, flat levels (high ≤ low) or a
/// result that isn't finite.
FV_CORE_EXPORT Levels contrastBiasLevels(Levels start, Stretch stretch, double contrast, double bias);

/// A colour map's contrast and bias as one value (saved per file, carried
/// by Keep View with the stretch and colour map).
struct ContrastBias {
    double contrast = kDefaultColorContrast;
    double bias = kDefaultColorBias;
    friend bool operator==(const ContrastBias&, const ContrastBias&) = default;
};

/// How auto levels are worked out from a plane's pixels.
enum class AutoLevelMode {
    MinMax,       ///< the data range
    Percentile,   ///< the low/high percentiles of the pixels
    ZScale,       ///< IRAF/ds9 zscale: a line fitted to the sorted pixels, with rejection
    SigmaClip,    ///< median ± k·σ, σ from iterated 3σ clipping
};

/// Names for the remote API and settings: "minmax", "percentile",
/// "zscale", "sigma".
FV_CORE_EXPORT std::string_view autoLevelModeName(AutoLevelMode mode);
FV_CORE_EXPORT const std::vector<AutoLevelMode>& allAutoLevelModes();
FV_CORE_EXPORT std::optional<AutoLevelMode> autoLevelModeFromName(std::string_view name);

/// An auto-levels method and its parameters (only the mode's own are used).
struct AutoLevels {
    AutoLevelMode mode = AutoLevelMode::Percentile;
    double lowPercent = 0.5;     ///< Percentile
    double highPercent = 99.5;   ///< Percentile
    double contrast = 0.25;      ///< ZScale, as in ds9; larger narrows the levels
    double sigma = 3.0;          ///< SigmaClip: levels at median ± sigma·σ
    friend bool operator==(const AutoLevels&, const AutoLevels&) = default;
};

struct PlaneStats {
    double min = 0.0;
    double max = 0.0;
    std::size_t validCount = 0;   ///< Pixels that are not NaN/Inf/blank
    std::size_t pixelCount = 0;
};

FV_CORE_EXPORT PlaneStats planeStats(const PlaneView& view);
/// Combined over several planes (e.g. the layers of a mosaic).
FV_CORE_EXPORT PlaneStats planeStats(const std::vector<PlaneView>& views);

/// Levels for display. Percentile and σ-clipped levels sample at most ~1M
/// pixels on a grid, ZScale ~1000 (as IRAF and ds9), so they stay fast on
/// large detectors; Min/Max uses every pixel. ZScale and σ-clipped levels
/// stay within the sampled data range. Always returns low < high.
FV_CORE_EXPORT Levels autoLevels(const PlaneView& view, const AutoLevels& method);
/// Levels for several planes together; the sample budget is shared in
/// proportion to their sizes.
FV_CORE_EXPORT Levels autoLevels(const std::vector<PlaneView>& views, const AutoLevels& method);
/// Shorthands for a mode with the given percentiles and default parameters.
FV_CORE_EXPORT Levels autoLevels(const PlaneView& view, AutoLevelMode mode,
                                 double lowPercent = 0.5, double highPercent = 99.5);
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
                                                            std::size_t maxSamples = 1000000);

} // namespace fv
