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
// ZScale, as IRAF's and ds9's (and astropy's ZScaleInterval).
constexpr std::size_t kZScaleSamples = 1000;
constexpr double kZScaleMaxReject = 0.5;   // stop when fewer than this fraction is left
constexpr std::size_t kZScaleMinPixels = 5;
constexpr double kZScaleRejectSigma = 2.5;
constexpr int kZScaleMaxIterations = 5;
// σ-clipping.
constexpr double kClipSigma = 3.0;
constexpr int kClipMaxIterations = 10;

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

/// Valid pixels of the planes on a grid, at most ~budget together, shared
/// in proportion to the planes' sizes.
std::vector<double> sample(const std::vector<PlaneView>& views, std::size_t totalPixels, std::size_t budget) {
    std::vector<double> samples;
    samples.reserve(std::min(totalPixels, budget) + 4096);
    for (const PlaneView& v : views) {
        const double share = static_cast<double>(v.pixelCount()) / static_cast<double>(totalPixels);
        const auto own = std::max<std::size_t>(1, static_cast<std::size_t>(share * static_cast<double>(budget)));
        forEachValid(v, sampleStep(v, own), [&](double x) { samples.push_back(x); });
    }
    return samples;
}

/// IRAF's zscale on unsorted samples.
Levels zscale(std::vector<double> samples, double contrast) {
    std::sort(samples.begin(), samples.end());
    const std::size_t n = samples.size();
    const double zmin = samples.front();
    const double zmax = samples.back();
    const std::size_t center = (n - 1) / 2;
    const double median = n % 2 ? samples[center] : 0.5 * (samples[center] + samples[center + 1]);

    const std::size_t minPixels =
        std::max(kZScaleMinPixels, static_cast<std::size_t>(static_cast<double>(n) * kZScaleMaxReject));
    const std::size_t grow = std::max<std::size_t>(1, n / 100);
    std::vector<char> bad(n, 0);
    std::size_t good = n;
    std::size_t lastGood = n + 1;
    double slope = 0.0;
    bool fitted = false;
    for (int iteration = 0; iteration < kZScaleMaxIterations; ++iteration) {
        if (good >= lastGood || good < minPixels) break;
        // Least-squares line through the good samples: value against rank.
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (bad[i]) continue;
            const double x = static_cast<double>(i);
            sx += x;
            sy += samples[i];
            sxx += x * x;
            sxy += x * samples[i];
        }
        const double g = static_cast<double>(good);
        const double denominator = g * sxx - sx * sx;
        if (denominator == 0.0) break;
        slope = (g * sxy - sx * sy) / denominator;
        const double intercept = (sy - slope * sx) / g;
        fitted = true;
        // Reject samples more than 2.5σ of the residuals off the line,
        // and their neighbours.
        double sum = 0, sum2 = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (bad[i]) continue;
            const double r = samples[i] - (intercept + slope * static_cast<double>(i));
            sum += r;
            sum2 += r * r;
        }
        const double mean = sum / g;
        const double threshold = kZScaleRejectSigma * std::sqrt(std::max(0.0, sum2 / g - mean * mean));
        std::vector<char> reject(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            const double r = samples[i] - (intercept + slope * static_cast<double>(i));
            if (bad[i] || r < -threshold || r > threshold) reject[i] = 1;
        }
        const std::size_t before = (grow - 1) / 2, after = grow / 2;
        for (std::size_t i = 0; i < n; ++i) {
            if (!reject[i]) continue;
            const std::size_t first = i >= before ? i - before : 0;
            const std::size_t last = std::min(n - 1, i + after);
            for (std::size_t j = first; j <= last; ++j) bad[j] = 1;
        }
        lastGood = good;
        good = static_cast<std::size_t>(std::count(bad.begin(), bad.end(), 0));
    }
    if (!fitted || good < minPixels) return {zmin, zmax};
    if (contrast > 0.0) slope /= contrast;
    return {std::max(zmin, median - static_cast<double>(center) * slope),
            std::min(zmax, median + static_cast<double>(n - center - 1) * slope)};
}

/// Median ± k·σ with σ from iterated 3σ clipping about the median.
Levels sigmaClipped(std::vector<double> samples, double k) {
    const auto [lowest, highest] = std::minmax_element(samples.begin(), samples.end());
    const double zmin = *lowest, zmax = *highest;
    auto kept = samples.end();
    double median = 0.0, sigma = 0.0;
    for (int iteration = 0; iteration < kClipMaxIterations; ++iteration) {
        const auto count = static_cast<std::size_t>(kept - samples.begin());
        const auto middle = samples.begin() + static_cast<std::ptrdiff_t>(count / 2);
        std::nth_element(samples.begin(), middle, kept);
        median = *middle;
        double sum = 0, sum2 = 0;
        for (auto it = samples.begin(); it != kept; ++it) {
            sum += *it;
            sum2 += *it * *it;
        }
        const double n = static_cast<double>(count);
        const double mean = sum / n;
        sigma = std::sqrt(std::max(0.0, sum2 / n - mean * mean));
        const double limit = kClipSigma * sigma;
        const auto next = std::partition(samples.begin(), kept,
                                         [&](double x) { return std::abs(x - median) <= limit; });
        if (next == kept || next == samples.begin()) break;
        kept = next;
    }
    return {std::max(zmin, median - k * sigma), std::min(zmax, median + k * sigma)};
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

double inverseStretch(Stretch stretch, double s) {
    switch (stretch) {
    case Stretch::Linear: return s;
    case Stretch::Sqrt: return s >= 0.0 ? s * s : -s * s;
    case Stretch::Log: return (std::pow(10.0, s * std::log10(kLogExponent + 1.0)) - 1.0) / kLogExponent;
    case Stretch::Asinh: return std::sinh(s * std::asinh(kAsinhSoftening)) / kAsinhSoftening;
    }
    return s;
}

double applyContrastBias(double s, double contrast, double bias) {
    if (!(contrast > 0.0) || !std::isfinite(contrast)) contrast = kDefaultColorContrast;
    if (!std::isfinite(bias)) bias = kDefaultColorBias;
    return std::clamp((s - bias) * contrast + 0.5, 0.0, 1.0);
}

Levels contrastBiasLevels(Levels start, Stretch stretch, double contrast, double bias) {
    const double span = start.high - start.low;
    if (!(span > 0.0) || !(contrast > 0.0) || !std::isfinite(contrast) || !std::isfinite(bias)) return start;
    if (contrast == kDefaultColorContrast && bias == kDefaultColorBias) return start;
    // The stretched values that land on the colour map's ends, back through
    // the stretch to fractions of the start levels.
    const double half = 0.5 / contrast;
    const double t0 = inverseStretch(stretch, bias - half);
    const double t1 = inverseStretch(stretch, bias + half);
    const Levels out{start.low + t0 * span, start.low + t1 * span};
    if (!std::isfinite(out.low) || !std::isfinite(out.high) || !(out.low < out.high)) return start;
    return out;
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

std::string_view autoLevelModeName(AutoLevelMode mode) {
    switch (mode) {
    case AutoLevelMode::MinMax: return "minmax";
    case AutoLevelMode::Percentile: return "percentile";
    case AutoLevelMode::ZScale: return "zscale";
    case AutoLevelMode::SigmaClip: return "sigma";
    }
    return "percentile";
}

const std::vector<AutoLevelMode>& allAutoLevelModes() {
    static const std::vector<AutoLevelMode> all{AutoLevelMode::MinMax, AutoLevelMode::Percentile,
                                                AutoLevelMode::ZScale, AutoLevelMode::SigmaClip};
    return all;
}

std::optional<AutoLevelMode> autoLevelModeFromName(std::string_view name) {
    for (AutoLevelMode m : allAutoLevelModes())
        if (autoLevelModeName(m) == name) return m;
    return std::nullopt;
}

Levels autoLevels(const PlaneView& view, AutoLevelMode mode, double lowPercent, double highPercent) {
    return autoLevels(std::vector<PlaneView>{view}, mode, lowPercent, highPercent);
}

Levels autoLevels(const std::vector<PlaneView>& views, AutoLevelMode mode, double lowPercent,
                  double highPercent) {
    AutoLevels method;
    method.mode = mode;
    method.lowPercent = lowPercent;
    method.highPercent = highPercent;
    return autoLevels(views, method);
}

Levels autoLevels(const PlaneView& view, const AutoLevels& method) {
    return autoLevels(std::vector<PlaneView>{view}, method);
}

Levels autoLevels(const std::vector<PlaneView>& views, const AutoLevels& method) {
    const AutoLevelMode mode = method.mode;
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

    // Sample each plane on a regular grid.
    std::vector<double> samples =
        sample(valid, totalPixels, mode == AutoLevelMode::ZScale ? kZScaleSamples : kMaxPercentileSamples);
    if (samples.empty()) return {};

    if (mode == AutoLevelMode::ZScale) return ensureIncreasing(zscale(std::move(samples), method.contrast));
    if (mode == AutoLevelMode::SigmaClip) return ensureIncreasing(sigmaClipped(std::move(samples), method.sigma));
    const double low = percentileOf(samples, method.lowPercent);
    const double high = percentileOf(samples, method.highPercent);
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
