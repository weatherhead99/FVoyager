#include "FitRange.h"

#include <QColor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPen>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_marker.h>
#include <qwt_plot_zoneitem.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>

namespace fv::plugins::histogram {

namespace {
constexpr int kGrabPixels = 5;   // how near an edge a press grabs it
const QColor kRangeColour(120, 230, 120);
} // namespace

RangeOverlay::RangeOverlay(QwtPlot* plot) : QObject(plot), plot_(plot), canvas_(plot->canvas()) {
    zone_ = new QwtPlotZoneItem;
    zone_->setOrientation(Qt::Vertical);   // a band between two x values
    zone_->setBrush(QColor(kRangeColour.red(), kRangeColour.green(), kRangeColour.blue(), 40));
    zone_->setPen(QPen(Qt::NoPen));
    zone_->setZ(1.0);   // under the curves
    zone_->attach(plot_);
    for (QwtPlotMarker*& m : edges_) {
        m = new QwtPlotMarker;
        m->setLineStyle(QwtPlotMarker::VLine);
        m->setLinePen(kRangeColour, 1.0);
        m->attach(plot_);
    }
    first_ = new QwtPlotMarker;
    first_->setLineStyle(QwtPlotMarker::VLine);
    first_->setLinePen(kRangeColour, 1.0, Qt::DashLine);
    first_->attach(plot_);
    plot_->canvas()->setMouseTracking(true);
    canvas_->installEventFilter(this);
    update();
}

void RangeOverlay::setRange(const std::optional<FitRangeValue>& range) {
    range_ = range;
    update();
}

void RangeOverlay::setPicking(bool picking) {
    if (picking == picking_) return;
    picking_ = picking;
    firstClick_.reset();
    dragging_ = -1;
    if (picking) {
        plot_->canvas()->setCursor(Qt::CrossCursor);
        plot_->canvas()->setFocus();   // for Escape
    } else {
        plot_->canvas()->unsetCursor();
    }
    update();
    plot_->replot();
}

double RangeOverlay::toX(double pixel) const { return plot_->canvasMap(QwtAxis::XBottom).invTransform(pixel); }
double RangeOverlay::toPixel(double x) const { return plot_->canvasMap(QwtAxis::XBottom).transform(x); }

int RangeOverlay::edgeAt(double pixel) const {
    if (!range_) return -1;
    const double d0 = std::abs(toPixel(range_->first) - pixel);
    const double d1 = std::abs(toPixel(range_->second) - pixel);
    if (std::min(d0, d1) > kGrabPixels) return -1;
    return d0 <= d1 ? 0 : 1;
}

void RangeOverlay::update() {
    const bool shown = range_.has_value();
    if (shown) {
        zone_->setInterval(range_->first, range_->second);
        edges_[0]->setXValue(range_->first);
        edges_[1]->setXValue(range_->second);
    }
    zone_->setVisible(shown);
    for (QwtPlotMarker* m : edges_) m->setVisible(shown);
    first_->setVisible(picking_ && firstClick_.has_value());
    if (firstClick_) first_->setXValue(*firstClick_);
}

bool RangeOverlay::eventFilter(QObject* watched, QEvent* event) {
    if (watched != canvas_) return false;
    switch (event->type()) {
    case QEvent::KeyPress:
        if (picking_ && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            setPicking(false);
            emit pickCancelled();
            return true;
        }
        return false;
    case QEvent::MouseButtonPress: {
        auto* e = static_cast<QMouseEvent*>(event);
        if (picking_) {
            if (e->button() == Qt::RightButton) {
                setPicking(false);
                emit pickCancelled();
                return true;
            }
            if (e->button() != Qt::LeftButton) return true;
            const double x = toX(e->position().x());
            if (!firstClick_) {
                firstClick_ = x;
                update();
                plot_->replot();
                return true;
            }
            const double a = *firstClick_;
            setPicking(false);
            if (a != x) {
                range_ = FitRangeValue{std::min(a, x), std::max(a, x)};
                update();
                plot_->replot();
                emit rangeChosen(range_->first, range_->second);
            }
            return true;
        }
        if (e->button() == Qt::LeftButton) {
            dragging_ = edgeAt(e->position().x());
            return dragging_ >= 0;   // otherwise the navigator scrolls
        }
        return false;
    }
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
        if (picking_) return true;
        if (dragging_ >= 0 && event->type() == QEvent::MouseButtonRelease) {
            dragging_ = -1;
            if (range_) emit rangeChosen(range_->first, range_->second);
            return true;
        }
        return false;
    case QEvent::MouseMove: {
        auto* e = static_cast<QMouseEvent*>(event);
        if (dragging_ >= 0 && range_) {
            double x = toX(e->position().x());
            // An edge dragged past the other one swaps with it.
            if (dragging_ == 0) {
                range_->first = x;
            } else {
                range_->second = x;
            }
            if (range_->first > range_->second) {
                std::swap(range_->first, range_->second);
                dragging_ = 1 - dragging_;
            }
            update();
            plot_->replot();
            return true;
        }
        if (!picking_ && e->buttons() == Qt::NoButton) {
            if (edgeAt(e->position().x()) >= 0) plot_->canvas()->setCursor(Qt::SizeHorCursor);
            else plot_->canvas()->unsetCursor();
        }
        return picking_;
    }
    default:
        return false;
    }
}

} // namespace fv::plugins::histogram
