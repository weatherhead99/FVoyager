#include "fv/ui/ImageLayerItem.h"

#include <QPainter>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>

namespace fv::ui {

namespace {

/// Frame (data) -> canvas pixels for linear scales.
QTransform frameToScreen(const QwtScaleMap& xMap, const QwtScaleMap& yMap) {
    const double sx = (xMap.p2() - xMap.p1()) / (xMap.s2() - xMap.s1());
    const double sy = (yMap.p2() - yMap.p1()) / (yMap.s2() - yMap.s1());
    return QTransform(sx, 0.0, 0.0, sy, xMap.p1() - xMap.s1() * sx, yMap.p1() - yMap.s1() * sy);
}

} // namespace

ImageLayerItem::ImageLayerItem() : QwtPlotItem(QStringLiteral("image")) {
    setItemAttribute(QwtPlotItem::AutoScale, true);
    setZ(0.0);
}

int ImageLayerItem::rtti() const {
    return QwtPlotItem::Rtti_PlotUserItem + 1;
}

void ImageLayerItem::setImage(const QImage& image) {
    image_ = image;
    itemChanged();
}

void ImageLayerItem::setPlacement(const QTransform& toFrame, const QRectF& clip) {
    toFrame_ = toFrame;
    clip_ = clip;
    itemChanged();
}

QRectF ImageLayerItem::clipRect() const {
    const QRectF whole(-0.5, -0.5, image_.width(), image_.height());
    return clip_.isEmpty() ? whole : clip_.intersected(whole);
}

QRectF ImageLayerItem::boundingRect() const {
    if (image_.isNull()) return QRectF(1.0, 1.0, -2.0, -2.0);   // Qwt's "invalid" rect
    return toFrame_.mapRect(clipRect());
}

void ImageLayerItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                          const QRectF& canvasRect) const {
    if (image_.isNull() || xMap.s1() == xMap.s2() || yMap.s1() == yMap.s2()) return;

    const QTransform layerToScreen = toFrame_ * frameToScreen(xMap, yMap);   // toFrame first
    bool invertible = false;
    const QTransform screenToLayer = layerToScreen.inverted(&invertible);
    if (!invertible) return;

    // Whole pixels of the clip area that are on screen.
    const QRectF visible = screenToLayer.mapRect(canvasRect).intersected(clipRect());
    if (visible.isEmpty()) return;
    const int w = image_.width();
    const int h = image_.height();
    // The tolerance keeps rounding error at a clip edge (e.g. 521.5000001)
    // from pulling in the neighbouring overscan column.
    constexpr double eps = 1e-6;
    const int x0 = std::clamp(static_cast<int>(std::floor(visible.left() + 0.5 + eps)), 0, w);
    const int x1 = std::clamp(static_cast<int>(std::ceil(visible.right() + 0.5 - eps)), 0, w);
    const int y0 = std::clamp(static_cast<int>(std::floor(visible.top() + 0.5 + eps)), 0, h);
    const int y1 = std::clamp(static_cast<int>(std::ceil(visible.bottom() + 0.5 - eps)), 0, h);
    if (x1 <= x0 || y1 <= y0) return;

    // Image row y is data row y, so source and target rects correspond
    // directly in layer coordinates; the transform does the flips.
    const QRect source(x0, y0, x1 - x0, y1 - y0);
    const QRectF target(x0 - 0.5, y0 - 0.5, x1 - x0, y1 - y0);

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->setWorldTransform(layerToScreen, /*combine=*/true);
    painter->drawImage(target, image_, source);
    painter->restore();
}

} // namespace fv::ui
