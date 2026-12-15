#include "fv/ui/ImageLayerItem.h"

#include <QPainter>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>

namespace fv::ui {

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

QRectF ImageLayerItem::boundingRect() const {
    if (image_.isNull()) return QRectF(1.0, 1.0, -2.0, -2.0);   // Qwt's "invalid" rect
    return QRectF(-0.5, -0.5, image_.width(), image_.height());
}

void ImageLayerItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                          const QRectF& canvasRect) const {
    if (image_.isNull()) return;

    const int w = image_.width();
    const int h = image_.height();
    const QRectF dataRect = boundingRect();
    const QRectF visible =
        dataRect.intersected(QwtScaleMap::invTransform(xMap, yMap, canvasRect).normalized());
    if (visible.isEmpty()) return;

    // Whole pixels covering the visible area. Image rows count down from the
    // top (highest y), data y counts up.
    const double topY = dataRect.bottom();   // largest y in data coordinates
    const int x0 = std::clamp(static_cast<int>(std::floor(visible.left() - dataRect.left())), 0, w);
    const int x1 = std::clamp(static_cast<int>(std::ceil(visible.right() - dataRect.left())), 0, w);
    const int r0 = std::clamp(static_cast<int>(std::floor(topY - visible.bottom())), 0, h);
    const int r1 = std::clamp(static_cast<int>(std::ceil(topY - visible.top())), 0, h);
    if (x1 <= x0 || r1 <= r0) return;

    const QRect source(x0, r0, x1 - x0, r1 - r0);
    const QRectF sourceInData(dataRect.left() + x0, topY - r1, x1 - x0, r1 - r0);
    const QRectF target = QwtScaleMap::transform(xMap, yMap, sourceInData).normalized();

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->drawImage(target, image_, source);
    painter->restore();
}

} // namespace fv::ui
