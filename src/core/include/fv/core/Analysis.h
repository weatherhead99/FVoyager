#pragma once
// Measurements on what a frame shows, for analysis plugins and the remote
// API: pixel values of an area, value histograms, line profiles (cut
// lines). No GUI dependency. Values are those of the visible layers on one
// plane; NaN, Inf and BLANK pixels are skipped.

#include "fv/core/Frame.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fv {

/// Valid values of the visible layers' pixels on `plane`: all shown pixels,
/// or those whose centres lie inside the frame-coordinate rectangle `area`.
/// Layers without that plane are skipped.
FV_CORE_EXPORT std::vector<double> frameValues(const Frame& frame, std::size_t plane,
                                               const std::optional<Region>& area = std::nullopt);

/// The parts of the layers' planes inside a frame-coordinate rectangle, as
/// views (no copy), e.g. for levels from an ROI. `planes[i]` is layer i's
/// plane: its full-resolution pixels, or a pyramid level of them (a
/// remote layer's overview), whose power-of-two factor is worked out from
/// the sizes; the area is widened to whole cells of it. The result has one
/// view per layer, invalid where the layer is hidden, has no valid plane or
/// lies outside. `coarse`, if given, says whether any came from a level
/// coarser than full resolution.
FV_CORE_EXPORT std::vector<PlaneView> viewsInside(const Frame& frame, const std::vector<PlaneView>& planes,
                                                  const Region& rect, bool* coarse = nullptr);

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

/// How a histogram's bins are chosen.
enum class BinRule {
    FreedmanDiaconis,   ///< width 2·IQR/n^(1/3) (autoBinCount)
    Scott,              ///< width 3.49·σ/n^(1/3)
    Sturges,            ///< log2(n) + 1 bins
    SquareRoot,         ///< √n bins
    Rice,               ///< 2·n^(1/3) bins
    Doane,              ///< Sturges corrected for skewness (better for skewed data)
    Entropy,            ///< width e^h/n^(1/M) from the differential entropy h (Watts & Crow 2022)
    Integer,            ///< one bin per integer, centred on it (k - 0.5, k + 0.5)
    Count,              ///< a given number of bins
    Width,              ///< bins of a given width, starting at the low end
};

struct BinChoice {
    BinRule rule = BinRule::FreedmanDiaconis;
    std::size_t count = 64;   ///< for BinRule::Count
    double width = 1.0;       ///< for BinRule::Width
    /// For BinRule::Entropy: the histogram holds (1/M)·ln n of entropy.
    /// M < 2 over-bins (Poisson noise), M > 3 under-bins (Scott's rule is
    /// M = 3); M = 2 is the paper's choice. Values below 1 (or not finite)
    /// use kDefaultEntropyM.
    double entropyM = 2.0;
};

/// The M of BinChoice::entropyM when none is given.
inline constexpr double kDefaultEntropyM = 2.0;

/// Most bins any rule gives; more would be widened (Binning::widened).
inline constexpr std::size_t kMaxHistogramBins = 100000;

/// Bins for valueHistogram: the range may grow to whole bins (Integer and
/// Width move the edges; the others keep [low, high]).
struct Binning {
    double low = 0.0;
    double high = 0.0;
    std::size_t bins = 0;
    /// Integer or Width needed more than kMaxHistogramBins bins, so each
    /// bin covers several integers / widths (still whole multiples).
    bool widened = false;
};

/// Bins over [low, high] for `values` (only those inside count for the
/// statistical rules, which give 1–4096 bins; 64 when the data are too
/// few or constant to estimate a width).
FV_CORE_EXPORT Binning chooseBinning(const std::vector<double>& values, double low, double high,
                                     const BinChoice& choice);

/// Differential entropy in nats of the distribution `values` were drawn
/// from (NaN for fewer than 3 values or a constant input).
///
/// Values on a regular grid with many repeats (e.g. integer pixel data)
/// use the entropy of the discrete values plus ln(grid step), which is
/// exact for data spread evenly within each step. Otherwise it is the
/// Kozachenko–Leonenko k-nearest-neighbour estimate
///   h = ψ(n) − ψ(k) + ln 2 + mean ln ρᵢ
/// over the values with a non-zero distance ρᵢ to their k-th neighbour,
/// with k doubled from 1 (up to 32) until 90% of them have one (values
/// repeated more than 32 times are not counted in that 90%).
FV_CORE_EXPORT double differentialEntropy(std::vector<double> values);

/// Short names: "fd", "scott", "sturges", "sqrt", "rice", "doane", "entropy",
/// "integer", "count", "width".
FV_CORE_EXPORT const char* binRuleName(BinRule rule);
FV_CORE_EXPORT std::optional<BinRule> binRuleFromName(const std::string& name);

/// What frameHistogram computes: the range (the data's min/max where
/// unset) and the bins.
struct HistogramSpec {
    std::optional<double> low;
    std::optional<double> high;
    BinChoice bins;
    bool cumulative = false;
};

/// A histogram of a frame's values with the range it ended up covering.
struct FrameHistogram {
    double low = 0.0;          ///< after ordering, widening a constant range by ±0.5 and binning
    double high = 0.0;
    bool widened = false;      ///< Binning::widened
    ValueHistogram histogram;  ///< histogram.total == 0: no valid pixels
};

/// frameValues -> range -> chooseBinning -> valueHistogram. For remote
/// layers the server computes it (fv/core/FrameServer.h).
FV_CORE_EXPORT FrameHistogram frameHistogram(const Frame& frame, std::size_t plane,
                                             const std::optional<Region>& area, const HistogramSpec& spec);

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
