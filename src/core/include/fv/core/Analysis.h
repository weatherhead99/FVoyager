#pragma once
// Measurements on what a frame shows, for analysis plugins and the remote
// API: pixel values of an area, value histograms, line profiles (cut
// lines). No GUI dependency. Values are those of the visible layers on one
// plane; NaN, Inf and BLANK pixels are skipped.

#include "fv/core/Frame.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace fv {

/// Valid values of the visible layers' pixels on `plane`: all shown pixels,
/// or those whose centres lie inside the frame-coordinate rectangle `area`.
/// Layers without that plane are skipped.
FV_CORE_EXPORT std::vector<double> frameValues(const Frame& frame, std::size_t plane,
                                               const std::optional<Region>& area = std::nullopt);

struct ValueHistogram {
    std::vector<double> edges;     ///< bins + 1 edges, increasing
    std::vector<double> counts;    ///< per bin (cumulative: running total)
    std::uint64_t below = 0;       ///< values < edges.front()
    std::uint64_t above = 0;       ///< values > edges.back()
    std::uint64_t total = 0;       ///< all values given
    bool cumulative = false;
};

/// Histogram of `values` over [low, high] with `bins` equal bins (the last
/// one includes `high`). Cumulative: each bin holds the count up to and
/// including it (values below `low` included). Empty for bins == 0 or
/// low >= high.
FV_CORE_EXPORT ValueHistogram valueHistogram(const std::vector<double>& values, double low, double high,
                                             std::size_t bins, bool cumulative = false);

/// Bin count by the Freedman–Diaconis rule (width 2·IQR/n^(1/3)) over
/// [low, high], clamped to [8, 4096]; for an empty or constant input 64.
FV_CORE_EXPORT std::size_t autoBinCount(const std::vector<double>& values, double low, double high);

enum class ProfileReduce { Mean, Median };

/// Values along a straight line in frame coordinates.
struct LineProfile {
    std::vector<double> distance;     ///< from the start, in frame units (pixels)
    std::vector<double> x;            ///< sample point on the line
    std::vector<double> y;
    std::vector<double> value;        ///< NaN where no valid pixel was found
    std::vector<std::uint32_t> count; ///< valid pixels reduced into each value
};

/// Samples the line (x0, y0)–(x1, y1) at unit steps (length + 1 points,
/// rounded; one point for a zero-length line). With width > 1, each sample
/// reduces `width` points (rounded down to an odd count, at least 1) spaced
/// one pixel apart perpendicular to the line, centred on it. Each point
/// takes the nearest pixel of the topmost visible layer showing it.
FV_CORE_EXPORT LineProfile lineProfile(const Frame& frame, std::size_t plane, double x0, double y0, double x1,
                                       double y1, double width = 1.0, ProfileReduce reduce = ProfileReduce::Mean);

} // namespace fv
