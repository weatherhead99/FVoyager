#include "fv/ui/RegionOverlayItem.h"

#include "fv/ui/RegionStyleMenu.h"

#include <QFontMetrics>
#include <QPainter>
#include <qwt_scale_map.h>

#include <algorithm>
#include <utility>

namespace fv::ui {

namespace {

constexpr int kLabelPadding = 2;
constexpr double kMinLabelSize = 24.0;   // screen pixels: smaller outlines get no label

QColor toQColor(fv::Rgba c) {
    return QColor(c.r, c.g, c.b, c.a);
}

} // namespace

RegionOverlayItem::RegionOverlayItem() : QwtPlotItem(QStringLiteral("regions")) {
    setItemAttribute(QwtPlotItem::AutoScale, false);
    setZ(10.0);   // above the image (z = 0)
}

int RegionOverlayItem::rtti() const {
    return QwtPlotItem::Rtti_PlotUserItem + 2;
}

void RegionOverlayItem::setRegions(std::vector<fv::Region> regions) {
    regions_ = std::move(regions);
    itemChanged();
}

void RegionOverlayItem::setSelected(std::string name) {
    if (name == selected_) return;
    selected_ = std::move(name);
    itemChanged();
}

void RegionOverlayItem::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
                             const QRectF& canvasRect) const {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    QFont font = painter->font();
    font.setPointSizeF(std::max(7.0, font.pointSizeF() * 0.85));
    painter->setFont(font);
    const QFontMetrics metrics(font);

    // Fills first, so no shading covers another region's outline or label.
    for (const fv::Region& region : regions_) {
        if (!region.visible || region.shape != fv::RegionShape::Rectangle || !region.style.filled()) continue;
        const QRectF data(region.xMin, region.yMin, region.width(), region.height());
        const QRectF screen = QwtScaleMap::transform(xMap, yMap, data).normalized().intersected(canvasRect);
        if (!screen.isEmpty()) painter->fillRect(screen, regionBrush(region.style));
    }

    for (const fv::Region& region : regions_) {
        if (!region.visible || region.shape != fv::RegionShape::Rectangle) continue;
        const QRectF data(region.xMin, region.yMin, region.width(), region.height());
        const QRectF screen = QwtScaleMap::transform(xMap, yMap, data).normalized();
        if (!screen.intersects(canvasRect.adjusted(-2, -2, 2, 2))) continue;

        const QColor colour = toQColor(region.style.color);
        const bool isSelected = !selected_.empty() && region.name == selected_ && region.source == "roi";
        painter->setPen(regionPen(region.style, isSelected ? 1.0 : 0.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(screen);
        if (isSelected) {   // handles: corners and edge midpoints
            constexpr double h = 3.0;
            const double xs[] = {screen.left(), screen.center().x(), screen.right()};
            const double ys[] = {screen.top(), screen.center().y(), screen.bottom()};
            QPen handlePen(colour, 1.0);
            handlePen.setCosmetic(true);
            painter->setPen(handlePen);   // solid, whatever the outline's style
            painter->setBrush(colour);
            for (double x : xs)
                for (double y : ys)
                    if (x != xs[1] || y != ys[1]) painter->drawRect(QRectF(x - h, y - h, 2 * h, 2 * h));
            painter->setBrush(Qt::NoBrush);
        }

        if (!region.style.showLabel || region.name.empty()) continue;
        if (screen.width() < kMinLabelSize || screen.height() < kMinLabelSize) continue;
        const QString text = QString::fromStdString(region.name);
        // Top-left inside the outline, kept on screen when the corner is not.
        const QPointF corner(std::max(screen.left(), canvasRect.left()), std::max(screen.top(), canvasRect.top()));
        QRectF box(corner + QPointF(kLabelPadding, kLabelPadding),
                   QSizeF(metrics.horizontalAdvance(text) + 2 * kLabelPadding, metrics.height()));
        if (box.right() > screen.right() || box.bottom() > screen.bottom()) continue;
        painter->fillRect(box, QColor(0, 0, 0, 150));   // legible on bright and dark images
        painter->setPen(colour);
        painter->drawText(box, Qt::AlignCenter, text);
    }
    painter->restore();
}

} // namespace fv::ui
