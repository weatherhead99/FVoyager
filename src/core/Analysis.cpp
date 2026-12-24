#include "fv/core/Analysis.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Roi.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace fv {

std::vector<PlaneView> viewsInside(const Frame& frame, const std::vector<PlaneView>& planes, const Region& rect,
                                   bool* coarse) {
    if (coarse) *coarse = false;
    std::vector<PlaneView> out(frame.layers().size());
    for (std::size_t i = 0; i < frame.layers().size() && i < planes.size(); ++i) {
        const Layer& layer = frame.layers()[i];
        const PlaneView& plane = planes[i];
        if (!layer.visible || !plane.valid()) continue;
        const PixelRect p = layerPixelsInside(layer, rect);
        if (p.empty()) continue;
        std::size_t factor = 1;   // full-resolution pixels per pixel of `plane`
        while (factor < (std::size_t{1} << 30) &&
               (layer.width() > plane.width * factor || layer.height() > plane.height * factor))
            factor *= 2;
        const auto x0 = static_cast<std::size_t>(p.x0) / factor;
        const auto y0 = static_cast<std::size_t>(p.y0) / factor;
        const auto x1 = static_cast<std::size_t>(p.x1) / factor;
        const auto y1 = static_cast<std::size_t>(p.y1) / factor;
        out[i] = cropView(plane, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
        if (coarse && factor > 1 && out[i].valid()) *coarse = true;
    }
    return out;
}

std::vector<double> frameValues(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
    std::vector<double> values;
    for (const Layer& layer : frame.layers()) {
        if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
        const PixelRect p = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
        if (p.empty()) continue;
        const PlaneView view = planeView(*layer.document, plane);
        values.reserve(values.size() + static_cast<std::size_t>(p.width() * p.height()));
        const auto add = [&](long long x, long long y) {
            if (const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                v && std::isfinite(*v))
                values.push_back(*v);
        };
        if (area) {
            forEachPixelInside(layer, *area, add);   // a circle's or ellipse's centres inside
        } else {
            for (long long y = p.y0; y <= p.y1; ++y)
                for (long long x = p.x0; x <= p.x1; ++x) add(x, y);
        }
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

/// Spacing of sorted values: whether every distinct value lies on a grid
/// origin + m·step, step being the smallest gap between distinct values.
struct Grid {
    double origin = 0.0;
    double step = 0.0;
    std::size_t distinct = 0;
    bool regular = false;
};

Grid gridOf(const std::vector<double>& sorted) {
    Grid g;
    if (sorted.empty()) return g;
    g.origin = sorted.front();
    g.distinct = 1;
    double step = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < sorted.size(); ++i)
        if (sorted[i] != sorted[i - 1]) {
            ++g.distinct;
            step = std::min(step, sorted[i] - sorted[i - 1]);
        }
    if (g.distinct < 2 || !std::isfinite(step) || !(step > 0.0)) return g;
    if ((sorted.back() - sorted.front()) / step > 1e9) return g;
    g.step = step;
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        if (sorted[i] == sorted[i - 1]) continue;
        const double m = (sorted[i] - g.origin) / step;
        if (std::abs(m - std::round(m)) > 1e-3) return g;
    }
    g.regular = true;
    return g;
}

/// ψ(k) for a positive integer k.
double digammaInt(std::size_t k) {
    constexpr double kEulerGamma = 0.57721566490153286;
    if (k < 64) {
        double s = -kEulerGamma;
        for (std::size_t j = 1; j < k; ++j) s += 1.0 / static_cast<double>(j);
        return s;
    }
    const double x = static_cast<double>(k);
    return std::log(x) - 1.0 / (2.0 * x) - 1.0 / (12.0 * x * x);
}

/// differentialEntropy for sorted values with their grid.
double entropyOfSorted(const std::vector<double>& s, const Grid& g) {
    const std::size_t n = s.size();
    if (n < 3 || g.distinct < 2) return std::numeric_limits<double>::quiet_NaN();
    if (g.regular && 2 * g.distinct <= n) {
        // Quantised data: entropy of the discrete values plus ln(step).
        double h = 0.0;
        std::size_t run = 1;
        for (std::size_t i = 1; i <= n; ++i) {
            if (i < n && s[i] == s[i - 1]) {
                ++run;
                continue;
            }
            const double p = static_cast<double>(run) / static_cast<double>(n);
            h -= p * std::log(p);
            run = 1;
        }
        return h + std::log(g.step);
    }
    // Kozachenko–Leonenko: distance to the k-th nearest neighbour, k doubled
    // until 90% of the values have a non-zero one (repeats give zero).
    // Values repeated more than kMaxK times (e.g. a block of masked zeros)
    // never do, so they are left out of that 90%.
    constexpr std::size_t kMaxK = 32;
    std::size_t eligible = n;
    for (std::size_t i = 0, run = 1; i < n; ++i, ++run)
        if (i + 1 == n || s[i + 1] != s[i]) {
            if (run > kMaxK) eligible -= run;
            run = 0;
        }
    for (std::size_t k = 1;; k *= 2) {
        const std::size_t kk = std::min(k, n - 1);
        double sumLog = 0.0;
        std::size_t used = 0;
        for (std::size_t i = 0; i < n; ++i) {
            std::ptrdiff_t l = static_cast<std::ptrdiff_t>(i) - 1;
            std::size_t r = i + 1;
            double d = 0.0;
            for (std::size_t t = 0; t < kk; ++t) {
                const double dl = l >= 0 ? s[i] - s[static_cast<std::size_t>(l)] : std::numeric_limits<double>::infinity();
                const double dr = r < n ? s[r] - s[i] : std::numeric_limits<double>::infinity();
                if (dl <= dr) {
                    d = dl;
                    --l;
                } else {
                    d = dr;
                    ++r;
                }
            }
            if (d > 0.0) {
                sumLog += std::log(d);
                ++used;
            }
        }
        if (10 * used >= 9 * eligible || kk >= kMaxK || kk == n - 1) {
            if (used == 0) return std::numeric_limits<double>::quiet_NaN();
            return digammaInt(n) - digammaInt(kk) + std::log(2.0) + sumLog / static_cast<double>(used);
        }
    }
}

} // namespace

double differentialEntropy(std::vector<double> values) {
    values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !std::isfinite(v); }),
                 values.end());
    std::sort(values.begin(), values.end());
    return entropyOfSorted(values, gridOf(values));
}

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
    case BinRule::Entropy: {
        // Watts & Crow, "The Shannon Entropy of a Histogram" (arXiv:2210.02848):
        // a histogram of n values should hold (1/M)·log n of entropy, so its
        // width is e^h / n^(1/M); M = 2 is the least that avoids Poisson
        // noise (M = 3 is Scott's rule).
        const double kM =
            std::isfinite(choice.entropyM) && choice.entropyM >= 1.0 ? choice.entropyM : kDefaultEntropyM;
        constexpr std::size_t kMaxSamples = 1'000'000;   // enough to estimate h; bounds the sort
        std::vector<double> inside = valuesInside(values, low, high);
        const double n = static_cast<double>(inside.size());
        if (inside.size() > kMaxSamples) {
            // A fixed-seed random sample without replacement (a stride could
            // alias with periodic image structure; repeats would fake ties).
            std::mt19937_64 gen(0x5eed);
            for (std::size_t j = 0; j < kMaxSamples; ++j)
                std::swap(inside[j], inside[j + gen() % (inside.size() - j)]);
            inside.resize(kMaxSamples);
        }
        std::sort(inside.begin(), inside.end());
        const Grid g = gridOf(inside);
        const double h = entropyOfSorted(inside, g);
        if (!std::isfinite(h)) {
            b.bins = kDefault;
            break;
        }
        const double width = std::exp(h) / std::pow(n, 1.0 / kM);
        if (!g.regular) {
            b.bins = fromWidth(width);
            break;
        }
        // Values on a grid: whole steps per bin, each grid value mid-bin, so
        // no bins fall between the values (as BinRule::Integer).
        const double q = g.step;
        const double first = g.origin - q * std::round((g.origin - low) / q);
        const double last = g.origin + q * std::round((high - g.origin) / q);
        const double span = last - first + q;
        double steps = std::max(1.0, std::round(width / q));
        if (span / (steps * q) > kMaxRuleBins) steps = std::ceil(span / q / kMaxRuleBins);
        b = steppedBins(first - 0.5 * q, span, steps * q);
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
    case BinRule::Entropy: return "entropy";
    case BinRule::Integer: return "integer";
    case BinRule::Count: return "count";
    case BinRule::Width: return "width";
    default: return "fd";
    }
}

std::optional<BinRule> binRuleFromName(const std::string& name) {
    for (BinRule r : {BinRule::FreedmanDiaconis, BinRule::Scott, BinRule::Sturges, BinRule::SquareRoot,
                      BinRule::Rice, BinRule::Doane, BinRule::Entropy, BinRule::Integer, BinRule::Count, BinRule::Width})
        if (name == binRuleName(r)) return r;
    if (name == "auto" || name == "freedman-diaconis") return BinRule::FreedmanDiaconis;
    return std::nullopt;
}

FrameHistogram frameHistogram(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                              const HistogramSpec& spec) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame))
        return server->histogram(frame, plane, area, spec);
    FrameHistogram out;
    const std::vector<double> values = frameValues(frame, plane, area);
    if (!values.empty()) {
        const auto [mn, mx] = std::minmax_element(values.begin(), values.end());
        out.low = *mn;
        out.high = *mx;
    }
    if (spec.low) out.low = *spec.low;
    if (spec.high) out.high = *spec.high;
    if (out.low > out.high) std::swap(out.low, out.high);
    if (out.low == out.high) {   // constant data: one bin around the value
        out.low -= 0.5;
        out.high += 0.5;
    }
    const Binning b = chooseBinning(values, out.low, out.high, spec.bins);
    out.low = b.low;   // integer and width bins may extend the range to whole bins
    out.high = b.high;
    out.widened = b.widened;
    out.histogram = valueHistogram(values, out.low, out.high, b.bins, spec.cumulative);
    return out;
}

LineProfile lineProfile(const Frame& frame, std::size_t plane, double x0, double y0, double x1, double y1,
                        double width, ProfileReduce reduce) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame))
        return server->profile(frame, plane, x0, y0, x1, y1, width, reduce);
    LineProfile out;
    // One plane view per layer, made on first use.
    std::vector<std::optional<PlaneView>> views(frame.layers().size());
    const auto sample = [&](double fx, double fy) -> std::optional<double> {
        const auto hit = frame.hitTest(fx, fy);
        if (!hit) return std::nullopt;
        const Layer& layer = frame.layers()[hit->layer];
        if (!layer.document || plane >= layer.document->planeCount()) return std::nullopt;   // remote: no pixels here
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
