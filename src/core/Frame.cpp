#include "fv/core/Frame.h"

#include "fv/core/FrameServer.h"
#include "fv/core/TileSource.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <filesystem>
#include <limits>
#include <tuple>
#include <utility>

namespace fv {

// --- geometry (Geometry.h) -----------------------------------------------------

Bounds pixelEdges(const PixelRect& rect) {
    if (rect.empty()) return {};
    return {static_cast<double>(rect.x0) - 0.5, static_cast<double>(rect.x1) + 0.5,
            static_cast<double>(rect.y0) - 0.5, static_cast<double>(rect.y1) + 0.5, true};
}

PixelRect regionPixels(const Region& region, std::size_t width, std::size_t height) {
    // Pixel centres c with xMin <= c <= xMax (edges at half integers).
    PixelRect r{static_cast<long long>(std::ceil(region.xMin)), static_cast<long long>(std::floor(region.xMax)),
                static_cast<long long>(std::ceil(region.yMin)), static_cast<long long>(std::floor(region.yMax))};
    return r.intersected({0, static_cast<long long>(width) - 1, 0, static_cast<long long>(height) - 1});
}

Bounds mapBounds(const Affine2D& t, const Bounds& box) {
    Bounds out;
    if (!box.valid) return out;
    for (double x : {box.xMin, box.xMax}) {
        for (double y : {box.yMin, box.yMax}) {
            const auto [fx, fy] = t.apply(x, y);
            out.include(fx, fy);
        }
    }
    return out;
}

Region transformed(Region region, const Affine2D& t) {
    if (region.isAxisRectangle()) {
        const Bounds mapped = mapBounds(t, Bounds{region.xMin, region.xMax, region.yMin, region.yMax, true});
        region.xMin = mapped.xMin;
        region.xMax = mapped.xMax;
        region.yMin = mapped.yMin;
        region.yMax = mapped.yMax;
        return region;
    }
    // A direction `angle` degrees from +x through t's linear part: its new
    // angle, and how much a unit length along it grows.
    constexpr double degree = 3.14159265358979323846 / 180.0;
    const auto direction = [&t](double angle) {
        const double ux = std::cos(angle * degree), uy = std::sin(angle * degree);
        const double vx = t.a * ux + t.b * uy, vy = t.c * ux + t.d * uy;
        return std::pair{std::atan2(vy, vx) / degree, std::hypot(vx, vy)};
    };
    const auto mapPoint = [&t](double& x, double& y) { std::tie(x, y) = t.apply(x, y); };
    switch (region.shape) {
    case RegionShape::Rectangle: {   // rotated: centre, sides and angle
        double mx = (region.xMin + region.xMax) / 2.0, my = (region.yMin + region.yMax) / 2.0;
        mapPoint(mx, my);
        const auto [angle, alongX] = direction(region.angle);
        const double alongY = direction(region.angle + 90.0).second;
        const double w = region.width() * alongX, h = region.height() * alongY;
        region.xMin = mx - w / 2.0;
        region.xMax = mx + w / 2.0;
        region.yMin = my - h / 2.0;
        region.yMax = my + h / 2.0;
        region.cx = mx;
        region.cy = my;
        region.angle = angle;
        return region;
    }
    case RegionShape::Circle:
        mapPoint(region.cx, region.cy);
        region.rx = region.ry = region.rx * std::sqrt(std::abs(t.determinant()));
        break;
    case RegionShape::Ellipse: {   // exact for turns, flips and even scales; sheared, approximate
        mapPoint(region.cx, region.cy);
        const auto [angle, alongX] = direction(region.angle);
        region.ry *= direction(region.angle + 90.0).second;
        region.rx *= alongX;
        region.angle = angle;
        break;
    }
    case RegionShape::Polygon:
    case RegionShape::Line:
        for (auto& [x, y] : region.points) mapPoint(x, y);
        break;
    case RegionShape::Point: mapPoint(region.cx, region.cy); break;
    case RegionShape::Text:
        mapPoint(region.cx, region.cy);
        region.angle = direction(region.angle).first;
        break;
    case RegionShape::Vector: {
        const double c = std::cos(region.angle * degree), s = std::sin(region.angle * degree);
        double ex = region.cx + region.rx * c, ey = region.cy + region.rx * s;
        mapPoint(region.cx, region.cy);
        mapPoint(ex, ey);
        region.rx = std::hypot(ex - region.cx, ey - region.cy);
        region.angle = std::atan2(ey - region.cy, ex - region.cx) / degree;
        break;
    }
    }
    region.updateBounds();
    return region;
}

// --- SourceRef / Layer ---------------------------------------------------------------

std::string SourceRef::displayName() const {
    std::string name = std::filesystem::path(path).filename().string();
    if (hdu >= 0) name += "[" + std::to_string(hdu) + "]";
    return name;
}

RemotePixels::~RemotePixels() = default;

namespace {
/// The tiles of pixels still being read: none, ever.
class NoTiles final : public TileSource {
public:
    NoTiles(std::size_t w, std::size_t h) : sizes_(levelSizes(w, h)) {}
    std::size_t levelCount() const override { return sizes_.size(); }
    std::size_t width(std::size_t level) const override { return sizes_.at(level).first; }
    std::size_t height(std::size_t level) const override { return sizes_.at(level).second; }
    PlaneView readyTile(const TileIndex&, std::shared_ptr<const void>&) const override { return {}; }
    void request(std::vector<TileIndex>, std::function<void()>) const override {}

private:
    std::vector<std::pair<std::size_t, std::size_t>> sizes_;
};
} // namespace

PendingPixels::PendingPixels(std::size_t width, std::size_t height, std::size_t planes, Metadata metadata,
                             std::string displayName)
    : width_(width), height_(height), planes_(planes), metadata_(std::move(metadata)),
      displayName_(std::move(displayName)) {}

PixelRect PendingPixels::tiledPixels() const {
    return PixelRect{0, static_cast<long long>(width_) - 1, 0, static_cast<long long>(height_) - 1};
}

std::shared_ptr<const TileSource> PendingPixels::tiles(std::size_t) const {
    return std::make_shared<NoTiles>(width_, height_);
}

FrameServer::~FrameServer() = default;

std::optional<SpectralEstimate> FrameServer::spectral(const Frame&, std::size_t, const std::optional<Region>&,
                                                      const SpectralSpec&) {
    return std::nullopt;
}

std::shared_ptr<FrameServer> frameServer(const Frame& frame) {
    for (const Layer& layer : frame.layers())
        if (layer.remote)
            if (std::shared_ptr<FrameServer> server = layer.remote->server()) return server;
    return nullptr;
}

bool Layer::ignoresSection(std::string_view keyword) const {
    return std::find(ignoredSections.begin(), ignoredSections.end(), keyword) != ignoredSections.end();
}

const Metadata& Layer::metadata() const {
    static const Metadata none;
    return document ? document->metadata() : remote ? remote->metadata() : none;
}

PixelRect Layer::shownPixels() const {
    const PixelRect all{0, static_cast<long long>(width()) - 1, 0, static_cast<long long>(height()) - 1};
    return crop ? crop->intersected(all) : all;
}

Bounds Layer::frameBounds() const {
    return mapBounds(toFrame, pixelEdges(shownPixels()));
}

// --- orientation ---------------------------------------------------------------

Affine2D orientationStep(Orientation step) {
    switch (step) {
    case Orientation::FlipHorizontal: return {-1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    case Orientation::FlipVertical: return {1.0, 0.0, 0.0, -1.0, 0.0, 0.0};
    case Orientation::RotateLeft: return {0.0, -1.0, 1.0, 0.0, 0.0, 0.0};    // (x, y) -> (-y, x), y up
    case Orientation::RotateRight: return {0.0, 1.0, -1.0, 0.0, 0.0, 0.0};   // (x, y) -> (y, -x)
    }
    return {};
}

void orientLayer(Layer& layer, const Affine2D& linear) {
    const PixelRect whole{0, static_cast<long long>(layer.width()) - 1, 0, static_cast<long long>(layer.height()) - 1};
    const Bounds before = mapBounds(layer.toFrame, pixelEdges(whole));
    Affine2D turned = linear * layer.toFrame;
    const Bounds after = mapBounds(turned, pixelEdges(whole));
    if (before.valid && after.valid) {
        turned.tx += before.xMin - after.xMin;
        turned.ty += before.yMin - after.yMin;
    }
    layer.toFrame = turned;
}

bool isOrientation(const Affine2D& m) {
    const auto unit = [](double v) { return v == -1.0 || v == 0.0 || v == 1.0; };
    return unit(m.a) && unit(m.b) && unit(m.c) && unit(m.d) && m.axisAligned() && std::abs(m.determinant()) == 1.0 &&
           m.tx == 0.0 && m.ty == 0.0;
}

Affine2D scanMap(const Layer& layer) {
    const ScanOrder scan = layer.scan.value_or(ScanOrder{});
    Affine2D m;   // corner first, then the axes
    if (scan.fromRight) {
        m.a = -1.0;
        m.tx = static_cast<double>(layer.width()) - 1.0;
    }
    if (scan.fromTop) {
        m.d = -1.0;
        m.ty = static_cast<double>(layer.height()) - 1.0;
    }
    return scan.fastAlongY ? Affine2D{0.0, 1.0, 1.0, 0.0, 0.0, 0.0} * m : m;
}

Affine2D sameScanPlace(const Layer& from, const Layer& to) {
    return to.toFrame * scanMap(to).inverse() * scanMap(from) * from.toFrame.inverse();
}

std::string turnKey(const Layer& layer, std::size_t index) {
    return layer.name.empty() ? "#" + std::to_string(index) : layer.name;
}

// --- Frame -------------------------------------------------------------------------

std::vector<WorldLayer> worldLayers(const Frame& frame) {
    std::vector<WorldLayer> out;
    for (const Layer& layer : frame.layers()) {
        if (!layer.hasPixels()) continue;
        out.push_back({layer.name, &layer.metadata(), layer.toFrame, layer.shownPixels()});
    }
    return out;
}

Frame Frame::single(std::shared_ptr<ImageDocument> document) {
    Frame frame;
    Layer layer;
    if (document) {
        layer.name = document->provenance().hduName;
        layer.source = SourceRef{document->provenance().path, document->provenance().hdu};
    }
    layer.document = std::move(document);
    frame.layers_.push_back(std::move(layer));
    frame.layoutName_ = "single";
    return frame;
}

Bounds Frame::bounds() const {
    Bounds b;
    for (const Layer& layer : layers_)
        if (layer.visible && layer.hasPixels()) b.include(layer.frameBounds());
    return b;
}

std::optional<Frame::Hit> Frame::hitTest(double frameX, double frameY) const {
    for (std::size_t i = layers_.size(); i-- > 0;) {
        const Layer& layer = layers_[i];
        if (!layer.visible || !layer.hasPixels() || !layer.toFrame.invertible()) continue;
        const auto [x, y] = layer.toFrame.inverse().apply(frameX, frameY);
        const auto px = static_cast<long long>(std::floor(x + 0.5));
        const auto py = static_cast<long long>(std::floor(y + 0.5));
        if (!layer.shownPixels().contains(px, py)) continue;
        return Hit{i, x, y, px, py};
    }
    return std::nullopt;
}

std::size_t Frame::planeCount() const {
    if (layers_.empty()) return 0;
    std::size_t planes = std::numeric_limits<std::size_t>::max();
    for (const Layer& layer : layers_)
        planes = std::min(planes, layer.planeCount());
    return planes;
}

} // namespace fv
