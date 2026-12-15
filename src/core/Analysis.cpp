#include "fv/core/Analysis.h"

#include "fv/core/ImagePlane.h"
#include "fv/core/Roi.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fv {

std::vector<double> frameValues(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
    std::vector<double> values;
    for (const Layer& layer : frame.layers()) {
        if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
        const PixelRect p = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
        if (p.empty()) continue;
        const PlaneView view = planeView(*layer.document, plane);
        values.reserve(values.size() + static_cast<std::size_t>(p.width() * p.height()));
        for (long long y = p.y0; y <= p.y1; ++y)
            for (long long x = p.x0; x <= p.x1; ++x)
                if (const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                    v && std::isfinite(*v))
                    values.push_back(*v);
    }
    return values;
}

ValueHistogram valueHistogram(const std::vector<double>& values, double low, double high, std::size_t bins,
                              bool cumulative) {
    ValueHistogram h;
    h.total = values.size();
    h.cumulative = cumulative;
    if (bins == 0 || !(low < high) || !std::isfinite(low) || !std::isfinite(high)) return h;
    h.edges.resize(bins + 1);
    const double width = (high - low) / static_cast<double>(bins);
    for (std::size_t i = 0; i <= bins; ++i) h.edges[i] = low + width * static_cast<double>(i);
    h.edges.back() = high;
    std::vector<std::uint64_t> counts(bins, 0);
    for (double v : values) {
        if (v < low) {
            ++h.below;
        } else if (v > high) {
            ++h.above;
        } else {
            auto i = static_cast<std::size_t>((v - low) / width);
            counts[std::min(i, bins - 1)] += 1;
        }
    }
    h.counts.resize(bins);
    double running = cumulative ? static_cast<double>(h.below) : 0.0;
    for (std::size_t i = 0; i < bins; ++i) {
        if (cumulative) {
            running += static_cast<double>(counts[i]);
            h.counts[i] = running;
        } else {
            h.counts[i] = static_cast<double>(counts[i]);
        }
    }
    return h;
}

std::size_t autoBinCount(const std::vector<double>& values, double low, double high) {
    constexpr std::size_t kDefault = 64;
    std::vector<double> inside;
    inside.reserve(values.size());
    for (double v : values)
        if (v >= low && v <= high) inside.push_back(v);
    if (inside.size() < 2 || !(low < high)) return kDefault;
    const auto at = [&](double q) {
        const auto k = static_cast<std::size_t>(q * static_cast<double>(inside.size() - 1));
        std::nth_element(inside.begin(), inside.begin() + static_cast<std::ptrdiff_t>(k), inside.end());
        return inside[k];
    };
    const double q1 = at(0.25);
    const double q3 = at(0.75);
    const double iqr = q3 - q1;
    if (!(iqr > 0.0)) return kDefault;
    const double width = 2.0 * iqr / std::cbrt(static_cast<double>(inside.size()));
    const double bins = std::ceil((high - low) / width);
    return static_cast<std::size_t>(std::clamp(bins, 8.0, 4096.0));
}

namespace {

std::vector<double> valuesInside(const std::vector<double>& values, double low, double high) {
    std::vector<double> inside;
    inside.reserve(values.size());
    for (double v : values)
        if (v >= low && v <= high) inside.push_back(v);
    return inside;
}

/// Bins of `step` from `start` covering `span` (> 0), widened to whole
/// multiples of `step` beyond kMaxHistogramBins.
Binning steppedBins(double start, double span, double step) {
    Binning b;
    double count = std::max(1.0, std::ceil(span / step - 1e-9));
    if (count > static_cast<double>(kMaxHistogramBins)) {
        step *= std::ceil(count / static_cast<double>(kMaxHistogramBins));
        count = std::max(1.0, std::ceil(span / step - 1e-9));
        b.widened = true;
    }
    b.bins = static_cast<std::size_t>(count);
    b.low = start;
    b.high = start + step * count;
    return b;
}

} // namespace

Binning chooseBinning(const std::vector<double>& values, double low, double high, const BinChoice& choice) {
    constexpr std::size_t kDefault = 64;
    constexpr double kMaxRuleBins = 4096.0;
    Binning b{low, high, 0, false};
    if (!(low < high) || !std::isfinite(low) || !std::isfinite(high)) return b;
    const auto fromWidth = [&](double width) -> std::size_t {
        if (!(width > 0.0)) return kDefault;
        return static_cast<std::size_t>(std::clamp(std::ceil((high - low) / width), 1.0, kMaxRuleBins));
    };
    switch (choice.rule) {
    case BinRule::FreedmanDiaconis: b.bins = autoBinCount(values, low, high); break;
    case BinRule::Scott: {
        const std::vector<double> inside = valuesInside(values, low, high);
        if (inside.size() < 2) {
            b.bins = kDefault;
            break;
        }
        double mean = 0.0;
        for (double v : inside) mean += v;
        mean /= static_cast<double>(inside.size());
        double var = 0.0;
        for (double v : inside) var += (v - mean) * (v - mean);
        const double sigma = std::sqrt(var / static_cast<double>(inside.size()));
        b.bins = fromWidth(3.49 * sigma / std::cbrt(static_cast<double>(inside.size())));
        break;
    }
    case BinRule::Sturges:
    case BinRule::SquareRoot: {
        std::size_t n = 0;
        for (double v : values) n += v >= low && v <= high ? 1 : 0;
        const double nd = static_cast<double>(std::max<std::size_t>(n, 1));
        const double bins = choice.rule == BinRule::Sturges ? std::ceil(std::log2(nd)) + 1.0 : std::ceil(std::sqrt(nd));
        b.bins = static_cast<std::size_t>(std::clamp(bins, 1.0, kMaxRuleBins));
        break;
    }
    case BinRule::Rice: {
        std::size_t n = 0;
        for (double v : values) n += v >= low && v <= high ? 1 : 0;
        const double bins = std::ceil(2.0 * std::cbrt(static_cast<double>(std::max<std::size_t>(n, 1))));
        b.bins = static_cast<std::size_t>(std::clamp(bins, 1.0, kMaxRuleBins));
        break;
    }
    case BinRule::Doane: {
        const std::vector<double> inside = valuesInside(values, low, high);
        const double n = static_cast<double>(inside.size());
        if (inside.size() < 3) {
            b.bins = kDefault;
            break;
        }
        double mean = 0.0;
        for (double v : inside) mean += v;
        mean /= n;
        double m2 = 0.0, m3 = 0.0;
        for (double v : inside) {
            const double d = v - mean;
            m2 += d * d;
            m3 += d * d * d;
        }
        m2 /= n;
        m3 /= n;
        const double g1 = m2 > 0.0 ? m3 / std::pow(m2, 1.5) : 0.0;   // sample skewness
        const double sigmaG1 = std::sqrt(6.0 * (n - 2.0) / ((n + 1.0) * (n + 3.0)));
        const double bins = std::ceil(1.0 + std::log2(n) + std::log2(1.0 + std::abs(g1) / sigmaG1));
        b.bins = static_cast<std::size_t>(std::clamp(bins, 1.0, kMaxRuleBins));
        break;
    }
    case BinRule::Integer: {
        // Integers nearest the ends, each in the middle of its bin.
        const double first = std::round(low), last = std::round(high);
        b = steppedBins(first - 0.5, last - first + 1.0, 1.0);
        break;
    }
    case BinRule::Count: b.bins = std::clamp<std::size_t>(choice.count, 1, kMaxHistogramBins); break;
    case BinRule::Width:
        if (!(choice.width > 0.0) || !std::isfinite(choice.width)) {
            b.bins = kDefault;
            break;
        }
        b = steppedBins(low, high - low, choice.width);
        break;
    }
    return b;
}

const char* binRuleName(BinRule rule) {
    switch (rule) {
    case BinRule::Scott: return "scott";
    case BinRule::Sturges: return "sturges";
    case BinRule::SquareRoot: return "sqrt";
    case BinRule::Rice: return "rice";
    case BinRule::Doane: return "doane";
    case BinRule::Integer: return "integer";
    case BinRule::Count: return "count";
    case BinRule::Width: return "width";
    default: return "fd";
    }
}

std::optional<BinRule> binRuleFromName(const std::string& name) {
    for (BinRule r : {BinRule::FreedmanDiaconis, BinRule::Scott, BinRule::Sturges, BinRule::SquareRoot,
                      BinRule::Rice, BinRule::Doane, BinRule::Integer, BinRule::Count, BinRule::Width})
        if (name == binRuleName(r)) return r;
    if (name == "auto" || name == "freedman-diaconis") return BinRule::FreedmanDiaconis;
    return std::nullopt;
}

LineProfile lineProfile(const Frame& frame, std::size_t plane, double x0, double y0, double x1, double y1,
                        double width, ProfileReduce reduce) {
    LineProfile out;
    // One plane view per layer, made on first use.
    std::vector<std::optional<PlaneView>> views(frame.layers().size());
    const auto sample = [&](double fx, double fy) -> std::optional<double> {
        const auto hit = frame.hitTest(fx, fy);
        if (!hit) return std::nullopt;
        const Layer& layer = frame.layers()[hit->layer];
        if (plane >= layer.document->planeCount()) return std::nullopt;
        auto& view = views[hit->layer];
        if (!view) view = planeView(*layer.document, plane);
        const auto v = sampleAt(*view, static_cast<std::size_t>(hit->pixelX), static_cast<std::size_t>(hit->pixelY));
        if (!v || !std::isfinite(*v)) return std::nullopt;
        return v;
    };

    const double dx = x1 - x0;
    const double dy = y1 - y0;
    const double length = std::hypot(dx, dy);
    const auto steps = static_cast<std::size_t>(std::llround(length));
    const std::size_t n = steps + 1;
    // Unit normal (any direction for a point).
    const double nx = length > 0.0 ? -dy / length : 0.0;
    const double ny = length > 0.0 ? dx / length : 1.0;
    auto across = static_cast<long long>(std::floor(std::max(width, 1.0)));
    if (across % 2 == 0) across -= 1;
    const long long half = across / 2;

    out.distance.resize(n);
    out.x.resize(n);
    out.y.resize(n);
    out.value.resize(n);
    out.count.resize(n);
    std::vector<double> buffer;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = steps == 0 ? 0.0 : static_cast<double>(i) / static_cast<double>(steps);
        const double px = x0 + t * dx;
        const double py = y0 + t * dy;
        buffer.clear();
        for (long long k = -half; k <= half; ++k)
            if (const auto v = sample(px + static_cast<double>(k) * nx, py + static_cast<double>(k) * ny))
                buffer.push_back(*v);
        double value = std::numeric_limits<double>::quiet_NaN();
        if (!buffer.empty()) {
            if (reduce == ProfileReduce::Median) {
                const std::size_t mid = buffer.size() / 2;
                std::nth_element(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(mid), buffer.end());
                value = buffer[mid];
                if (buffer.size() % 2 == 0)
                    value = 0.5 * (value + *std::max_element(buffer.begin(),
                                                             buffer.begin() + static_cast<std::ptrdiff_t>(mid)));
            } else {
                double sum = 0.0;
                for (double v : buffer) sum += v;
                value = sum / static_cast<double>(buffer.size());
            }
        }
        out.distance[i] = t * length;
        out.x[i] = px;
        out.y[i] = py;
        out.value[i] = value;
        out.count[i] = static_cast<std::uint32_t>(buffer.size());
    }
    return out;
}

} // namespace fv
