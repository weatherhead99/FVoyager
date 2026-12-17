#include "fv/ui/ImageLayerItem.h"

#include <QCache>
#include <QPainter>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace fv::ui {

namespace {

/// Frame (data) -> canvas pixels for linear scales.
QTransform frameToScreen(const QwtScaleMap& xMap, const QwtScaleMap& yMap) {
    const double sx = (xMap.p2() - xMap.p1()) / (xMap.s2() - xMap.s1());
    const double sy = (yMap.p2() - yMap.p1()) / (yMap.s2() - yMap.s1());
    return QTransform(sx, 0.0, 0.0, sy, xMap.p1() - xMap.s1() * sx, yMap.p1() - yMap.s1() * sy);
}

/// A coloured tile in the shared cache.
struct TileKey {
    quint64 item;
    quint64 generation;
    std::size_t level, tx, ty;
    bool operator==(const TileKey&) const = default;
};

size_t qHash(const TileKey& k, size_t seed = 0) {
    return qHashMulti(seed, k.item, k.generation, k.level, k.tx, k.ty);
}

/// Coloured tiles of every layer item; cost in KiB.
QCache<TileKey, QImage>& tileCache() {
    static QCache<TileKey, QImage> cache(256 * 1024);
    return cache;
}

quint64 nextSerial = 1;
bool showTileOutlines = false;
bool usePyramidLevels = true;

} // namespace

ImageLayerItem::ImageLayerItem() : QwtPlotItem(QStringLiteral("image")), serial_(nextSerial++) {
    setItemAttribute(QwtPlotItem::AutoScale, true);
    setZ(0.0);
}

ImageLayerItem::~ImageLayerItem() {
    QCache<TileKey, QImage>& cache = tileCache();
    for (const TileKey& key : cache.keys())
        if (key.item == serial_) cache.remove(key);
}

void ImageLayerItem::setTileCacheBudget(std::size_t bytes) {
    tileCache().setMaxCost(static_cast<qsizetype>(std::max<std::size_t>(1, bytes / 1024)));
}

std::size_t ImageLayerItem::tileCacheBudget() {
    return static_cast<std::size_t>(tileCache().maxCost()) * 1024;
}

void ImageLayerItem::setShowTiles(bool show) {
    showTileOutlines = show;
}

bool ImageLayerItem::showTiles() {
    return showTileOutlines;
}

void ImageLayerItem::setUsePyramid(bool use) {
    usePyramidLevels = use;
}

bool ImageLayerItem::usePyramid() {
    return usePyramidLevels;
}

int ImageLayerItem::rtti() const {
    return QwtPlotItem::Rtti_PlotUserItem + 1;
}

void ImageLayerItem::setSource(std::shared_ptr<const fv::Pyramid> pyramid, QPoint origin,
                               const fv::DisplaySettings& settings) {
    pyramid_ = std::move(pyramid);
    origin_ = origin;
    settings_ = settings;
    ++generation_;   // this item's cached tiles are stale; they age out of the cache
    itemChanged();
}

bool ImageLayerItem::hasImage() const {
    return pyramid_ && pyramid_->base().valid();
}

void ImageLayerItem::setPlacement(const QTransform& toFrame, const QRectF& clip) {
    toFrame_ = toFrame;
    clip_ = clip;
    itemChanged();
}

QRectF ImageLayerItem::clipRect() const {
    if (!hasImage()) return {};
    const fv::PlaneView& base = pyramid_->base();
    const QRectF whole(origin_.x() - 0.5, origin_.y() - 0.5, static_cast<double>(base.width),
                       static_cast<double>(base.height));
    return clip_.isEmpty() ? whole : clip_.intersected(whole);
}

QRectF ImageLayerItem::boundingRect() const {
    if (!hasImage()) return QRectF(1.0, 1.0, -2.0, -2.0);   // Qwt's "invalid" rect
    return toFrame_.mapRect(clipRect());
}

std::size_t ImageLayerItem::levelFor(double screenPerPixel, std::size_t levelCount) {
    if (levelCount == 0 || !(screenPerPixel > 0.0) || screenPerPixel >= 1.0) return 0;
    // The coarsest level whose pixels are still at most one screen pixel.
    const double level = std::floor(std::log2(1.0 / screenPerPixel) + 1e-9);
    return std::min(static_cast<std::size_t>(level), levelCount - 1);
}

QImage ImageLayerItem::tileImage(std::size_t level, std::size_t tx, std::size_t ty) const {
    const TileKey key{serial_, generation_, level, tx, ty};
    QCache<TileKey, QImage>& cache = tileCache();
    if (const QImage* cached = cache.object(key)) return *cached;
    std::shared_ptr<const fv::PyramidTile> keep;
    const fv::PlaneView view = pyramid_->tileView(level, tx, ty, keep);
    auto* image = new QImage(static_cast<int>(view.width), static_cast<int>(view.height), QImage::Format_ARGB32);
    // Row y = data row y: the layer transform puts y = 0 at the bottom.
    fv::renderPlane(view, settings_, reinterpret_cast<std::uint32_t*>(image->bits()),
                    static_cast<std::size_t>(image->bytesPerLine() / 4), /*flipY=*/false);
    const QImage result = *image;
    cache.insert(key, image, std::max<qsizetype>(1, image->sizeInBytes() / 1024));
    return result;
}

void ImageLayerItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                          const QRectF& canvasRect) const {
    if (!hasImage() || xMap.s1() == xMap.s2() || yMap.s1() == yMap.s2()) return;

    const QTransform layerToScreen = toFrame_ * frameToScreen(xMap, yMap);   // toFrame first
    bool invertible = false;
    const QTransform screenToLayer = layerToScreen.inverted(&invertible);
    if (!invertible) return;

    const QRectF clip = clipRect();
    const QRectF visible = screenToLayer.mapRect(canvasRect).intersected(clip);
    if (visible.isEmpty()) return;

    const fv::Pyramid& p = *pyramid_;
    const std::size_t level =
        usePyramidLevels ? levelFor(std::sqrt(std::abs(layerToScreen.determinant())), p.levelCount()) : 0;
    const double f = static_cast<double>(fv::Pyramid::scale(level));
    const auto T = static_cast<std::ptrdiff_t>(fv::Pyramid::kTileSize);

    // Level pixels on screen: level pixel i covers layer
    // [origin + i f - 0.5, origin + (i + 1) f - 0.5].
    auto range = [&](double low, double high, double origin, std::size_t size) {
        const auto n = static_cast<std::ptrdiff_t>(size);
        const auto a = std::clamp(static_cast<std::ptrdiff_t>(std::floor((low - origin + 0.5) / f)), std::ptrdiff_t{0}, n);
        const auto b = std::clamp(static_cast<std::ptrdiff_t>(std::ceil((high - origin + 0.5) / f)), std::ptrdiff_t{0}, n);
        return std::pair{a, b};
    };
    const double ox = origin_.x();
    const double oy = origin_.y();
    const auto [x0, x1] = range(visible.left(), visible.right(), ox, p.width(level));
    const auto [y0, y1] = range(visible.top(), visible.bottom(), oy, p.height(level));
    if (x1 <= x0 || y1 <= y0) return;

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->setWorldTransform(layerToScreen, /*combine=*/true);
    // Edge pixels of coarse levels reach past a clip edge (e.g. DATASEC).
    painter->setClipRect(clip, Qt::IntersectClip);
    struct Outline {
        QRectF rect;   // screen
        QString label;
    };
    std::vector<Outline> outlines;
    for (std::ptrdiff_t ty = y0 / T; ty <= (y1 - 1) / T; ++ty) {
        for (std::ptrdiff_t tx = x0 / T; tx <= (x1 - 1) / T; ++tx) {
            const QImage image = tileImage(level, static_cast<std::size_t>(tx), static_cast<std::size_t>(ty));
            const QRectF target(ox + static_cast<double>(tx * T) * f - 0.5, oy + static_cast<double>(ty * T) * f - 0.5,
                                image.width() * f, image.height() * f);
            painter->drawImage(target, image);
            if (showTileOutlines)
                outlines.push_back({layerToScreen.mapRect(target),
                                    QStringLiteral("L%1 (%2, %3)").arg(level).arg(tx).arg(ty)});
        }
    }
    painter->restore();

    if (!outlines.empty()) {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        for (const Outline& o : outlines) {
            painter->setPen(QPen(QColor(255, 200, 0), 0));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(o.rect);
            const QRectF text = o.rect.adjusted(4, 4, -4, -4);
            painter->setPen(Qt::black);
            painter->drawText(text.translated(1, 1), Qt::AlignLeft | Qt::AlignTop, o.label);
            painter->setPen(QColor(255, 200, 0));
            painter->drawText(text, Qt::AlignLeft | Qt::AlignTop, o.label);
        }
        painter->restore();
    }
}

} // namespace fv::ui
