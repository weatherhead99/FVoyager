#include "fv/ui/RegionOverlayItem.h"

#include "fv/core/Roi.h"
#include "fv/ui/SeriesPlot.h"

#include "fv/ui/RegionStyleMenu.h"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::ui {

namespace {

constexpr int kLabelPadding = 2;
constexpr double kMinLabelSize = 24.0;   // screen pixels: smaller outlines get no label
constexpr double kArrowSize = 9.0;       // screen pixels
constexpr double kDegree = 3.14159265358979323846 / 180.0;

QColor toQColor(fv::Rgba c) {
    return QColor(c.r, c.g, c.b, c.a);
}

QPointF toScreen(const QwtScaleMap& xMap, const QwtScaleMap& yMap, double x, double y) {
    return {xMap.transform(x), yMap.transform(y)};
}

/// The screen direction, in radians, of `angle` degrees at (x, y) in data
/// coordinates: through the maps, so a flipped axis turns it as it should.
double screenAngle(const QwtScaleMap& xMap, const QwtScaleMap& yMap, double x, double y, double angle) {
    const QPointF p = toScreen(xMap, yMap, x, y);
    const QPointF q = toScreen(xMap, yMap, x + std::cos(angle * kDegree), y + std::sin(angle * kDegree));
    return std::atan2(q.y() - p.y(), q.x() - p.x());
}

bool closedShape(fv::RegionShape shape) {
    using fv::RegionShape;
    return shape == RegionShape::Rectangle || shape == RegionShape::Circle || shape == RegionShape::Ellipse ||
           shape == RegionShape::Polygon;
}

/// The outline of a shape on screen; empty for points and text.
QPainterPath shapePath(const fv::Region& region, const QwtScaleMap& xMap, const QwtScaleMap& yMap) {
    QPainterPath path;
    if (region.shape == fv::RegionShape::Point || region.shape == fv::RegionShape::Text) return path;
    const auto points = region.outline();
    if (points.empty()) return path;
    path.moveTo(toScreen(xMap, yMap, points.front().first, points.front().second));
    for (std::size_t i = 1; i < points.size(); ++i) path.lineTo(toScreen(xMap, yMap, points[i].first, points[i].second));
    if (closedShape(region.shape)) path.closeSubpath();
    return path;
}

/// An open arrowhead at `tip`, pointing along `direction` (radians, screen).
void drawArrowhead(QPainter* painter, QPointF tip, double direction, double size) {
    const QPointF back(std::cos(direction) * size, std::sin(direction) * size);
    const QPointF side(-back.y() * 0.45, back.x() * 0.45);
    painter->drawLine(tip, tip - back + side);
    painter->drawLine(tip, tip - back - side);
}

/// A point region's marker, `size` screen pixels across, centred on `at`.
void drawMarker(QPainter* painter, fv::PointMarker marker, QPointF at, double size) {
    const double h = size / 2.0;
    const QRectF box(at.x() - h, at.y() - h, size, size);
    switch (marker) {
    case fv::PointMarker::Circle: painter->drawEllipse(box); break;
    case fv::PointMarker::Box: painter->drawRect(box); break;
    case fv::PointMarker::Diamond:
        painter->drawPolygon(QPolygonF{QPointF(at.x(), at.y() - h), QPointF(at.x() + h, at.y()),
                                       QPointF(at.x(), at.y() + h), QPointF(at.x() - h, at.y())});
        break;
    case fv::PointMarker::Cross:
        painter->drawLine(QPointF(at.x() - h, at.y()), QPointF(at.x() + h, at.y()));
        painter->drawLine(QPointF(at.x(), at.y() - h), QPointF(at.x(), at.y() + h));
        break;
    case fv::PointMarker::X:
        painter->drawLine(box.topLeft(), box.bottomRight());
        painter->drawLine(box.bottomLeft(), box.topRight());
        break;
    case fv::PointMarker::Arrow:   // pointing at the spot from the lower right
        painter->drawLine(at, at + QPointF(size, size));
        drawArrowhead(painter, at, std::atan2(-1.0, -1.0), h);
        break;
    case fv::PointMarker::BoxCircle:
        painter->drawRect(box);
        painter->drawEllipse(box.adjusted(h * 0.3, h * 0.3, -h * 0.3, -h * 0.3));
        break;
    }
}

/// A label on a dark box, legible on bright and dark images.
void drawLabel(QPainter* painter, const QFontMetrics& metrics, const QString& text, QPointF topLeft, const QColor& colour) {
    const QRectF box(topLeft, QSizeF(metrics.horizontalAdvance(text) + 2 * kLabelPadding, metrics.height()));
    painter->fillRect(box, QColor(0, 0, 0, 150));
    painter->setPen(colour);
    painter->drawText(box, Qt::AlignCenter, text);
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

    fv::Region grey;   // the one being drawn, if it is
    const auto asShown = [&](const fv::Region& r) {
        if (r.source != fv::kRoiSource || greyRois_.count(r.name) == 0) return &r;
        const QColor c = SeriesPlot::greyOnImage();
        const auto part = [](int v) { return static_cast<std::uint8_t>(v); };
        grey = r;
        grey.style.color = {part(c.red()), part(c.green()), part(c.blue()), 255};
        if (grey.style.filled()) grey.style.fill = {part(c.red()), part(c.green()), part(c.blue()), r.style.fill.a};
        return static_cast<const fv::Region*>(&grey);
    };

    // Fills first, so no shading covers another region's outline or label.
    for (const fv::Region& stored : regions_) {
        const fv::Region& region = *asShown(stored);
        if (!region.visible || !closedShape(region.shape) || !region.style.filled()) continue;
        if (!region.isAxisRectangle()) {
            painter->fillPath(shapePath(region, xMap, yMap), regionBrush(region.style));
            continue;
        }
        const QRectF data(region.xMin, region.yMin, region.width(), region.height());
        const QRectF screen = QwtScaleMap::transform(xMap, yMap, data).normalized().intersected(canvasRect);
        if (!screen.isEmpty()) painter->fillRect(screen, regionBrush(region.style));
    }

    for (const fv::Region& stored : regions_) {
        const fv::Region& region = *asShown(stored);
        if (!region.visible) continue;
        if (!region.isAxisRectangle()) {
            const bool isSelected = !selected_.empty() && region.name == selected_ && region.source == "roi";
            drawShape(painter, region, xMap, yMap, canvasRect, metrics, isSelected);
            continue;
        }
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

        if (!region.style.showLabel || region.shownLabel().empty()) continue;
        if (screen.width() < kMinLabelSize || screen.height() < kMinLabelSize) continue;
        const QString text = QString::fromStdString(region.shownLabel());
        const QSizeF size(metrics.horizontalAdvance(text) + 2 * kLabelPadding, metrics.height());
        QRectF box;
        if (region.centreLabel) {
            // Centred in the part of the outline on screen, so it stays in view.
            const QRectF seen = screen.intersected(canvasRect);
            box = QRectF(seen.center() - QPointF(size.width() / 2.0, size.height() / 2.0), size);
            if (box.width() > seen.width() || box.height() > seen.height()) continue;
        } else {
            // Top-left inside the outline, kept on screen when the corner is not.
            const QPointF corner(std::max(screen.left(), canvasRect.left()), std::max(screen.top(), canvasRect.top()));
            box = QRectF(corner + QPointF(kLabelPadding, kLabelPadding), size);
            if (box.right() > screen.right() || box.bottom() > screen.bottom()) continue;
        }
        painter->fillRect(box, QColor(0, 0, 0, 150));   // legible on bright and dark images
        painter->setPen(colour);
        painter->drawText(box, Qt::AlignCenter, text);
    }
    painter->restore();
}

std::vector<std::pair<double, double>> RegionOverlayItem::roiHandles(const fv::Region& region) {
    if (region.shape != fv::RegionShape::Circle && region.shape != fv::RegionShape::Ellipse) return {};
    constexpr double degree = 3.14159265358979323846 / 180.0;
    const double angle = region.shape == fv::RegionShape::Circle ? 0.0 : region.angle;
    const double c = std::cos(angle * degree), s = std::sin(angle * degree);
    const double a = region.rx, b = region.shape == fv::RegionShape::Circle ? region.rx : region.ry;
    return {{region.cx + a * c, region.cy + a * s},
            {region.cx - a * c, region.cy - a * s},
            {region.cx - b * s, region.cy + b * c},
            {region.cx + b * s, region.cy - b * c}};
}

void RegionOverlayItem::drawShape(QPainter* painter, const fv::Region& region, const QwtScaleMap& xMap,
                                  const QwtScaleMap& yMap, const QRectF& canvasRect, const QFontMetrics& metrics,
                                  bool selected) {
    using fv::RegionShape;
    const QColor colour = toQColor(region.style.color);
    const QRectF visible = canvasRect.adjusted(-2, -2, 2, 2);
    const QString name = QString::fromStdString(region.shownLabel());
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(regionPen(region.style, selected ? 1.0 : 0.0));
    if (selected) {   // handles, solid whatever the outline's style
        constexpr double h = 3.0;
        QPen handlePen(colour, 1.0);
        handlePen.setCosmetic(true);
        painter->save();
        painter->setPen(handlePen);
        painter->setBrush(colour);
        for (const auto& [x, y] : roiHandles(region)) {
            const QPointF p(xMap.transform(x), yMap.transform(y));
            painter->drawRect(QRectF(p.x() - h, p.y() - h, 2 * h, 2 * h));
        }
        painter->restore();
    }
    painter->setBrush(Qt::NoBrush);

    if (region.shape == RegionShape::Text) {
        const QPointF at = toScreen(xMap, yMap, region.cx, region.cy);
        if (visible.contains(at) && !name.isEmpty()) {
            QFont font = painter->font();
            if (region.markerSize > 0.0) font.setPointSizeF(region.markerSize);
            painter->setFont(font);
            painter->setPen(colour);
            painter->translate(at);
            painter->rotate(screenAngle(xMap, yMap, region.cx, region.cy, region.angle) / kDegree);
            const QFontMetrics fm(font);
            const double w = fm.horizontalAdvance(name), h = fm.height();
            painter->drawText(QRectF(-w / 2.0 - 1.0, -h / 2.0, w + 2.0, h), Qt::AlignCenter, name);
        }
        painter->restore();
        return;
    }

    if (region.shape == RegionShape::Point) {
        const QPointF at = toScreen(xMap, yMap, region.cx, region.cy);
        const double size = region.markerSize > 0.0 ? region.markerSize : 11.0;
        if (visible.adjusted(-size, -size, size, size).contains(at)) {
            QPen pen = painter->pen();
            pen.setStyle(Qt::SolidLine);   // dashes do not read on a small marker
            painter->setPen(pen);
            drawMarker(painter, region.marker, at, size);
            if (region.style.showLabel && !name.isEmpty())
                drawLabel(painter, metrics, name, at + QPointF(size / 2.0 + 3.0, -metrics.height() / 2.0), colour);
        }
        painter->restore();
        return;
    }

    const QPainterPath path = shapePath(region, xMap, yMap);
    const QRectF bounds = path.boundingRect();
    if (path.isEmpty() || !bounds.adjusted(-kArrowSize, -kArrowSize, kArrowSize, kArrowSize).intersects(visible)) {
        painter->restore();
        return;
    }
    painter->drawPath(path);

    // Arrowheads, solid whatever the line's style.
    QPen solid = painter->pen();
    solid.setStyle(Qt::SolidLine);
    painter->setPen(solid);
    if (region.shape == RegionShape::Line && region.points.size() >= 2) {
        const QPointF a = toScreen(xMap, yMap, region.points[0].first, region.points[0].second);
        const QPointF b = toScreen(xMap, yMap, region.points[1].first, region.points[1].second);
        if (region.arrowEnd) drawArrowhead(painter, b, std::atan2(b.y() - a.y(), b.x() - a.x()), kArrowSize);
        if (region.arrowStart) drawArrowhead(painter, a, std::atan2(a.y() - b.y(), a.x() - b.x()), kArrowSize);
    } else if (region.shape == RegionShape::Vector && region.arrowEnd) {
        const QPointF a = toScreen(xMap, yMap, region.cx, region.cy);
        const QPointF b = toScreen(xMap, yMap, region.cx + region.rx * std::cos(region.angle * kDegree),
                                   region.cy + region.rx * std::sin(region.angle * kDegree));
        drawArrowhead(painter, b, std::atan2(b.y() - a.y(), b.x() - a.x()), kArrowSize);
    }

    // The name centred above the shape, as ds9 writes it.
    if (region.style.showLabel && !name.isEmpty() &&
        std::max(bounds.width(), bounds.height()) >= kMinLabelSize) {
        const double w = metrics.horizontalAdvance(name) + 2 * kLabelPadding;
        drawLabel(painter, metrics, name, QPointF(bounds.center().x() - w / 2.0, bounds.top() - metrics.height() - 2.0),
                  colour);
    }
    painter->restore();
}

} // namespace fv::ui
