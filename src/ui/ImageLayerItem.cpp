#include "fv/ui/ImageLayerItem.h"

#include <QCache>
#include <QCoreApplication>
#include <QMetaObject>
#include <QTimer>
#include <QPainter>
#include <qwt_plot.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>
#include <optional>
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
    *alive_ = false;
    if (source_) source_->request({}, {});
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

void ImageLayerItem::setSource(std::shared_ptr<const fv::TileSource> source, QPoint origin,
                               const fv::DisplaySettings& settings) {
    if (source_ != source) {
        if (source_) source_->request({}, {});   // drop what the old one still computes
        standIn_.reset();
    }
    source_ = std::move(source);
    origin_ = origin;
    settings_ = settings;
    ++generation_;   // this item's coloured tiles are stale; they age out of the cache
    itemChanged();
}

void ImageLayerItem::setStandIn(std::shared_ptr<const fv::TileSource> standIn) {
    const bool same = standIn && source_ && standIn->levelCount() == source_->levelCount() &&
                      standIn->width(0) == source_->width(0) && standIn->height(0) == source_->height(0);
    standIn_ = same ? std::move(standIn) : nullptr;
}

bool ImageLayerItem::hasImage() const {
    return source_ && source_->levelCount() > 0 && source_->width(0) > 0 && source_->height(0) > 0;
}

void ImageLayerItem::setPlacement(const QTransform& toFrame, const QRectF& clip) {
    toFrame_ = toFrame;
    clip_ = clip;
    itemChanged();
}

QRectF ImageLayerItem::clipRect() const {
    if (!hasImage()) return {};
    const QRectF whole(origin_.x() - 0.5, origin_.y() - 0.5, static_cast<double>(source_->width(0)),
                       static_cast<double>(source_->height(0)));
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

namespace {

QImage colouredTile(const fv::PlaneView& view, const fv::DisplaySettings& settings) {
    QImage image(static_cast<int>(view.width), static_cast<int>(view.height), QImage::Format_ARGB32);
    // Row y = data row y: the layer transform puts y = 0 at the bottom.
    fv::renderPlane(view, settings, reinterpret_cast<std::uint32_t*>(image.bits()),
                    static_cast<std::size_t>(image.bytesPerLine() / 4), /*flipY=*/false);
    return image;
}

} // namespace

std::optional<QImage> ImageLayerItem::tileImage(const fv::TileIndex& index) const {
    const TileKey key{serial_, generation_, index.level, index.tx, index.ty};
    QCache<TileKey, QImage>& cache = tileCache();
    if (const QImage* cached = cache.object(key)) return *cached;
    std::shared_ptr<const void> keep;
    const fv::PlaneView view = source_->readyTile(index, keep);
    if (!view.valid()) return std::nullopt;
    const QImage result = colouredTile(view, settings_);
    cache.insert(key, new QImage(result), std::max<qsizetype>(1, result.sizeInBytes() / 1024));
    return result;
}

void ImageLayerItem::tileArrived() const {
    // Coalesced: many tiles arriving close together cause one replot.
    QwtPlot* p = plot();
    if (replotPending_ || !p) return;
    replotPending_ = true;
    QTimer::singleShot(30, p, [alive = alive_, this, p] {
        if (!*alive) return;
        replotPending_ = false;
        p->replot();
    });
}

void ImageLayerItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                          const QRectF& canvasRect) const {
    lastDrawComplete_ = true;
    if (!hasImage() || xMap.s1() == xMap.s2() || yMap.s1() == yMap.s2()) return;

    const QTransform layerToScreen = toFrame_ * frameToScreen(xMap, yMap);   // toFrame first
    bool invertible = false;
    const QTransform screenToLayer = layerToScreen.inverted(&invertible);
    if (!invertible) return;

    const QRectF clip = clipRect();
    const QRectF visible = screenToLayer.mapRect(canvasRect).intersected(clip);
    if (visible.isEmpty()) return;

    const fv::TileSource& src = *source_;
    const std::size_t level =
        usePyramidLevels ? levelFor(std::sqrt(std::abs(layerToScreen.determinant())), src.levelCount()) : 0;
    const double f = static_cast<double>(fv::TileSource::scale(level));
    const auto T = static_cast<std::ptrdiff_t>(fv::TileSource::kTileSize);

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
    const auto [x0, x1] = range(visible.left(), visible.right(), ox, src.width(level));
    const auto [y0, y1] = range(visible.top(), visible.bottom(), oy, src.height(level));
    if (x1 <= x0 || y1 <= y0) return;

    // Where a tile of any level goes, in layer coordinates.
    auto tileRect = [&](const fv::TileIndex& t, const QImage& image) {
        const double s = static_cast<double>(fv::TileSource::scale(t.level));
        return QRectF(ox + static_cast<double>(t.tx * fv::TileSource::kTileSize) * s - 0.5,
                      oy + static_cast<double>(t.ty * fv::TileSource::kTileSize) * s - 0.5, image.width() * s,
                      image.height() * s);
    };

    // Tiles of the wanted level that are ready; for the others, the
    // stand-in's, or the nearest coarser tile that is (drawn underneath
    // until they arrive).
    std::vector<std::pair<fv::TileIndex, QImage>> ready;
    std::vector<std::pair<fv::TileIndex, QImage>> fallbacks;
    std::vector<fv::TileIndex> missing;
    for (std::ptrdiff_t ty = y0 / T; ty <= (y1 - 1) / T; ++ty) {
        for (std::ptrdiff_t tx = x0 / T; tx <= (x1 - 1) / T; ++tx) {
            const fv::TileIndex index{level, static_cast<std::size_t>(tx), static_cast<std::size_t>(ty)};
            if (auto image = tileImage(index)) {
                ready.emplace_back(index, std::move(*image));
                continue;
            }
            missing.push_back(index);
            if (standIn_) {
                std::shared_ptr<const void> keep;
                if (const fv::PlaneView view = standIn_->readyTile(index, keep); view.valid()) {
                    fallbacks.emplace_back(index, colouredTile(view, settings_));
                    continue;
                }
            }
            for (std::size_t coarser = level + 1; coarser < src.levelCount(); ++coarser) {
                const std::size_t shift = coarser - level;
                const fv::TileIndex up{coarser, index.tx >> shift, index.ty >> shift};
                const bool have = std::any_of(fallbacks.begin(), fallbacks.end(),
                                              [&](const auto& fb) { return fb.first == up; });
                if (have) break;
                if (auto image = tileImage(up)) {
                    fallbacks.emplace_back(up, std::move(*image));
                    break;
                }
            }
        }
    }

    // Ask for the missing tiles, nearest the middle of the view first; this
    // replaces the previous request, so tiles scrolled off are dropped.
    const double cx = (x0 + x1) / 2.0 / static_cast<double>(T);
    const double cy = (y0 + y1) / 2.0 / static_cast<double>(T);
    std::sort(missing.begin(), missing.end(), [&](const fv::TileIndex& a, const fv::TileIndex& b) {
        auto d = [&](const fv::TileIndex& t) {
            return std::hypot(static_cast<double>(t.tx) + 0.5 - cx, static_cast<double>(t.ty) + 0.5 - cy);
        };
        return d(a) < d(b);
    });
    lastDrawComplete_ = missing.empty();
    if (lastDrawComplete_) standIn_.reset();
    if (!missing.empty() || requested_) {
        requested_ = !missing.empty();
        source_->request(std::move(missing), [alive = alive_, this] {
            // On a worker thread: hand over to the GUI thread.
            QMetaObject::invokeMethod(
                qApp, [alive, this] { if (*alive) tileArrived(); }, Qt::QueuedConnection);
        });
    }

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->setWorldTransform(layerToScreen, /*combine=*/true);
    // Edge pixels of coarse levels reach past a clip edge (e.g. DATASEC).
    painter->setClipRect(clip, Qt::IntersectClip);
    for (const auto& [index, image] : fallbacks) painter->drawImage(tileRect(index, image), image);
    for (const auto& [index, image] : ready) painter->drawImage(tileRect(index, image), image);
    painter->restore();

    if (!showTileOutlines) return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    auto outline = [&](const QRectF& layerRect, const QString& label, bool pending) {
        const QRectF r = layerToScreen.mapRect(layerRect);
        QPen pen(pending ? QColor(160, 160, 160) : QColor(255, 200, 0), 0);
        if (pending) pen.setStyle(Qt::DashLine);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(r);
        const QRectF text = r.adjusted(4, 4, -4, -4);
        painter->setPen(Qt::black);
        painter->drawText(text.translated(1, 1), Qt::AlignLeft | Qt::AlignTop, label);
        painter->setPen(pen.color());
        painter->drawText(text, Qt::AlignLeft | Qt::AlignTop, label);
    };
    auto label = [](const fv::TileIndex& t) { return QStringLiteral("L%1 (%2, %3)").arg(t.level).arg(t.tx).arg(t.ty); };
    for (const auto& [index, image] : ready) outline(tileRect(index, image), label(index), false);
    // Missing tiles: their full size (the last row/column may be smaller).
    for (std::ptrdiff_t ty = y0 / T; ty <= (y1 - 1) / T; ++ty) {
        for (std::ptrdiff_t tx = x0 / T; tx <= (x1 - 1) / T; ++tx) {
            const fv::TileIndex index{level, static_cast<std::size_t>(tx), static_cast<std::size_t>(ty)};
            if (std::any_of(ready.begin(), ready.end(), [&](const auto& r) { return r.first == index; })) continue;
            const double w = static_cast<double>(std::min<std::size_t>(fv::TileSource::kTileSize,
                                                                       src.width(level) - index.tx * fv::TileSource::kTileSize));
            const double h = static_cast<double>(std::min<std::size_t>(fv::TileSource::kTileSize,
                                                                       src.height(level) - index.ty * fv::TileSource::kTileSize));
            const QRectF r(ox + static_cast<double>(index.tx * fv::TileSource::kTileSize) * f - 0.5,
                           oy + static_cast<double>(index.ty * fv::TileSource::kTileSize) * f - 0.5, w * f, h * f);
            outline(r, label(index) + QStringLiteral(" …"), true);
        }
    }
    painter->restore();
}

} // namespace fv::ui
