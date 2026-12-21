#include "fv/core/Frame.h"

#include "fv/core/FrameServer.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>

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
    const Bounds mapped = mapBounds(t, Bounds{region.xMin, region.xMax, region.yMin, region.yMax, true});
    region.xMin = mapped.xMin;
    region.xMax = mapped.xMax;
    region.yMin = mapped.yMin;
    region.yMax = mapped.yMax;
    return region;
}

// --- SourceRef / Layer ---------------------------------------------------------------

std::string SourceRef::displayName() const {
    std::string name = std::filesystem::path(path).filename().string();
    if (hdu >= 0) name += "[" + std::to_string(hdu) + "]";
    return name;
}

RemotePixels::~RemotePixels() = default;

FrameServer::~FrameServer() = default;

std::shared_ptr<FrameServer> frameServer(const Frame& frame) {
    for (const Layer& layer : frame.layers())
        if (layer.remote)
            if (std::shared_ptr<FrameServer> server = layer.remote->server()) return server;
    return nullptr;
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
