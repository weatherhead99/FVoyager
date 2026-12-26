#include "fv/ui/CanvasView.h"

#include "fv/ui/ImageLayerItem.h"
#include "fv/ui/RegionOverlayItem.h"
#include "fv/ui/plugin/CanvasTool.h"

#include "fv/core/Roi.h"

#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QRubberBand>
#include <QTimer>
#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPen>
#include <qwt_plot_canvas.h>
#include <qwt_plot_item.h>
#include <qwt_plot_panner.h>
#include <qwt_plot_textlabel.h>
#include <qwt_scale_div.h>
#include <qwt_scale_draw.h>
#include <qwt_scale_engine.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace fv::ui {

namespace {
constexpr double kWheelStep = 0.85;   // view span factor per wheel notch
constexpr double kDragPixelsPerE = 150.0;   // right-drag distance that zooms by a factor e
constexpr double kBoxMinPixels = 5.0;   // a smaller box zoom is a click
constexpr double kBoxClickZoom = 0.5;   // view span factor of a click with box zoom
constexpr double kRoiGrabPixels = 6.0;      // how close to an ROI edge a press grabs it
constexpr double kRoiMinDragPixels = 3.0;   // shorter draws are clicks, not ROIs

Qt::CursorShape roiCursor(int handle) {
    // Order of CanvasView::RoiHandle: None, Move, Left, Right, Bottom, Top,
    // BottomLeft, BottomRight, TopLeft, TopRight, New, Radius, MajorAxis,
    // MinorAxis.
    switch (handle) {
    case 1: return Qt::SizeAllCursor;
    case 2:
    case 3: return Qt::SizeHorCursor;
    case 4:
    case 5: return Qt::SizeVerCursor;
    case 6:
    case 9: return Qt::SizeBDiagCursor;   // bottom-left / top-right: "/"
    case 7:
    case 8: return Qt::SizeFDiagCursor;   // bottom-right / top-left: "\\"
    case 10: return Qt::CrossCursor;
    case 11:
    case 12:
    case 13: return Qt::SizeAllCursor;
    default: return Qt::ArrowCursor;
    }
}
} // namespace

/// Draws the plugin tools' overlays above regions and ROIs.
class CanvasView::ToolOverlayItem : public QwtPlotItem {
public:
    explicit ToolOverlayItem(const CanvasView* view) : view_(view) { setZ(20.0); }
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap,
              const QRectF& canvasRect) const override {
        if (view_->crosshair_) {
            painter->save();
            const double x = xMap.transform(view_->crosshair_->x());
            const double y = yMap.transform(view_->crosshair_->y());
            painter->setPen(QPen(QColor(255, 255, 255, 160), 3));   // a halo, so it shows on any colour
            painter->drawLine(QPointF(x, canvasRect.top()), QPointF(x, canvasRect.bottom()));
            painter->drawLine(QPointF(canvasRect.left(), y), QPointF(canvasRect.right(), y));
            painter->setPen(QPen(QColor(220, 40, 40), 1));
            painter->drawLine(QPointF(x, canvasRect.top()), QPointF(x, canvasRect.bottom()));
            painter->drawLine(QPointF(canvasRect.left(), y), QPointF(canvasRect.right(), y));
            painter->restore();
        }
        for (const QPointer<CanvasTool>& overlay : view_->overlays_) {
            if (!overlay) continue;
            painter->save();
            overlay->draw(painter, xMap, yMap);
            painter->restore();
        }
        for (const QPointer<CanvasTool>& tool : view_->tools_) {
            if (!tool) continue;
            painter->save();
            tool->draw(painter, xMap, yMap);
            painter->restore();
        }
    }

private:
    const CanvasView* view_;
};

CanvasView::CanvasView(QWidget* parent) : QwtPlot(parent) {
    setCanvasBackground(Qt::black);
    setAxisTitle(QwtAxis::XBottom, tr("x [px]"));
    setAxisTitle(QwtAxis::YLeft, tr("y [px]"));
    setAxisScale(QwtAxis::XBottom, -0.5, 1023.5);
    setAxisScale(QwtAxis::YLeft, -0.5, 1023.5);

    regions_ = new RegionOverlayItem;
    regions_->attach(this);
    toolOverlay_ = new ToolOverlayItem(this);
    toolOverlay_->attach(this);

    placeholder_ = new QwtPlotTextLabel;
    setPlaceholderText({});
    placeholder_->attach(this);

    // Snapshot panner for when live panning is off. Our filter is installed
    // after it, so it sees events first and swallows left-drags when live.
    panner_ = new QwtPlotPanner(canvas());   // owned by the canvas
    panner_->setEnabled(!livePanning_);

    canvas()->setMouseTracking(true);
    canvas()->setFocusPolicy(Qt::ClickFocus);   // for Delete / Escape on ROIs
    canvas()->installEventFilter(this);
}

void CanvasView::setLayers(const std::vector<CanvasLayer>& layers, bool resetView) {
    // Reuse items by index; drop surplus ones.
    while (layers_.size() > layers.size()) {
        ImageLayerItem* item = layers_.back();
        layers_.pop_back();
        item->detach();
        delete item;
    }
    while (layers_.size() < layers.size()) {
        auto* item = new ImageLayerItem;
        item->attach(this);
        layers_.push_back(item);
    }
    for (std::size_t i = 0; i < layers.size(); ++i) {
        ImageLayerItem* item = layers_[i];
        item->setZ(static_cast<double>(i) * 1e-3);   // below the regions (z = 10), in order
        item->setSource(layers[i].source, layers[i].origin, layers[i].settings);
        item->setPlacement(layers[i].toFrame, layers[i].clip);
        item->setVisible(layers[i].visible);
    }

    placeholder_->setVisible(layers.empty());   // stays attached: the plot deletes it
    if (resetView) {
        zoomToFit();
    } else {
        replot();
    }
}

CanvasView::~CanvasView() {
    for (const QPointer<CanvasTool>& tool : tools_)   // they outlive it, and may be told to redraw
        if (tool) tool->canvas_ = nullptr;
}

void CanvasView::setRegions(std::vector<fv::Region> regions) {
    regions_->setRegions(std::move(regions));
    replot();
}

void CanvasView::addTool(CanvasTool* tool) {
    if (!tool || std::find(tools_.begin(), tools_.end(), tool) != tools_.end()) return;
    tool->canvas_ = this;
    tools_.emplace_back(tool);
    connect(tool, &QObject::destroyed, this, [this] {
        tools_.erase(std::remove_if(tools_.begin(), tools_.end(), [](const QPointer<CanvasTool>& t) { return !t; }),
                     tools_.end());
    });
    updateOverlay();
}

void CanvasView::addOverlay(CanvasTool* overlay) {
    if (!overlay) return;
    overlay->setParent(this);
    overlay->canvas_ = this;
    overlays_.emplace_back(overlay);
    updateOverlay();
}

void CanvasView::clearOverlays() {
    if (overlays_.empty()) return;
    for (const QPointer<CanvasTool>& o : overlays_) delete o.data();
    overlays_.clear();
    updateOverlay();
}

void CanvasView::setCrosshair(std::optional<QPointF> frame) {
    if (crosshair_ == frame) return;
    crosshair_ = frame;
    updateOverlay();
}

void CanvasView::removeTool(CanvasTool* tool) {
    const auto it = std::find(tools_.begin(), tools_.end(), tool);
    if (!tool || it == tools_.end()) return;
    if (activeTool_ == tool) setActiveTool(nullptr);
    tools_.erase(it);
    disconnect(tool, &QObject::destroyed, this, nullptr);
    if (tool->canvas_ == this) tool->canvas_ = nullptr;
    updateOverlay();
}

void CanvasView::setActiveTool(CanvasTool* tool) {
    if (tool == activeTool_) return;
    if (tool) {
        setRoiTool(false);
        setBoxZoomTool(false);
        setBoxLevelsTool(false);
    }
    CanvasTool* previous = activeTool_;
    activeTool_ = tool;
    if (previous) {
        previous->active_ = false;
        emit previous->activeChanged(false);
    }
    if (tool) {
        tool->active_ = true;
        emit tool->activeChanged(true);
    }
    canvas()->setCursor(tool ? Qt::CrossCursor : Qt::ArrowCursor);
    emit activeToolChanged(tool);
}

void CanvasView::updateOverlay() {
    if (replotQueued_) return;
    replotQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        replotQueued_ = false;
        replot();
    });
}

CanvasMouseEvent CanvasView::mouseEvent(const QMouseEvent* mouse) const {
    CanvasMouseEvent e;
    e.screen = mouse->position();
    e.frame = toFrame(e.screen);
    e.button = mouse->button();
    e.buttons = mouse->buttons();
    e.modifiers = mouse->modifiers();
    return e;
}

void CanvasView::setRoiTool(bool on) {
    if (on == roiTool_) return;
    if (on) {
        setActiveTool(nullptr);
        setBoxZoomTool(false);
        setBoxLevelsTool(false);
    }
    roiTool_ = on;
    canvas()->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    emit roiToolChanged(on);
}

void CanvasView::setRoiShape(fv::RegionShape shape) {
    if (shape != fv::RegionShape::Circle && shape != fv::RegionShape::Ellipse) shape = fv::RegionShape::Rectangle;
    roiShape_ = shape;
}

void CanvasView::setBoxZoomTool(bool on) {
    if (on == boxZoomTool_) return;
    if (on) {
        setActiveTool(nullptr);
        setRoiTool(false);
        setBoxLevelsTool(false);
    }
    boxZoomTool_ = on;
    if (!on) {
        boxPress_.reset();
        if (box_) box_->hide();
    }
    canvas()->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    emit boxZoomToolChanged(on);
}

void CanvasView::setBoxLevelsTool(bool on) {
    if (on == boxLevelsTool_) return;
    if (on) {
        setActiveTool(nullptr);
        setRoiTool(false);
        setBoxZoomTool(false);
    }
    boxLevelsTool_ = on;
    if (!on) {
        boxPress_.reset();
        if (box_) box_->hide();
    }
    canvas()->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    emit boxLevelsToolChanged(on);
}

void CanvasView::zoomToBox(const QRectF& canvasBox) {
    const QSizeF area = canvas()->contentsRect().size();
    if (area.width() < 2 || area.height() < 2) return;
    // The box fills the canvas along its tighter side, centred, with pixels
    // kept square; signed spans keep a flipped axis flipped.
    const double f = std::max(canvasBox.width() / area.width(), canvasBox.height() / area.height());
    const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
    const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
    const double cx = invTransform(QwtAxis::XBottom, canvasBox.center().x());
    const double cy = invTransform(QwtAxis::YLeft, canvasBox.center().y());
    const double hx = (xs.upperBound() - xs.lowerBound()) * f / 2.0;
    const double hy = (ys.upperBound() - ys.lowerBound()) * f / 2.0;
    fitPending_ = false;
    setView(cx - hx, cx + hx, cy - hy, cy + hy);
}

void CanvasView::selectRoi(const QString& name) {
    setSelectedRoi(name.toStdString(), /*notify=*/false);
}

QString CanvasView::selectedRoi() const {
    return QString::fromStdString(regions_->selected());
}

void CanvasView::setGreyRois(std::set<std::string> names) {
    if (names == regions_->greyRois()) return;
    regions_->setGreyRois(std::move(names));
    replot();
}

const std::set<std::string>& CanvasView::greyRois() const { return regions_->greyRois(); }

void CanvasView::setSelectedRoi(const std::string& name, bool notify) {
    if (name == regions_->selected()) return;
    regions_->setSelected(name);
    replot();
    if (notify) emit roiSelected(QString::fromStdString(name));
}

QPointF CanvasView::toFrame(QPointF canvasPos) const {
    return {invTransform(QwtAxis::XBottom, canvasPos.x()), invTransform(QwtAxis::YLeft, canvasPos.y())};
}

CanvasView::RoiHit CanvasView::roiHitTest(QPointF pos) const {
    const std::vector<fv::Region>& all = regions_->regions();
    const std::string& selected = regions_->selected();
    // The selected ROI first, then the others from the top (last drawn).
    std::vector<const fv::Region*> order;
    for (const fv::Region& r : all)
        if (r.name == selected && !selected.empty()) order.push_back(&r);
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (it->name != selected || selected.empty()) order.push_back(&*it);

    const double g = kRoiGrabPixels;
    for (const fv::Region* r : order) {
        if (!r->visible || r->source != fv::kRoiSource) continue;
        if (r->shape == fv::RegionShape::Circle || r->shape == fv::RegionShape::Ellipse) {
            // Well inside: a move (selected ROIs only). The rim and handles
            // take a band of kRoiGrabPixels outside the outline but at most a
            // third of the smaller radius inside it, so even a circle small on
            // screen has an inside to grab.
            const QPointF f = toFrame(pos);
            const double t = (r->shape == fv::RegionShape::Ellipse ? r->angle : 0.0) * 3.14159265358979323846 / 180.0;
            const double a = r->rx, b = r->shape == fv::RegionShape::Circle ? r->rx : r->ry;
            const double u = std::cos(t) * (f.x() - r->cx) + std::sin(t) * (f.y() - r->cy);
            const double v = -std::sin(t) * (f.x() - r->cx) + std::cos(t) * (f.y() - r->cy);
            const double q = (a > 0.0 && b > 0.0) ? std::hypot(u / a, v / b) : 1.0;   // 1 on the outline
            const double perPixel = std::abs(transform(QwtAxis::XBottom, r->cx + 1.0) - transform(QwtAxis::XBottom, r->cx));
            const double smaller = std::min(a, b) * perPixel;   // screen pixels
            const double inside = std::min(g, smaller / 3.0);
            if (smaller > 0.0 && q < 1.0 - inside / smaller) {
                if (r->name == selected) return {RoiHandle::Move, *r};
                continue;
            }
            // Handles first, then (a circle) anywhere on its rim.
            const auto handles = RegionOverlayItem::roiHandles(*r);
            for (std::size_t i = 0; i < handles.size(); ++i) {
                const QPointF h(transform(QwtAxis::XBottom, handles[i].first),
                                transform(QwtAxis::YLeft, handles[i].second));
                if (std::abs(pos.x() - h.x()) <= g && std::abs(pos.y() - h.y()) <= g) {
                    if (r->shape == fv::RegionShape::Circle) return {RoiHandle::Radius, *r};
                    return {i < 2 ? RoiHandle::MajorAxis : RoiHandle::MinorAxis, *r};
                }
            }
            const QPointF c(transform(QwtAxis::XBottom, r->cx), transform(QwtAxis::YLeft, r->cy));
            if (r->shape == fv::RegionShape::Circle) {
                const double rim = std::abs(transform(QwtAxis::XBottom, r->cx + r->rx) - c.x());
                if (std::hypot(pos.x() - c.x(), pos.y() - c.y()) <= rim + g) return {RoiHandle::Radius, *r};
            }
            if (r->name == selected && r->contains(f.x(), f.y())) return {RoiHandle::Move, *r};
            continue;
        }
        const double left = transform(QwtAxis::XBottom, r->xMin);
        const double right = transform(QwtAxis::XBottom, r->xMax);
        const double top = transform(QwtAxis::YLeft, r->yMax);      // screen y grows downwards
        const double bottom = transform(QwtAxis::YLeft, r->yMin);
        const bool inX = pos.x() >= left - g && pos.x() <= right + g;
        const bool inY = pos.y() >= top - g && pos.y() <= bottom + g;
        if (!inX || !inY) continue;
        const bool nearL = std::abs(pos.x() - left) <= g;
        const bool nearR = std::abs(pos.x() - right) <= g && !nearL;
        const bool nearT = std::abs(pos.y() - top) <= g;
        const bool nearB = std::abs(pos.y() - bottom) <= g && !nearT;
        RoiHandle h = RoiHandle::None;
        if (nearL && nearB) h = RoiHandle::BottomLeft;
        else if (nearR && nearB) h = RoiHandle::BottomRight;
        else if (nearL && nearT) h = RoiHandle::TopLeft;
        else if (nearR && nearT) h = RoiHandle::TopRight;
        else if (nearL) h = RoiHandle::Left;
        else if (nearR) h = RoiHandle::Right;
        else if (nearB) h = RoiHandle::Bottom;
        else if (nearT) h = RoiHandle::Top;
        else if (r->name == selected && pos.x() > left && pos.x() < right && pos.y() > top && pos.y() < bottom)
            h = RoiHandle::Move;
        if (h != RoiHandle::None) return {h, *r};
    }
    return {};
}

std::string CanvasView::roiAt(QPointF frame) const {
    const std::string& selected = regions_->selected();
    std::string hit;
    for (const fv::Region& r : regions_->regions()) {
        if (!r.visible || r.source != fv::kRoiSource) continue;
        if (frame.x() < r.xMin || frame.x() > r.xMax || frame.y() < r.yMin || frame.y() > r.yMax) continue;
        if (!r.isAxisRectangle() && !r.contains(frame.x(), frame.y())) continue;
        if (r.name == selected) return r.name;
        hit = r.name;   // topmost (last) otherwise
    }
    return hit;
}

void CanvasView::showEditedRoi(const fv::Region& roi) {
    std::vector<fv::Region> regions = regions_->regions();
    bool replaced = false;
    if (!roi.name.empty())
        for (fv::Region& r : regions)
            if (r.name == roi.name && r.source == fv::kRoiSource) {
                r = roi;
                replaced = true;
            }
    if (!replaced) {   // a new ROI being drawn: an unnamed placeholder
        regions.erase(std::remove_if(regions.begin(), regions.end(),
                                     [](const fv::Region& r) { return r.source == fv::kRoiSource && r.name.empty(); }),
                      regions.end());
        regions.push_back(roi);
    }
    regions_->setRegions(std::move(regions));
    setView(axisScaleDiv(QwtAxis::XBottom).lowerBound(), axisScaleDiv(QwtAxis::XBottom).upperBound(),
            axisScaleDiv(QwtAxis::YLeft).lowerBound(), axisScaleDiv(QwtAxis::YLeft).upperBound(),
            /*deferred=*/true);   // coalesced replot
}

void CanvasView::setPlaceholderText(const QString& text) {
    QwtText label(text.isEmpty() ? tr("No image loaded — File ▸ Open, or drop a FITS, HDF5, MATLAB or NumPy file here")
                                 : text);
    label.setColor(Qt::gray);
    placeholder_->setText(label);
    if (placeholder_->isVisible()) replot();
}

namespace {

/// The sizes of an export's colour bar at scale `s` (1: as screen text).
struct ColorBarLayout {
    QFont font;
    double margin = 0, bar = 0, tick = 0, gap = 0, labelWidth = 0, textHeight = 0;
    std::vector<double> values;   ///< ticks, data values
    QStringList labels;

    double width() const { return margin + bar + tick + gap + labelWidth + margin; }
};

ColorBarLayout colorBarLayout(const DisplaySettings& display, double s) {
    ColorBarLayout l;
    l.font.setPixelSize(std::max(6, static_cast<int>(std::lround(12.0 * s))));
    l.margin = 10.0 * s;
    l.bar = 20.0 * s;
    l.tick = 5.0 * s;
    l.gap = 4.0 * s;
    const QFontMetricsF metrics(l.font);
    l.textHeight = metrics.height();
    const double lo = std::min(display.levels.low, display.levels.high);
    const double hi = std::max(display.levels.low, display.levels.high);
    if (std::isfinite(lo) && std::isfinite(hi)) {
        if (hi > lo) {
            QwtLinearScaleEngine engine;
            const QwtScaleDiv div = engine.divideScale(lo, hi, 6, 0, 0.0);
            for (double v : div.ticks(QwtScaleDiv::MajorTick))
                if (v >= lo - 1e-9 * (hi - lo) && v <= hi + 1e-9 * (hi - lo)) l.values.push_back(v);
        } else {
            l.values.push_back(lo);
        }
    }
    for (double v : l.values) {
        if (std::abs(v) < 1e-12 * std::max(std::abs(lo), std::abs(hi))) v = 0.0;   // not 1e-17
        const QString label = QString::number(v, 'g', 6);
        l.labels << label;
        l.labelWidth = std::max(l.labelWidth, metrics.horizontalAdvance(label));
    }
    return l;
}

/// The scale of the colour bar, axes and scale bar: as the overlays', from
/// the image's height against the screen's.
double decorationScale(const CanvasView::ExportOptions& options, double height, double screenHeight) {
    if (!options.scaleOverlays || screenHeight <= 0.0) return 1.0;
    return std::clamp(height / screenHeight, 0.5, 32.0);
}

QFont decorationFont(double s) {
    QFont font;
    font.setPixelSize(std::max(6, static_cast<int>(std::lround(12.0 * s))));
    return font;
}

/// Black or white, whichever reads on `background`.
QColor inkFor(const QColor& background) {
    return background.lightnessF() < 0.5 ? QColor(Qt::white) : QColor(Qt::black);
}

/// An export axis labelled as the canvas's own (world or pixels).
class ExportAxisDraw final : public QwtScaleDraw {
public:
    explicit ExportAxisDraw(const QwtAbstractScaleDraw* labels) : labels_(labels) {}
    QwtText label(double value) const override { return labels_ ? labels_->label(value) : QwtScaleDraw::label(value); }

private:
    const QwtAbstractScaleDraw* labels_;
};

/// An export's axes at scale `s`, divided by the canvas's own scale
/// engines, and the room they need around the image.
struct ExportAxes {
    std::unique_ptr<ExportAxisDraw> x, y;
    QString xTitle, yTitle;
    QFont font;
    double gap = 0.0, titleHeight = 0.0;
    double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
};

ExportAxes exportAxes(const QwtPlot& plot, const QRectF& area, QSizeF image, double s) {
    ExportAxes a;
    a.font = decorationFont(s);
    a.gap = 4.0 * s;
    a.titleHeight = QFontMetricsF(a.font).height();
    const auto make = [&](QwtAxisId axis, double lo, double hi, double length, QwtScaleDraw::Alignment alignment) {
        auto draw = std::make_unique<ExportAxisDraw>(plot.axisScaleDraw(axis));
        draw->setAlignment(alignment);
        const int maxMajor = std::clamp(static_cast<int>(length / (90.0 * s)), 2, 10);
        draw->setScaleDiv(plot.axisScaleEngine(axis)->divideScale(lo, hi, maxMajor, 5));
        draw->setTickLength(QwtScaleDiv::MinorTick, 4.0 * s);
        draw->setTickLength(QwtScaleDiv::MediumTick, 6.0 * s);
        draw->setTickLength(QwtScaleDiv::MajorTick, 8.0 * s);
        draw->setSpacing(3.0 * s);
        draw->setPenWidthF(std::max(1.0, s));
        draw->move(0.0, 0.0);
        draw->setLength(length);
        return draw;
    };
    a.x = make(QwtAxis::XBottom, area.left(), area.right(), image.width(), QwtScaleDraw::BottomScale);
    a.y = make(QwtAxis::YLeft, area.top(), area.bottom(), image.height(), QwtScaleDraw::LeftScale);
    a.xTitle = plot.axisTitle(QwtAxis::XBottom).text();
    a.yTitle = plot.axisTitle(QwtAxis::YLeft).text();
    const double margin = 6.0 * s;
    a.bottom = a.x->extent(a.font) + a.gap + a.titleHeight + margin;
    a.left = a.y->extent(a.font) + a.gap + a.titleHeight + margin;
    // The end labels reach past the ends of their axes.
    int start = 0, end = 0;
    a.x->getBorderDistHint(a.font, start, end);
    a.right = std::max(0, std::max(start, end)) + margin;
    a.y->getBorderDistHint(a.font, start, end);
    a.top = std::max(0, std::max(start, end)) + margin;
    return a;
}

void drawAxes(QPainter& painter, const ExportAxes& a, const QRectF& image, const QColor& ink, double s) {
    painter.save();
    painter.setFont(a.font);
    QPalette palette;
    palette.setColor(QPalette::WindowText, ink);
    palette.setColor(QPalette::Text, ink);
    a.x->move(image.left(), image.bottom());
    a.x->setLength(image.width());
    a.x->draw(&painter, palette);
    a.y->move(image.left(), image.top());
    a.y->setLength(image.height());
    a.y->draw(&painter, palette);
    painter.setPen(QPen(ink, std::max(1.0, s)));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(image);
    const double xTitleTop = image.bottom() + a.x->extent(a.font) + a.gap;
    painter.drawText(QRectF(image.left(), xTitleTop, image.width(), a.titleHeight), Qt::AlignCenter, a.xTitle);
    const double yTitleCentre = image.left() - a.y->extent(a.font) - a.gap - a.titleHeight / 2.0;
    painter.translate(yTitleCentre, image.center().y());
    painter.rotate(-90.0);
    painter.drawText(QRectF(-image.height() / 2.0, -a.titleHeight / 2.0, image.height(), a.titleHeight), Qt::AlignCenter,
                     a.yTitle);
    painter.restore();
}

/// A scale bar's round length near a fifth of `frameWidth` (frame units):
/// that length in frame units, and its label.
std::optional<std::pair<double, QString>> scaleBarLength(const CanvasView::ScaleBar& bar, double frameWidth) {
    const double want = 0.2 * frameWidth * bar.perFrameUnit;   // world units (degrees for an angle)
    if (!(want > 0.0) || !std::isfinite(want)) return std::nullopt;
    double factor = 1.0;
    QString unit = bar.unit;
    if (bar.angle) {
        if (want >= 1.0) {
            unit = QStringLiteral("°");
        } else if (want >= 1.0 / 60.0) {
            factor = 60.0;
            unit = QStringLiteral("′");
        } else {
            factor = 3600.0;
            unit = QStringLiteral("″");
        }
    }
    const double w = want * factor;
    const double power = std::pow(10.0, std::floor(std::log10(w)));
    double length = power;
    for (double m : {5.0, 2.0, 1.0}) {
        if (m * power <= w) {
            length = m * power;
            break;
        }
    }
    QString label = QLocale().toString(length, 'g', 6);
    if (!unit.isEmpty()) label += (bar.angle ? QString() : QStringLiteral(" ")) + unit;
    return std::pair{length / factor / bar.perFrameUnit, label};
}

/// A white bar with its length above it, outlined in black to read on any
/// image, in the lower left corner of `image`.
void drawScaleBar(QPainter& painter, const CanvasView::ScaleBar& bar, const QRectF& area, const QRectF& image, double s) {
    const auto length = scaleBarLength(bar, area.width());
    if (!length) return;
    const double width = length->first * image.width() / area.width();
    const double inset = 16.0 * s, thickness = 4.0 * s;
    const QFont font = decorationFont(s);
    const QFontMetricsF metrics(font);
    QPainterPath path;
    const QPointF start(image.left() + inset, image.bottom() - inset);
    path.addRect(QRectF(start.x(), start.y() - thickness, width, thickness));
    const double textWidth = metrics.horizontalAdvance(length->second);
    path.addText(QPointF(start.x() + (width - textWidth) / 2.0, start.y() - thickness - 3.0 * s - metrics.descent()), font,
                 length->second);
    painter.save();
    painter.setClipRect(image, Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.strokePath(path, QPen(QColor(0, 0, 0, 200), 2.5 * s, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.fillPath(path, Qt::white);
    painter.restore();
}

void drawColorBar(QPainter& painter, const QRectF& strip, const DisplaySettings& display, double s,
                  const QColor& background) {
    const ColorBarLayout l = colorBarLayout(display, s);
    painter.save();
    painter.fillRect(strip, background);
    const QColor ink = inkFor(background);
    const double inset = l.margin + l.textHeight / 2.0;
    const QRectF bar(strip.left() + l.margin, strip.top() + inset, l.bar, strip.height() - 2.0 * inset);
    if (bar.height() >= 2.0) {
        // The colour map from bottom (0) to top (1), with its contrast and
        // bias: the stretch is in the tick positions.
        const int rows = std::clamp(static_cast<int>(bar.height()), 2, 1024);
        QImage ramp(1, rows, QImage::Format_ARGB32);
        for (int y = 0; y < rows; ++y) {
            const Rgba c = displayColorAt(display, 1.0 - double(y) / (rows - 1));
            ramp.setPixel(0, y, qRgba(c.r, c.g, c.b, c.a));
        }
        painter.drawImage(bar, ramp);
        painter.setPen(QPen(ink, std::max(1.0, s)));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(bar);
        painter.setFont(l.font);
        const double span = display.levels.high - display.levels.low;
        double lastY = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < l.values.size(); ++i) {
            const double t = span != 0.0 ? applyStretch(display.stretch, (l.values[i] - display.levels.low) / span) : 0.5;
            const double y = bar.bottom() - t * bar.height();
            if (std::abs(y - lastY) < l.textHeight) continue;   // crowded (e.g. log): skip
            lastY = y;
            painter.drawLine(QPointF(bar.right(), y), QPointF(bar.right() + l.tick, y));
            painter.drawText(QRectF(bar.right() + l.tick + l.gap, y - l.textHeight / 2.0, l.labelWidth + 2.0, l.textHeight),
                             Qt::AlignLeft | Qt::AlignVCenter, l.labels[static_cast<int>(i)]);
        }
    }
    painter.restore();
}

} // namespace

QMargins CanvasView::exportMargins(const ExportOptions& options, QSizeF image) const {
    if (!options.colorBar && !options.axes) return {};
    const double s = decorationScale(options, image.height(), static_cast<double>(canvas()->height()));
    const double bar = options.colorBar ? colorBarLayout(*options.colorBar, s).width() : 0.0;
    if (!options.axes) return {0, 0, static_cast<int>(std::ceil(bar)), 0};
    const QRectF area = options.area.isValid() ? options.area : viewRect();
    const ExportAxes a = exportAxes(*this, area, image, s);
    return {static_cast<int>(std::ceil(a.left)), static_cast<int>(std::ceil(a.top)),
            static_cast<int>(std::ceil(std::max(bar, a.right))), static_cast<int>(std::ceil(a.bottom))};
}

bool CanvasView::renderExport(QPainter& painter, const QRectF& image, const ExportOptions& options,
                              const std::function<bool(int, int)>& wait) const {
    const QRectF area = options.area.isValid() ? options.area : viewRect();
    if (!area.isValid() || image.width() < 1.0 || image.height() < 1.0) return true;
    const QRectF& target = image;
    const double s = decorationScale(options, image.height(), static_cast<double>(canvas()->height()));
    if (const QMargins m = exportMargins(options, image.size()); !m.isNull())
        painter.fillRect(image.adjusted(-m.left(), -m.top(), m.right(), m.bottom()), canvasBackground());

    // Frame -> target maps (y up in the frame, down on the device).
    QwtScaleMap xMap, yMap;
    xMap.setScaleInterval(area.left(), area.right());
    xMap.setPaintInterval(target.left(), target.right());
    yMap.setScaleInterval(area.top(), area.bottom());
    yMap.setPaintInterval(target.bottom(), target.top());

    painter.save();
    painter.setClipRect(target, Qt::IntersectClip);
    painter.fillRect(target, canvasBackground());

    // The layers, in pieces small enough that the tiles one needs fit in the
    // tile cache. The screen's own redraws are held off meanwhile: they
    // would replace the tile requests.
    constexpr int kPiece = 2048;
    const QRect whole = target.toAlignedRect();
    std::vector<QRect> pieces;
    for (int y = whole.top(); y <= whole.bottom(); y += kPiece)
        for (int x = whole.left(); x <= whole.right(); x += kPiece)
            pieces.emplace_back(QRect(x, y, kPiece, kPiece).intersected(whole));
    QWidget* shown = const_cast<QWidget*>(canvas());
    shown->setUpdatesEnabled(false);
    bool cancelled = false;
    const int total = static_cast<int>(pieces.size());
    for (int n = 0; n < total && !cancelled; ++n) {
        const QRect& piece = pieces[static_cast<std::size_t>(n)];
        QImage tile(piece.size(), QImage::Format_ARGB32_Premultiplied);
        for (;;) {
            tile.fill(Qt::transparent);
            QPainter p(&tile);
            p.translate(-piece.topLeft());
            bool complete = true;
            for (const ImageLayerItem* item : layers_) {
                if (!item->isVisible() || !item->hasImage()) continue;
                item->draw(&p, xMap, yMap, QRectF(piece));
                complete = complete && item->lastDrawComplete();
            }
            p.end();
            if (complete) break;
            if (!wait(n, total)) {
                cancelled = true;
                break;
            }
        }
        if (!cancelled) painter.drawImage(piece.topLeft(), tile);
    }
    shown->setUpdatesEnabled(true);
    shown->update();   // the screen asks for its own tiles again

    if (!cancelled && options.overlays) {
        // As on screen, magnified by the export's zoom against the screen's.
        double k = 1.0;
        const double screenWidth = static_cast<double>(canvas()->width());
        const QRectF view = viewRect();
        if (options.scaleOverlays && view.width() > 0.0 && screenWidth > 0.0) {
            const double screenZoom = screenWidth / view.width();          // device px per frame unit
            const double exportZoom = target.width() / area.width();
            k = exportZoom / screenZoom;
        }
        QwtScaleMap ox, oy;
        ox.setScaleInterval(area.left(), area.right());
        ox.setPaintInterval(0.0, target.width() / k);
        oy.setScaleInterval(area.top(), area.bottom());
        oy.setPaintInterval(target.height() / k, 0.0);
        const QRectF overlayRect(0.0, 0.0, target.width() / k, target.height() / k);
        painter.translate(target.topLeft());
        painter.scale(k, k);
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (const QwtPlotItem* item : itemList()) {
            if (!item->isVisible() || item == placeholder_ || dynamic_cast<const ImageLayerItem*>(item)) continue;
            painter.save();
            item->draw(&painter, ox, oy, overlayRect);
            painter.restore();
        }
    }
    painter.restore();
    if (cancelled) return false;
    if (options.scaleBar) drawScaleBar(painter, *options.scaleBar, area, image, s);
    const QColor background = canvasBackground().color();
    if (options.colorBar) {
        const double barWidth = colorBarLayout(*options.colorBar, s).width();
        drawColorBar(painter, QRectF(image.right(), image.top(), barWidth, image.height()), *options.colorBar, s,
                     background);
    }
    if (options.axes) drawAxes(painter, exportAxes(*this, area, image.size(), s), image, inkFor(background), s);
    return true;
}

void CanvasView::clearImage() {
    setLayers({}, /*resetView=*/false);
}

QRectF CanvasView::layersBounds() const {
    QRectF bounds;
    for (const ImageLayerItem* item : layers_) {
        if (!item->isVisible() || !item->hasImage()) continue;
        bounds = bounds.isNull() ? item->boundingRect() : bounds.united(item->boundingRect());
    }
    return bounds;
}

void CanvasView::zoomToFit() {
    const QRectF bounds = layersBounds();
    if (bounds.isEmpty()) return;
    const QSize size = canvas()->size();
    if (size.width() < 2 || size.height() < 2) {   // not laid out yet: fit on first resize
        fitPending_ = true;
        return;
    }
    fitPending_ = false;

    // Data units per screen pixel: the larger of the two fits.
    const double perPixel = std::max(bounds.width() / static_cast<double>(size.width()),
                                     bounds.height() / static_cast<double>(size.height()));
    const double cx = bounds.center().x();
    const double cy = bounds.center().y();
    const double halfW = size.width() * perPixel / 2.0;
    const double halfH = size.height() * perPixel / 2.0;
    setView(cx - halfW, cx + halfW, cy - halfH, cy + halfH);
}

void CanvasView::setLivePanning(bool live) {
    livePanning_ = live;
    panner_->setEnabled(!live);
    if (!live && pan_) {
        pan_.reset();
        canvas()->unsetCursor();
    }
}

void CanvasView::setNavigationMode(NavigationMode mode) {
    const bool changed = mode != navigationMode_;
    navigationMode_ = mode;
    if (changed) emit navigationModeChanged(mode);
    if (mode != NavigationMode::RightDragZoom && dragZoom_) {
        dragZoom_.reset();
        canvas()->unsetCursor();
    }
    if (!isColorDragMode(mode)) cancelColorDrag();
}

void CanvasView::cancelColorDrag() {
    if (!colorDrag_) return;
    colorDrag_.reset();
    canvas()->unsetCursor();
    emit colorDragCancelled();
}

QRectF CanvasView::viewRect() const {
    const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
    const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
    return QRectF(QPointF(xs.lowerBound(), ys.lowerBound()), QPointF(xs.upperBound(), ys.upperBound()));
}

void CanvasView::setViewRect(const QRectF& rect) {
    if (!rect.isValid()) return;
    fitPending_ = false;
    setView(rect.left(), rect.right(), rect.top(), rect.bottom());
}

namespace {

/// Divides a frame-coordinate axis at round world values: the linear
/// engine divides the world interval, and the ticks are mapped back.
class WorldScaleEngine final : public QwtLinearScaleEngine {
public:
    WorldScaleEngine(double scale, double offset) : scale_(scale), offset_(offset) {}

    QwtScaleDiv divideScale(double x1, double x2, int maxMajorSteps, int maxMinorSteps,
                            double stepSize = 0.0) const override {
        double w1 = scale_ * x1 + offset_, w2 = scale_ * x2 + offset_;
        if (w1 > w2) std::swap(w1, w2);
        const QwtScaleDiv world = QwtLinearScaleEngine::divideScale(w1, w2, maxMajorSteps, maxMinorSteps,
                                                                    stepSize * std::abs(scale_));
        QList<double> ticks[QwtScaleDiv::NTickTypes];
        for (int type = 0; type < QwtScaleDiv::NTickTypes; ++type) {
            for (double w : world.ticks(type)) ticks[type].append((w - offset_) / scale_);
            std::sort(ticks[type].begin(), ticks[type].end());
        }
        return QwtScaleDiv(x1, x2, ticks);
    }

private:
    double scale_, offset_;
};

/// Labels frame-coordinate ticks with their world values.
class WorldScaleDraw final : public QwtScaleDraw {
public:
    WorldScaleDraw(double scale, double offset) : scale_(scale), offset_(offset) {}

    QwtText label(double value) const override {
        double w = scale_ * value + offset_;
        if (std::abs(w) < 1e-9 * std::abs(scale_)) w = 0.0;   // round-trip noise at a zero tick
        return QwtText(QLocale().toString(w, 'g', 10));
    }

private:
    double scale_, offset_;
};

} // namespace

void CanvasView::setAxesWorld(const std::optional<AxisWorld>& x, const std::optional<AxisWorld>& y) {
    const QRectF view = viewRect();
    const auto apply = [this](QwtAxisId axis, const std::optional<AxisWorld>& world, const QString& pixels) {
        if (world && world->scale != 0.0 && std::isfinite(world->scale) && std::isfinite(world->offset)) {
            setAxisScaleEngine(axis, new WorldScaleEngine(world->scale, world->offset));
            setAxisScaleDraw(axis, new WorldScaleDraw(world->scale, world->offset));
            setAxisTitle(axis, world->title);
        } else {
            setAxisScaleEngine(axis, new QwtLinearScaleEngine);
            setAxisScaleDraw(axis, new QwtScaleDraw);
            setAxisTitle(axis, pixels);
        }
    };
    apply(QwtAxis::XBottom, x, tr("x [px]"));
    apply(QwtAxis::YLeft, y, tr("y [px]"));
    setView(view.left(), view.right(), view.top(), view.bottom());   // re-divide with the new engines
}

void CanvasView::setView(double xMin, double xMax, double yMin, double yMax, bool deferred) {
    setAxisScale(QwtAxis::XBottom, xMin, xMax);
    setAxisScale(QwtAxis::YLeft, yMin, yMax);
    emit viewChanged();
    if (!deferred) {
        replot();
        return;
    }
    if (replotQueued_) return;
    replotQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        replotQueued_ = false;
        replot();
    });
}

void CanvasView::zoomAt(QPointF canvasPos, double factor) {
    const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
    const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
    const double px = invTransform(QwtAxis::XBottom, canvasPos.x());
    const double py = invTransform(QwtAxis::YLeft, canvasPos.y());
    // Keep the data point under the cursor fixed.
    setView(px - (px - xs.lowerBound()) * factor, px + (xs.upperBound() - px) * factor,
            py - (py - ys.lowerBound()) * factor, py + (ys.upperBound() - py) * factor);
}

void CanvasView::keepSquarePixels(QSize oldSize, QSize newSize) {
    if (fitPending_) {
        zoomToFit();
        return;
    }
    if (oldSize.width() < 2 || newSize.width() < 2 || newSize.height() < 2) return;
    // Keep the centre and the current data-units-per-pixel when resizing.
    const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
    const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
    const double perPixel = (xs.upperBound() - xs.lowerBound()) / oldSize.width();
    const double cx = (xs.lowerBound() + xs.upperBound()) / 2.0;
    const double cy = (ys.lowerBound() + ys.upperBound()) / 2.0;
    const double halfW = newSize.width() * perPixel / 2.0;
    const double halfH = newSize.height() * perPixel / 2.0;
    setView(cx - halfW, cx + halfW, cy - halfH, cy + halfH);
}

bool CanvasView::eventFilter(QObject* watched, QEvent* event) {
    if (watched != canvas()) return QwtPlot::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        boxJustZoomed_ = false;
        if (roiDrag_ || toolDrag_ || boxPress_ || colorDrag_) return true;   // another button during a drag
        if (boxTool() && mouse->button() == Qt::LeftButton && !pan_ && !dragZoom_) {
            boxPress_ = mouse->position();
            return true;
        }
        if (!pan_ && !dragZoom_) {
            // Plugin tools: the active one first; others after Shift+drag (ROIs).
            const CanvasMouseEvent e = mouseEvent(mouse);
            const bool shift = mouse->modifiers() & Qt::ShiftModifier;
            std::vector<CanvasTool*> order;
            if (activeTool_) order.push_back(activeTool_);
            if (!(shift && mouse->button() == Qt::LeftButton))
                for (auto it = tools_.rbegin(); it != tools_.rend(); ++it)
                    if (*it && *it != activeTool_) order.push_back(*it);
            for (CanvasTool* tool : order) {
                if (tool->mousePress(e)) {
                    toolDrag_ = tool;
                    toolDragButton_ = mouse->button();
                    return true;
                }
            }
        }
        if (mouse->button() == Qt::LeftButton && !pan_ && !dragZoom_) {
            const QPointF pos = mouse->position();
            RoiHit hit;
            if (roiDrawing_ && (roiTool_ || (mouse->modifiers() & Qt::ShiftModifier))) {
                hit.handle = RoiHandle::New;
                hit.roi.source = fv::kRoiSource;
                hit.roi.style = fv::roiStyle(regions_->regions());
                const QPointF p = toFrame(pos);
                hit.roi.shape = roiShape_;
                hit.roi.cx = p.x();
                hit.roi.cy = p.y();
                hit.roi.xMin = hit.roi.xMax = p.x();
                hit.roi.yMin = hit.roi.yMax = p.y();
            } else {
                hit = roiHitTest(pos);
            }
            if (hit.handle != RoiHandle::None) {
                if (hit.handle != RoiHandle::New) setSelectedRoi(hit.roi.name, /*notify=*/true);
                roiDrag_ = RoiDrag{hit.handle, hit.roi, hit.roi, toFrame(pos), pos};
                canvas()->setCursor(roiCursor(static_cast<int>(hit.handle)));
                return true;
            }
        }
        if (mouse->button() == Qt::LeftButton) leftPress_ = mouse->position();
        if (livePanning_ && mouse->button() == Qt::LeftButton && !dragZoom_) {
            const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
            const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
            pan_ = Pan{mouse->position(),   canvasMap(QwtAxis::XBottom), canvasMap(QwtAxis::YLeft),
                       xs.lowerBound(),     xs.upperBound(),            ys.lowerBound(),
                       ys.upperBound()};
            canvas()->setCursor(Qt::ClosedHandCursor);
            return true;
        }
        if (isColorDragMode(navigationMode_) && mouse->button() == Qt::RightButton && !pan_) {
            ColorDrag drag;
            drag.lastPos = mouse->position();
            colorDrag_ = drag;
            canvas()->setCursor(Qt::SizeAllCursor);
            emit colorDragStarted(toFrame(mouse->position()));
            return true;
        }
        if (navigationMode_ != NavigationMode::RightDragZoom || mouse->button() != Qt::RightButton || pan_) break;
        const QwtScaleDiv& xs = axisScaleDiv(QwtAxis::XBottom);
        const QwtScaleDiv& ys = axisScaleDiv(QwtAxis::YLeft);
        const QPointF pos = mouse->position();
        dragZoom_ = DragZoom{pos,
                             {invTransform(QwtAxis::XBottom, pos.x()), invTransform(QwtAxis::YLeft, pos.y())},
                             xs.lowerBound(), xs.upperBound(), ys.lowerBound(), ys.upperBound()};
        canvas()->setCursor(Qt::SizeAllCursor);
        return true;
    }
    case QEvent::MouseMove: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const QPointF pos = mouse->position();
        if (toolDrag_) {
            const CanvasMouseEvent e = mouseEvent(mouse);
            toolDrag_->mouseMove(e);
            emit cursorMoved(e.frame);
            return true;
        }
        if (roiDrag_) {
            const QPointF p = toFrame(pos);
            fv::Region r = roiDrag_->original;
            switch (roiDrag_->handle) {
            case RoiHandle::New: {
                const QPointF a = roiDrag_->pressFrame;
                if (r.shape == fv::RegionShape::Circle) {   // from the centre
                    r.cx = a.x();
                    r.cy = a.y();
                    r.rx = r.ry = std::hypot(p.x() - a.x(), p.y() - a.y());
                } else if (r.shape == fv::RegionShape::Ellipse) {   // its bounding box
                    r.cx = 0.5 * (a.x() + p.x());
                    r.cy = 0.5 * (a.y() + p.y());
                    r.rx = 0.5 * std::abs(p.x() - a.x());
                    r.ry = 0.5 * std::abs(p.y() - a.y());
                    r.angle = 0.0;
                } else {
                    r.xMin = a.x();
                    r.xMax = p.x();
                    r.yMin = a.y();
                    r.yMax = p.y();
                }
                break;
            }
            case RoiHandle::Move: {   // whole-pixel steps
                const double dx = std::round(p.x() - roiDrag_->pressFrame.x());
                const double dy = std::round(p.y() - roiDrag_->pressFrame.y());
                r.xMin += dx;
                r.xMax += dx;
                r.yMin += dy;
                r.yMax += dy;
                r.cx += dx;
                r.cy += dy;
                break;
            }
            case RoiHandle::Radius: r.rx = r.ry = std::hypot(p.x() - r.cx, p.y() - r.cy); break;
            case RoiHandle::MajorAxis: {   // drag the axis end: length and turn
                r.rx = std::hypot(p.x() - r.cx, p.y() - r.cy);
                if (r.rx > 0.0) {
                    double angle = std::atan2(p.y() - r.cy, p.x() - r.cx) * 180.0 / 3.14159265358979323846;
                    // The handle grabbed may be either end of the axis.
                    const auto ends = RegionOverlayItem::roiHandles(roiDrag_->original);
                    const QPointF g0(ends[0].first, ends[0].second), g1(ends[1].first, ends[1].second);
                    const QPointF f = roiDrag_->pressFrame;
                    if (std::hypot(f.x() - g1.x(), f.y() - g1.y()) < std::hypot(f.x() - g0.x(), f.y() - g0.y()))
                        angle += 180.0;
                    r.angle = std::remainder(angle, 360.0);
                    if (r.angle < 0.0) r.angle += 360.0;
                }
                break;
            }
            case RoiHandle::MinorAxis: {   // across the axis only: the angle stays
                const double t = r.angle * 3.14159265358979323846 / 180.0;
                r.ry = std::abs(-std::sin(t) * (p.x() - r.cx) + std::cos(t) * (p.y() - r.cy));
                break;
            }
            case RoiHandle::Left: r.xMin = p.x(); break;
            case RoiHandle::Right: r.xMax = p.x(); break;
            case RoiHandle::Bottom: r.yMin = p.y(); break;
            case RoiHandle::Top: r.yMax = p.y(); break;
            case RoiHandle::BottomLeft: r.xMin = p.x(); r.yMin = p.y(); break;
            case RoiHandle::BottomRight: r.xMax = p.x(); r.yMin = p.y(); break;
            case RoiHandle::TopLeft: r.xMin = p.x(); r.yMax = p.y(); break;
            case RoiHandle::TopRight: r.xMax = p.x(); r.yMax = p.y(); break;
            case RoiHandle::None: break;
            }
            roiDrag_->current = fv::snappedToPixels(r);   // orders the edges if dragged past each other
            showEditedRoi(roiDrag_->current);
            emit roiEditing(roiDrag_->current);
            emit cursorMoved(p);
            return true;
        }
        if (boxPress_) {
            if (!box_) box_ = new QRubberBand(QRubberBand::Rectangle, canvas());
            box_->setGeometry(QRectF(*boxPress_, pos).normalized().toRect());
            box_->show();
            emit cursorMoved(QPointF(invTransform(QwtAxis::XBottom, pos.x()), invTransform(QwtAxis::YLeft, pos.y())));
            return true;
        }
        if (boxTool()) {   // keep the cross while hovering
            emit cursorMoved(QPointF(invTransform(QwtAxis::XBottom, pos.x()), invTransform(QwtAxis::YLeft, pos.y())));
            return true;
        }
        if (colorDrag_) {
            // Full width: bias + 1; full height upwards: contrast × 10.
            const double slow = (mouse->modifiers() & Qt::ShiftModifier) ? 0.1 : 1.0;
            const QPointF d = pos - colorDrag_->lastPos;
            colorDrag_->lastPos = pos;
            colorDrag_->bias += slow * d.x() / std::max(1, canvas()->width());
            colorDrag_->logContrast -= slow * d.y() / std::max(1, canvas()->height());
            emit colorDragged(colorDrag_->bias, std::pow(10.0, colorDrag_->logContrast));
            emit cursorMoved(QPointF(invTransform(QwtAxis::XBottom, pos.x()), invTransform(QwtAxis::YLeft, pos.y())));
            return true;
        }
        if (!pan_ && !dragZoom_ && !(mouse->buttons() & Qt::LeftButton)) {   // hover feedback
            const bool shift = mouse->modifiers() & Qt::ShiftModifier;
            std::optional<Qt::CursorShape> toolCursor;
            if (!shift) {
                const CanvasMouseEvent e = mouseEvent(mouse);
                if (activeTool_) toolCursor = activeTool_->hoverCursor(e);
                for (auto it = tools_.rbegin(); it != tools_.rend() && !toolCursor; ++it)
                    if (*it && *it != activeTool_) toolCursor = (*it)->hoverCursor(e);
            }
            const RoiHandle h = roiDrawing_ && (roiTool_ || shift) ? RoiHandle::New : roiHitTest(pos).handle;
            if (toolCursor) canvas()->setCursor(*toolCursor);
            else if (h != RoiHandle::None) canvas()->setCursor(roiCursor(static_cast<int>(h)));
            else canvas()->unsetCursor();
        }
        if (pan_) {
            // Data offset between press and now, measured with the press-time
            // mapping so it does not drift as the view moves.
            const double dx = pan_->xMap.invTransform(pos.x()) - pan_->xMap.invTransform(pan_->pressPos.x());
            const double dy = pan_->yMap.invTransform(pos.y()) - pan_->yMap.invTransform(pan_->pressPos.y());
            setView(pan_->xMin - dx, pan_->xMax - dx, pan_->yMin - dy, pan_->yMax - dy, /*deferred=*/true);
            // The data point under the cursor stays the one under it at press.
            emit cursorMoved(QPointF(pan_->xMap.invTransform(pan_->pressPos.x()),
                                     pan_->yMap.invTransform(pan_->pressPos.y())));
            return true;
        }
        if (dragZoom_) {
            // Zoom relative to the view at press time, so the result depends
            // only on the total drag: right or up zooms in, left or down out.
            const QPointF d = pos - dragZoom_->pressPos;
            const double f = std::exp(-(d.x() - d.y()) / kDragPixelsPerE);
            const QPointF a = dragZoom_->anchor;
            setView(a.x() - (a.x() - dragZoom_->xMin) * f, a.x() + (dragZoom_->xMax - a.x()) * f,
                    a.y() - (a.y() - dragZoom_->yMin) * f, a.y() + (dragZoom_->yMax - a.y()) * f,
                    /*deferred=*/true);
        }
        emit cursorMoved(QPointF(invTransform(QwtAxis::XBottom, pos.x()),
                                 invTransform(QwtAxis::YLeft, pos.y())));
        if (dragZoom_) return true;
        break;
    }
    case QEvent::MouseButtonRelease: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (toolDrag_) {
            if (mouse->button() != toolDragButton_) return true;
            QPointer<CanvasTool> tool = toolDrag_;
            toolDrag_.clear();
            tool->mouseRelease(mouseEvent(mouse));
            if (tool) canvas()->setCursor(tool == activeTool_ ? Qt::CrossCursor : Qt::ArrowCursor);
            return true;
        }
        if (boxPress_) {
            if (mouse->button() != Qt::LeftButton) return true;
            const QRectF box = QRectF(*boxPress_, mouse->position()).normalized();
            const bool small = box.width() < kBoxMinPixels && box.height() < kBoxMinPixels;
            if (boxLevelsTool_) {
                setBoxLevelsTool(false);   // one-shot
                boxJustZoomed_ = true;
                if (!small) emit boxPicked(QRectF(toFrame(box.topLeft()), toFrame(box.bottomRight())).normalized());
                return true;
            }
            setBoxZoomTool(false);   // one-shot
            boxJustZoomed_ = true;
            if (small)
                zoomAt(box.center(), kBoxClickZoom);   // a click zooms in about it
            else
                zoomToBox(box);
            return true;
        }
        if (roiDrag_) {
            if (mouse->button() != Qt::LeftButton) return true;
            const RoiDrag drag = *roiDrag_;
            roiDrag_.reset();
            canvas()->setCursor(roiTool_ ? Qt::CrossCursor : Qt::ArrowCursor);
            const bool moved = (mouse->position() - drag.pressPos).manhattanLength() >= kRoiMinDragPixels;
            if (drag.handle == RoiHandle::New) {
                if (!moved) {   // a click: no ROI; drop the placeholder
                    std::vector<fv::Region> regions = regions_->regions();
                    regions.erase(std::remove_if(regions.begin(), regions.end(),
                                                 [](const fv::Region& r) {
                                                     return r.source == fv::kRoiSource && r.name.empty();
                                                 }),
                                  regions.end());
                    regions_->setRegions(std::move(regions));
                    replot();
                    return true;
                }
                setRoiTool(false);
            } else if (!moved) {
                return true;   // a click on an edge: selection only
            }
            emit roiEdited(drag.current);
            return true;
        }
        if (mouse->button() == Qt::LeftButton && leftPress_) {
            // A click is a press and release within a few pixels.
            const QPointF press = *leftPress_;
            leftPress_.reset();
            if ((mouse->position() - press).manhattanLength() <= 4.0) {
                const double fx = pan_ ? pan_->xMap.invTransform(press.x()) : invTransform(QwtAxis::XBottom, press.x());
                const double fy = pan_ ? pan_->yMap.invTransform(press.y()) : invTransform(QwtAxis::YLeft, press.y());
                setSelectedRoi(roiAt(QPointF(fx, fy)), /*notify=*/true);   // a click selects an ROI, or none
                emit clicked(QPointF(fx, fy));
            }
        }
        if (pan_ && mouse->button() == Qt::LeftButton) {
            pan_.reset();
            canvas()->unsetCursor();
            return true;
        }
        if (dragZoom_ && mouse->button() == Qt::RightButton) {
            dragZoom_.reset();
            canvas()->unsetCursor();
            return true;
        }
        if (colorDrag_) {
            if (mouse->button() != Qt::RightButton) return true;
            colorDrag_.reset();
            canvas()->unsetCursor();
            emit colorDragFinished();
            return true;
        }
        break;
    }
    case QEvent::ContextMenu:
        // The right button belongs to the mode.
        if (navigationMode_ == NavigationMode::RightDragZoom || isColorDragMode(navigationMode_)) return true;
        break;
    case QEvent::Leave:
        emit cursorLeft();
        break;
    case QEvent::KeyPress: {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape && colorDrag_) {
            cancelColorDrag();
            return true;
        }
        if (key->key() == Qt::Key_Escape && boxTool()) {
            setBoxZoomTool(false);
            setBoxLevelsTool(false);
            return true;
        }
        if (key->key() == Qt::Key_Escape && toolDrag_) {
            QPointer<CanvasTool> tool = toolDrag_;
            toolDrag_.clear();
            tool->cancelDrag();
            return true;
        }
        if (key->key() == Qt::Key_Escape && activeTool_ && !roiDrag_) {
            setActiveTool(nullptr);
            return true;
        }
        if (!roiDrag_ && !toolDrag_) {
            if (activeTool_ && activeTool_->keyPress(key)) return true;
            for (auto it = tools_.rbegin(); it != tools_.rend(); ++it)
                if (*it && *it != activeTool_ && (*it)->keyPress(key)) return true;
        }
        if (key->key() == Qt::Key_Escape) {
            if (roiDrag_) {   // put the ROI back as it was
                const RoiDrag drag = *roiDrag_;
                roiDrag_.reset();
                if (drag.handle == RoiHandle::New) {
                    std::vector<fv::Region> regions = regions_->regions();
                    regions.erase(std::remove_if(regions.begin(), regions.end(),
                                                 [](const fv::Region& r) {
                                                     return r.source == fv::kRoiSource && r.name.empty();
                                                 }),
                                  regions.end());
                    regions_->setRegions(std::move(regions));
                    replot();
                } else {
                    showEditedRoi(drag.original);
                }
            }
            setRoiTool(false);
            canvas()->unsetCursor();
            return true;
        }
        if ((key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) && !roiDrag_ &&
            !regions_->selected().empty()) {
            emit roiDeleteRequested(QString::fromStdString(regions_->selected()));
            return true;
        }
        break;
    }
    case QEvent::Wheel: {
        if (pan_ || dragZoom_ || boxPress_ || roiDrag_ || toolDrag_ || colorDrag_) return true;   // a drag owns the view until release
        auto* wheel = static_cast<QWheelEvent*>(event);
        const double notches = wheel->angleDelta().y() / 120.0;
        if (notches != 0.0) zoomAt(wheel->position(), std::pow(kWheelStep, notches));
        return true;
    }
    case QEvent::MouseButtonDblClick:
        if (isColorDragMode(navigationMode_) && static_cast<QMouseEvent*>(event)->button() == Qt::RightButton) {
            emit colorResetRequested();
            return true;
        }
        if (boxTool() || boxJustZoomed_) {   // the first click already zoomed or picked
            boxJustZoomed_ = false;
            return true;
        }
        zoomToFit();
        return true;
    case QEvent::Resize: {
        auto* resize = static_cast<QResizeEvent*>(event);
        keepSquarePixels(resize->oldSize(), resize->size());
        break;
    }
    default:
        break;
    }
    return QwtPlot::eventFilter(watched, event);
}

} // namespace fv::ui
