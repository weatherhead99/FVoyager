#include "fv/ui/GradientEditor.h"

#include <QApplication>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace fv::ui {

namespace {

constexpr int kMarginY = 16;      // room for stop markers and clipped-fraction labels
constexpr int kBarLeft = 2;
constexpr int kBarWidth = 16;
constexpr int kMarkerWidth = 10;
constexpr int kHitTolerance = 6;   // pixels
constexpr int kHistGap = 6;        // between the stop markers and the stretched histogram
constexpr int kHistWidth = 56;
constexpr int kNarrowWidth = kBarLeft + kBarWidth + kMarkerWidth + 4;   // without the histogram
constexpr int kWidth = kNarrowWidth + kHistGap + kHistWidth;

QString percentText(double fraction) {
    if (fraction <= 0.0) return {};
    if (fraction < 0.001) return QStringLiteral("<0.1%");
    return QString::number(100.0 * fraction, 'f', fraction < 0.1 ? 1 : 0) + QLatin1Char('%');
}

QColor toQColor(fv::Rgba c) {
    return QColor(c.r, c.g, c.b, c.a);
}

fv::Rgba toRgba(const QColor& c) {
    return fv::Rgba{static_cast<std::uint8_t>(c.red()), static_cast<std::uint8_t>(c.green()),
                    static_cast<std::uint8_t>(c.blue()), static_cast<std::uint8_t>(c.alpha())};
}

QGradientStops gradientStops(const fv::ColorMap& map) {
    QGradientStops stops;
    for (const fv::ColorStop& s : map.stops()) stops.append({s.position, toQColor(s.color)});
    return stops;
}

} // namespace

GradientEditor::GradientEditor(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setToolTip(tr("Drag stops to move them, click to add a stop,\n"
                  "double-click a stop to change its colour,\n"
                  "right-click for presets.\n"
                  "Right: histogram of the stretched pixel values;\n"
                  "the percentages are pixels clipped above/below the levels"));
}

void GradientEditor::setStretchedHistogram(const fv::StretchedHistogram& histogram) {
    stretched_ = histogram;
    update(histogramRect().adjusted(-2, -kMarginY, 2, kMarginY));
}

void GradientEditor::setStretchedHistogramVisible(bool visible) {
    if (visible == showStretched_) return;
    showStretched_ = visible;
    updateGeometry();
    update();
}

void GradientEditor::clearStretchedHistogram() {
    stretched_ = {};
    update();
}

void GradientEditor::setColorMap(const fv::ColorMap& map) {
    map_ = map;
    dragIndex_ = -1;
    update();
}

QSize GradientEditor::sizeHint() const {
    return {showStretched_ ? kWidth : kNarrowWidth, 200};
}

QSize GradientEditor::minimumSizeHint() const {
    return {showStretched_ ? kWidth : kNarrowWidth, 80};
}

QPixmap GradientEditor::swatch(const fv::ColorMap& map, QSize size) {
    QPixmap pixmap(size);
    QPainter painter(&pixmap);
    QLinearGradient gradient(0, 0, size.width(), 0);
    gradient.setStops(gradientStops(map));
    painter.fillRect(pixmap.rect(), gradient);
    return pixmap;
}

QRect GradientEditor::barRect() const {
    return QRect(kBarLeft, kMarginY, kBarWidth, std::max(1, height() - 2 * kMarginY));
}

int GradientEditor::markerRight() const {
    return barRect().right() + 1 + kMarkerWidth;
}

QRect GradientEditor::histogramRect() const {
    const QRect bar = barRect();
    return QRect(markerRight() + kHistGap, bar.top(), kHistWidth, bar.height());
}

int GradientEditor::yForPosition(double position) const {
    const QRect bar = barRect();
    return bar.bottom() - static_cast<int>(std::lround(position * (bar.height() - 1)));
}

double GradientEditor::positionForY(double y) const {
    const QRect bar = barRect();
    return std::clamp((bar.bottom() - y) / std::max(1, bar.height() - 1), 0.0, 1.0);
}

int GradientEditor::stopAt(QPointF pos) const {
    if (pos.x() < barRect().right() - 2 || pos.x() > markerRight() + 2) return -1;   // markers live right of the bar
    int best = -1;
    double bestDistance = kHitTolerance + 1;
    const auto& stops = map_.stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double d = std::abs(pos.y() - yForPosition(stops[i].position));
        if (d <= kHitTolerance && d < bestDistance) {
            best = static_cast<int>(i);
            bestDistance = d;
        }
    }
    return best;
}

void GradientEditor::applyStops(std::vector<fv::ColorStop> stops, const fv::ColorStop* track) {
    map_.setStops(std::move(stops));   // sorts; the edited map is no longer a preset
    if (track) {
        // Re-find the stop being dragged after sorting.
        const auto& sorted = map_.stops();
        auto it = std::find(sorted.begin(), sorted.end(), *track);
        dragIndex_ = it == sorted.end() ? -1 : static_cast<int>(it - sorted.begin());
    }
    update();
    emit colorMapChanged(map_);
}

void GradientEditor::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRect bar = barRect();

    QLinearGradient gradient(bar.left(), bar.bottom(), bar.left(), bar.top());
    gradient.setStops(gradientStops(map_));
    painter.fillRect(bar, gradient);
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawRect(bar.adjusted(0, 0, -1, -1));

    const auto& stops = map_.stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const int y = yForPosition(stops[i].position);
        const double x = bar.right() + 1;
        QPainterPath marker;
        marker.moveTo(x, y);
        marker.lineTo(x + kMarkerWidth, y - 5);
        marker.lineTo(x + kMarkerWidth, y + 5);
        marker.closeSubpath();
        const bool active = static_cast<int>(i) == dragIndex_;
        painter.setPen(QPen(palette().color(active ? QPalette::Highlight : QPalette::WindowText),
                            active ? 2.0 : 1.0));
        painter.setBrush(toQColor(stops[i].color));
        painter.drawPath(marker);
    }

    if (showStretched_) paintStretchedHistogram(painter);
}

namespace {
bool& coloredHistogramFlag() {
    static bool colored = true;
    return colored;
}
} // namespace

void GradientEditor::setColoredHistogram(bool colored) {
    if (coloredHistogramFlag() == colored) return;
    coloredHistogramFlag() = colored;
    for (QWidget* w : QApplication::allWidgets())
        if (auto* editor = qobject_cast<GradientEditor*>(w)) editor->update();
}

bool GradientEditor::coloredHistogram() { return coloredHistogramFlag(); }

void GradientEditor::paintStretchedHistogram(QPainter& painter) {
    const QRect area = histogramRect();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(palette().color(QPalette::Mid));
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(area.topLeft(), area.bottomLeft());   // baseline: zero counts

    const auto& counts = stretched_.counts;
    std::uint64_t peak = 0;
    for (auto c : counts) peak = std::max(peak, c);
    if (peak > 0) {
        // Same count scale as the data histogram on the left.
        auto scale = [this](double c) { return logCounts_ ? std::log1p(c) : c; };
        const double norm = scale(static_cast<double>(peak));
        const double binHeight = static_cast<double>(area.height()) / static_cast<double>(counts.size());
        QPolygonF outline;
        outline << QPointF(area.left(), area.bottom() + 1);
        for (std::size_t i = 0; i < counts.size(); ++i) {
            const double x = area.left() + (area.width() - 1) * scale(static_cast<double>(counts[i])) / norm;
            const double yBottom = area.bottom() + 1 - binHeight * static_cast<double>(i);
            outline << QPointF(x, yBottom) << QPointF(x, yBottom - binHeight);
        }
        outline << QPointF(area.left(), area.top());
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (coloredHistogram()) {
            // Each bin in the colour its stretched values get on screen,
            // then the outline on top so dark colours stay readable.
            painter.setPen(Qt::NoPen);
            for (std::size_t i = 0; i < counts.size(); ++i) {
                if (counts[i] == 0) continue;
                const double x = area.left() + (area.width() - 1) * scale(static_cast<double>(counts[i])) / norm;
                const double yBottom = area.bottom() + 1 - binHeight * static_cast<double>(i);
                const fv::Rgba c = map_.colorAt((static_cast<double>(i) + 0.5) / static_cast<double>(counts.size()));
                painter.setBrush(QColor(c.r, c.g, c.b, c.a));
                painter.drawRect(QRectF(QPointF(area.left(), yBottom - binHeight), QPointF(x, yBottom)));
            }
            painter.setBrush(Qt::NoBrush);
        } else {
            QColor fill = palette().color(QPalette::WindowText);
            fill.setAlpha(110);
            painter.setBrush(fill);
        }
        painter.setPen(QPen(palette().color(QPalette::WindowText), 1.0));
        painter.drawPolygon(outline);
    }

    // Clipped fractions above the top and below the bottom of the strip.
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() * 0.8));
    painter.setFont(small);
    painter.setPen(palette().color(QPalette::WindowText));
    const QString above = percentText(stretched_.aboveFraction());
    const QString below = percentText(stretched_.belowFraction());
    if (!above.isEmpty())
        painter.drawText(QRect(area.left(), 0, area.width() + 4, area.top()), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("▲ ") + above);
    if (!below.isEmpty())
        painter.drawText(QRect(area.left(), area.bottom() + 1, area.width() + 4, height() - area.bottom() - 1),
                         Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("▼ ") + below);
}

void GradientEditor::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    if (event->position().x() > markerRight() + 2) return;   // histogram area: nothing to edit
    const int index = stopAt(event->position());
    if (index >= 0) {
        dragIndex_ = index;
        update();
        return;
    }
    // Click on the bar: add a stop with the colour currently at that point.
    const double position = positionForY(event->position().y());
    const fv::ColorStop added{position, map_.colorAt(position)};
    auto stops = map_.stops();
    stops.push_back(added);
    applyStops(std::move(stops), &added);
}

void GradientEditor::mouseMoveEvent(QMouseEvent* event) {
    if (dragIndex_ < 0 || !(event->buttons() & Qt::LeftButton)) return;
    auto stops = map_.stops();
    fv::ColorStop moved = stops[static_cast<std::size_t>(dragIndex_)];
    moved.position = positionForY(event->position().y());
    stops[static_cast<std::size_t>(dragIndex_)] = moved;
    applyStops(std::move(stops), &moved);
}

void GradientEditor::mouseReleaseEvent(QMouseEvent*) {
    dragIndex_ = -1;
    update();
}

void GradientEditor::mouseDoubleClickEvent(QMouseEvent* event) {
    const int index = stopAt(event->position());
    if (index >= 0) editStopColour(index);
}

void GradientEditor::editStopColour(int index) {
    const fv::ColorStop current = map_.stops()[static_cast<std::size_t>(index)];
    const QColor colour = QColorDialog::getColor(toQColor(current.color), this, tr("Stop colour"),
                                                 QColorDialog::ShowAlphaChannel);
    if (!colour.isValid()) return;
    auto stops = map_.stops();
    stops[static_cast<std::size_t>(index)].color = toRgba(colour);
    dragIndex_ = -1;
    applyStops(std::move(stops), nullptr);
}

void GradientEditor::removeStop(int index) {
    auto stops = map_.stops();
    if (stops.size() <= 2) return;
    stops.erase(stops.begin() + index);
    dragIndex_ = -1;
    applyStops(std::move(stops), nullptr);
}

void GradientEditor::reverse() {
    dragIndex_ = -1;
    setColorMap(map_.reversed());
    emit colorMapChanged(map_);
}

void GradientEditor::setLogCounts(bool log) {
    if (log == logCounts_) return;
    logCounts_ = log;
    update();
}

void GradientEditor::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    const int index = stopAt(event->pos());
    if (index >= 0) {
        menu.addAction(tr("Change colour…"), this, [this, index] { editStopColour(index); });
        QAction* remove = menu.addAction(tr("Remove stop"), this, [this, index] { removeStop(index); });
        remove->setEnabled(map_.stops().size() > 2);
    } else {
        menu.addAction(tr("Reverse"), this, &GradientEditor::reverse);
        menu.addSeparator();
        for (const std::string& name : fv::ColorMap::presetNames()) {
            const fv::ColorMap preset = fv::ColorMap::preset(name);
            QAction* action = menu.addAction(QIcon(swatch(preset, QSize(48, 12))), QString::fromStdString(name));
            connect(action, &QAction::triggered, this, [this, preset] {
                setColorMap(preset);
                emit colorMapChanged(map_);
            });
        }
    }
    menu.exec(event->globalPos());
}

} // namespace fv::ui
