#include "fv/core/Roi.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImagePlane.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv {

const std::vector<Rgba>& roiColors() {
    static const std::vector<Rgba> list{{255, 200, 0, 255},   {255, 80, 200, 255},  {150, 255, 80, 255},
                                        {180, 140, 255, 255}, {90, 150, 255, 255},  {255, 140, 0, 255}};
    return list;
}

RegionStyle roiStyle(const std::vector<Region>& others) {
    std::vector<Rgba> used;
    for (const Region& r : others)
        if (r.source == kRoiSource) used.push_back(r.style.color);
    RegionStyle style;
    style.color = leastUsedColor(roiColors(), used);
    return style;
}

Region snappedToPixels(Region region) {
    if (region.shape == RegionShape::Circle || region.shape == RegionShape::Ellipse) {
        // Centre and radii in half-pixel steps: a centre on a pixel or on a
        // pixel corner, so the pixels inside are symmetric about it.
        auto half = [](double v) { return std::round(2.0 * v) / 2.0; };
        region.cx = half(region.cx);
        region.cy = half(region.cy);
        region.rx = std::max(half(std::abs(region.rx)), 0.5);
        region.ry = region.shape == RegionShape::Circle ? region.rx : std::max(half(std::abs(region.ry)), 0.5);
        region.updateBounds();
        return region;
    }
    // Nearest pixel edge: k + 0.5 for integer k.
    auto edge = [](double v) { return std::round(v - 0.5) + 0.5; };
    // Less than a pixel after snapping: the pixel holding the centre.
    auto snap = [&](double a, double b, double& lo, double& hi) {
        lo = edge(std::min(a, b));
        hi = edge(std::max(a, b));
        if (hi < lo + 1.0) {
            const double centre = std::round(0.5 * (a + b));
            lo = centre - 0.5;
            hi = centre + 0.5;
        }
    };
    snap(region.xMin, region.xMax, region.xMin, region.xMax);
    snap(region.yMin, region.yMax, region.yMin, region.yMax);
    return region;
}

std::string nextRoiName(const std::vector<Region>& rois) {
    for (int i = 1;; ++i) {
        std::string name = "roi" + std::to_string(i);
        if (std::none_of(rois.begin(), rois.end(), [&](const Region& r) { return r.name == name; })) return name;
    }
}

PixelRect layerPixelsInside(const Layer& layer, const Region& rect) {
    if (!layer.hasPixels() || !layer.toFrame.invertible()) return {};
    const Bounds inLayer = mapBounds(layer.toFrame.inverse(), Bounds{rect.xMin, rect.xMax, rect.yMin, rect.yMax, true});
    // Centres i with lo <= i <= hi; a small tolerance absorbs rounding in the map.
    constexpr double eps = 1e-9;
    // (ROI edges are snapped to half integers, so no centre lies on an edge.)
    const PixelRect inside{static_cast<long long>(std::ceil(inLayer.xMin - eps)),
                           static_cast<long long>(std::floor(inLayer.xMax + eps)),
                           static_cast<long long>(std::ceil(inLayer.yMin - eps)),
                           static_cast<long long>(std::floor(inLayer.yMax + eps))};
    return inside.intersected(layer.shownPixels());
}

RoiStats roiStats(const Frame& frame, const Region& roi, std::size_t plane) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame)) return server->stats(frame, roi, plane);
    RoiStats stats;
    std::vector<double> values;
    for (const Layer& layer : frame.layers()) {
        if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
        const PixelRect p = layerPixelsInside(layer, roi);
        if (p.empty()) continue;
        const PlaneView view = planeView(*layer.document, plane);
        values.reserve(values.size() + static_cast<std::size_t>(p.width() * p.height()));
        forEachPixelInside(layer, roi, [&](long long x, long long y) {
            ++stats.pixels;
            if (const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                v && std::isfinite(*v))
                values.push_back(*v);
        });
    }
    stats.count = values.size();
    if (values.empty()) return stats;

    double sum = 0.0;
    double lo = values.front();
    double hi = values.front();
    for (double v : values) {
        sum += v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double n = static_cast<double>(values.size());
    const double mean = sum / n;
    double squares = 0.0, cubes = 0.0, fourths = 0.0;   // two-pass: stable for large offsets
    for (double v : values) {
        const double d = v - mean, d2 = d * d;
        squares += d2;
        cubes += d2 * d;
        fourths += d2 * d2;
    }

    const std::size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
    double median = values[mid];
    if (values.size() % 2 == 0) {
        const double below = *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid));
        median = 0.5 * (median + below);
    }

    // MAD: median of |v - median|, reusing the buffer (order no longer needed).
    for (double& v : values) v = std::abs(v - median);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
    double mad = values[mid];
    if (values.size() % 2 == 0) {
        const double below = *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid));
        mad = 0.5 * (mad + below);
    }

    stats.sum = sum;
    stats.mean = mean;
    stats.median = median;
    stats.stddev = std::sqrt(squares / n);
    stats.mad = mad;
    stats.madStd = mad * RoiStats::kMadToSigma;
    const double m2 = squares / n;
    if (m2 > 0.0) {
        stats.skewness = (cubes / n) / std::pow(m2, 1.5);
        stats.kurtosis = (fourths / n) / (m2 * m2) - 3.0;
    }
    stats.min = lo;
    stats.max = hi;
    return stats;
}

} // namespace fv
