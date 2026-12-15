#include "fv/ui/CanvasView.h"

#include "fv/ui/ImageLayerItem.h"
#include "fv/ui/RegionOverlayItem.h"

#include <QMouseEvent>
#include <QResizeEvent>
#include <QTimer>
#include <QWheelEvent>
#include <qwt_plot_canvas.h>
#include <qwt_plot_panner.h>
#include <qwt_plot_textlabel.h>
#include <qwt_scale_div.h>
#include <qwt_text.h>

#include <cmath>
#include <utility>

namespace fv::ui {

namespace {
constexpr double kWheelStep = 0.85;   // view span factor per wheel notch
constexpr double kDragPixelsPerE = 150.0;   // right-drag distance that zooms by a factor e
} // namespace

CanvasView::CanvasView(QWidget* parent) : QwtPlot(parent) {
    setCanvasBackground(Qt::black);
    setAxisTitle(QwtAxis::XBottom, tr("x [px]"));
    setAxisTitle(QwtAxis::YLeft, tr("y [px]"));
    setAxisScale(QwtAxis::XBottom, -0.5, 1023.5);
    setAxisScale(QwtAxis::YLeft, -0.5, 1023.5);

    regions_ = new RegionOverlayItem;
    regions_->attach(this);

    QwtText text(tr("No image loaded — File ▸ Open, or drop a FITS file here"));
    text.setColor(Qt::gray);
    placeholder_ = new QwtPlotTextLabel;
    placeholder_->setText(text);
    placeholder_->attach(this);

    // Snapshot panner for when live panning is off. Our filter is installed
    // after it, so it sees events first and swallows left-drags when live.
    panner_ = new QwtPlotPanner(canvas());   // owned by the canvas
    panner_->setEnabled(!livePanning_);

    canvas()->setMouseTracking(true);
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
        item->setImage(layers[i].image);
        item->setPlacement(layers[i].toFrame, layers[i].clip);
        item->setVisible(layers[i].visible);
    }

    if (layers.empty()) {
        placeholder_->attach(this);
    } else {
        placeholder_->detach();
    }
    if (resetView) {
        zoomToFit();
    } else {
        replot();
    }
}

void CanvasView::setRegions(std::vector<fv::Region> regions) {
    regions_->setRegions(std::move(regions));
    replot();
}

void CanvasView::clearImage() {
    setLayers({}, /*resetView=*/false);
}

QRectF CanvasView::layersBounds() const {
    QRectF bounds;
    for (const ImageLayerItem* item : layers_) {
        if (!item->isVisible() || item->image().isNull()) continue;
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
    navigationMode_ = mode;
    if (mode != NavigationMode::RightDragZoom && dragZoom_) {
        dragZoom_.reset();
        canvas()->unsetCursor();
    }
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

void CanvasView::setView(double xMin, double xMax, double yMin, double yMax, bool deferred) {
    setAxisScale(QwtAxis::XBottom, xMin, xMax);
    setAxisScale(QwtAxis::YLeft, yMin, yMax);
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
        const QPointF pos = static_cast<QMouseEvent*>(event)->position();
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
        if (mouse->button() == Qt::LeftButton && leftPress_) {
            // A click is a press and release within a few pixels.
            const QPointF press = *leftPress_;
            leftPress_.reset();
            if ((mouse->position() - press).manhattanLength() <= 4.0) {
                const double fx = pan_ ? pan_->xMap.invTransform(press.x()) : invTransform(QwtAxis::XBottom, press.x());
                const double fy = pan_ ? pan_->yMap.invTransform(press.y()) : invTransform(QwtAxis::YLeft, press.y());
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
        break;
    }
    case QEvent::ContextMenu:
        if (navigationMode_ == NavigationMode::RightDragZoom) return true;   // right button belongs to zoom
        break;
    case QEvent::Leave:
        emit cursorLeft();
        break;
    case QEvent::Wheel: {
        if (pan_ || dragZoom_) return true;   // a drag owns the view until release
        auto* wheel = static_cast<QWheelEvent*>(event);
        const double notches = wheel->angleDelta().y() / 120.0;
        if (notches != 0.0) zoomAt(wheel->position(), std::pow(kWheelStep, notches));
        return true;
    }
    case QEvent::MouseButtonDblClick:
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
