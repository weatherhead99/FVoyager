#include "fv/core/Display.h"

#include "PlaneAccess.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fv {

namespace {

constexpr double kLogExponent = 1000.0;   // as in SAOImage DS9
constexpr double kAsinhSoftening = 10.0;
constexpr std::size_t kMaxPercentileSamples = 1'000'000;

/// Calls fn(double value) for every valid pixel, visiting every `step`-th
/// row and column.
template <typename Fn>
void forEachValid(const PlaneView& view, std::size_t step, Fn&& fn) {
    detail::visitPlane(view, [&](const auto* data) {
        for (std::size_t y = 0; y < view.height; y += step) {
            const auto* row = data + static_cast<std::ptrdiff_t>(y) * view.strideY;
            for (std::size_t x = 0; x < view.width; x += step) {
                const auto v = row[static_cast<std::ptrdiff_t>(x) * view.strideX];
                if (detail::isValidSample(v, view.blank)) fn(static_cast<double>(v));
            }
        }
    });
}

/// Grid step so that at most ~maxSamples pixels are visited.
std::size_t sampleStep(const PlaneView& view, std::size_t maxSamples) {
    if (maxSamples == 0) return 1;
    const double ratio = static_cast<double>(view.pixelCount()) / static_cast<double>(maxSamples);
    return ratio > 1.0 ? static_cast<std::size_t>(std::ceil(std::sqrt(ratio))) : 1;
}

double percentileOf(std::vector<double>& values, double percent) {
    const double pos = std::clamp(percent, 0.0, 100.0) / 100.0 * static_cast<double>(values.size() - 1);
    const auto index = static_cast<std::size_t>(pos);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(index), values.end());
    return values[index];
}

Levels ensureIncreasing(Levels levels) {
    if (!(levels.high > levels.low)) levels.high = levels.low + 1.0;
    return levels;
}

} // namespace

std::string_view stretchName(Stretch stretch) {
    switch (stretch) {
    case Stretch::Linear: return "linear";
    case Stretch::Sqrt: return "sqrt";
    case Stretch::Log: return "log";
    case Stretch::Asinh: return "asinh";
    }
    return "linear";
}

const std::vector<Stretch>& allStretches() {
    static const std::vector<Stretch> all{Stretch::Linear, Stretch::Sqrt, Stretch::Log, Stretch::Asinh};
    return all;
}

std::optional<Stretch> stretchFromName(std::string_view name) {
    for (Stretch s : allStretches())
        if (stretchName(s) == name) return s;
    return std::nullopt;
}

double applyStretch(Stretch stretch, double t) {
    t = std::clamp(t, 0.0, 1.0);
    switch (stretch) {
    case Stretch::Linear: return t;
    case Stretch::Sqrt: return std::sqrt(t);
    case Stretch::Log: return std::log10(kLogExponent * t + 1.0) / std::log10(kLogExponent + 1.0);
    case Stretch::Asinh: return std::asinh(kAsinhSoftening * t) / std::asinh(kAsinhSoftening);
    }
    return t;
}

PlaneStats planeStats(const std::vector<PlaneView>& views) {
    PlaneStats total;
    bool any = false;
    for (const PlaneView& view : views) {
        const PlaneStats s = planeStats(view);
        total.pixelCount += s.pixelCount;
        if (s.validCount == 0) continue;
        total.min = any ? std::min(total.min, s.min) : s.min;
        total.max = any ? std::max(total.max, s.max) : s.max;
        total.validCount += s.validCount;
        any = true;
    }
    return total;
}

PlaneStats planeStats(const PlaneView& view) {
    PlaneStats stats;
    if (!view.valid()) return stats;
    stats.pixelCount = view.pixelCount();
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    forEachValid(view, 1, [&](double v) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        ++stats.validCount;
    });
    if (stats.validCount > 0) {
        stats.min = lo;
        stats.max = hi;
    }
    return stats;
}

Levels autoLevels(const PlaneView& view, AutoLevelMode mode, double lowPercent, double highPercent) {
    return autoLevels(std::vector<PlaneView>{view}, mode, lowPercent, highPercent);
}

Levels autoLevels(const std::vector<PlaneView>& views, AutoLevelMode mode, double lowPercent,
                  double highPercent) {
    std::vector<PlaneView> valid;
    std::size_t totalPixels = 0;
    for (const PlaneView& v : views) {
        if (!v.valid()) continue;
        valid.push_back(v);
        totalPixels += v.pixelCount();
    }
    if (valid.empty()) return {};

    if (mode == AutoLevelMode::MinMax) {
        const PlaneStats stats = planeStats(valid);
        if (stats.validCount == 0) return {};
        return ensureIncreasing({stats.min, stats.max});
    }

    // Sample each plane on a regular grid; together at most ~kMaxPercentileSamples.
    std::vector<double> samples;
    samples.reserve(std::min(totalPixels, kMaxPercentileSamples) + 4096);
    for (const PlaneView& v : valid) {
        const double share = static_cast<double>(v.pixelCount()) / static_cast<double>(totalPixels);
        const auto budget = std::max<std::size_t>(1, static_cast<std::size_t>(share * kMaxPercentileSamples));
        forEachValid(v, sampleStep(v, budget), [&](double x) { samples.push_back(x); });
    }
    if (samples.empty()) return {};

    const double low = percentileOf(samples, lowPercent);
    const double high = percentileOf(samples, highPercent);
    return ensureIncreasing({low, high});
}

Histogram computeHistogram(const PlaneView& view, double low, double high, std::size_t bins) {
    Histogram hist;
    hist.low = low;
    hist.high = high;
    hist.counts.assign(bins, 0);
    if (!view.valid() || bins == 0 || !(high >= low)) return hist;

    const double scale = high > low ? static_cast<double>(bins) / (high - low) : 0.0;
    forEachValid(view, 1, [&](double v) {
        if (v < low || v > high) return;
        auto bin = static_cast<std::size_t>((v - low) * scale);
        if (bin >= bins) bin = bins - 1;
        ++hist.counts[bin];
    });
    return hist;
}

Histogram computeHistogram(const std::vector<PlaneView>& views, double low, double high, std::size_t bins) {
    Histogram total;
    total.low = low;
    total.high = high;
    total.counts.assign(bins, 0);
    for (const PlaneView& view : views) {
        const Histogram h = computeHistogram(view, low, high, bins);
        for (std::size_t i = 0; i < bins && i < h.counts.size(); ++i) total.counts[i] += h.counts[i];
    }
    return total;
}

StretchedHistogram computeStretchedHistogram(const PlaneView& view, Levels levels, Stretch stretch,
                                             std::size_t bins, std::size_t maxSamples) {
    StretchedHistogram hist;
    hist.counts.assign(bins, 0);
    if (!view.valid() || bins == 0 || !(levels.high > levels.low)) return hist;

    const double scale = 1.0 / (levels.high - levels.low);
    const double binsD = static_cast<double>(bins);
    forEachValid(view, sampleStep(view, maxSamples), [&](double v) {
        ++hist.total;
        if (v < levels.low) {
            ++hist.below;
        } else if (v > levels.high) {
            ++hist.above;
        } else {
            auto bin = static_cast<std::size_t>(applyStretch(stretch, (v - levels.low) * scale) * binsD);
            if (bin >= bins) bin = bins - 1;
            ++hist.counts[bin];
        }
    });
    return hist;
}

} // namespace fv
