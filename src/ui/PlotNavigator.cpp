#include "fv/ui/PlotNavigator.h"

#include <QAction>
#include <QActionGroup>
#include <QEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QRubberBand>
#include <QSettings>
#include <QWheelEvent>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>

#include <algorithm>
#include <cmath>

namespace fv::ui {

namespace {

constexpr double kClickSlopPixels = 3.0;   // a press moving less than this is a click
constexpr double kZoomPerPixel = 0.01;     // exp(pixels × this) = zoom factor, as on the levels histogram
constexpr double kWheelStep = 0.85;        // of the range shown, per wheel notch: as on the image
const char* const kModeKey = "plots/navigation";

QList<PlotNavigator*>& instances() {
    static QList<PlotNavigator*> list;
    return list;
}

PlotNavigator::Mode& currentMode() {
    static PlotNavigator::Mode mode = QSettings().value(kModeKey).toString() == QLatin1String("rubberband")
                                          ? PlotNavigator::Mode::RubberBand
                                          : PlotNavigator::Mode::Drag;
    return mode;
}

} // namespace

PlotNavigator::PlotNavigator(QwtPlot* plot) : QObject(plot), plot_(plot), canvas_(plot->canvas()) {
    canvas_->installEventFilter(this);
    instances().append(this);
    updateToolTip();
}

PlotNavigator::~PlotNavigator() { instances().removeAll(this); }

PlotNavigator::Mode PlotNavigator::mode() { return currentMode(); }

void PlotNavigator::setMode(Mode mode) {
    if (mode == currentMode()) return;
    currentMode() = mode;
    QSettings().setValue(kModeKey, mode == Mode::RubberBand ? "rubberband" : "drag");
    for (PlotNavigator* n : instances()) n->updateToolTip();
}

void PlotNavigator::updateToolTip() {
    plot_->canvas()->setToolTip(
        mode() == Mode::Drag
            ? tr("Wheel to zoom (Ctrl: only x, Shift: only y), or right-drag (right/up: in); left-drag to scroll; "
                 "double-click to see everything. "
                 "Right-click for Reset Zoom and rubber-band zooming.")
            : tr("Drag a box to zoom into it, or use the wheel (Ctrl: only x, Shift: only y); right-drag to scroll; double-click to see everything. "
                 "Right-click for Zoom Back, Reset Zoom and drag zooming."));
}

void PlotNavigator::reset() {
    plot_->setAxisAutoScale(QwtAxis::XBottom);
    plot_->setAxisAutoScale(QwtAxis::YLeft);
    zoomed_ = false;
    history_.clear();
    plot_->replot();
    emit rangeChanged();
}

void PlotNavigator::setRange(double x1, double x2, double y1, double y2) {
    if (!std::isfinite(x1) || !std::isfinite(x2) || !std::isfinite(y1) || !std::isfinite(y2) || x1 == x2 || y1 == y2)
        return;
    plot_->setAxisScale(QwtAxis::XBottom, x1, x2);
    plot_->setAxisScale(QwtAxis::YLeft, y1, y2);
    zoomed_ = true;
    plot_->replot();
    emit rangeChanged();
}

void PlotNavigator::apply(QPointF pos) {
    const double dx = pos.x() - press_.x();
    const double dy = pos.y() - press_.y();
    double x1 = xMap_.p1(), x2 = xMap_.p2(), y1 = yMap_.p1(), y2 = yMap_.p2();
    if (drag_ == Drag::Zoom) {
        const double fx = std::exp(-dx * kZoomPerPixel);   // drag right → zoom in
        const double fy = std::exp(dy * kZoomPerPixel);    // drag up (dy < 0) → zoom in
        x1 = press_.x() + (x1 - press_.x()) * fx;
        x2 = press_.x() + (x2 - press_.x()) * fx;
        y1 = press_.y() + (y1 - press_.y()) * fy;
        y2 = press_.y() + (y2 - press_.y()) * fy;
    } else {   // the content follows the pointer
        x1 -= dx;
        x2 -= dx;
        y1 -= dy;
        y2 -= dy;
    }
    // Pixel intervals through the maps taken at the press, so log axes work.
    setRange(xMap_.invTransform(x1), xMap_.invTransform(x2), yMap_.invTransform(y1), yMap_.invTransform(y2));
}

void PlotNavigator::zoomAt(QPointF pos, double xFactor, double yFactor) {
    const QwtScaleMap xm = plot_->canvasMap(QwtAxis::XBottom);
    const QwtScaleMap ym = plot_->canvasMap(QwtAxis::YLeft);
    const auto x = [&](double pixel) { return xm.invTransform(pos.x() + (pixel - pos.x()) * xFactor); };
    const auto y = [&](double pixel) { return ym.invTransform(pos.y() + (pixel - pos.y()) * yFactor); };
    setRange(x(xm.p1()), x(xm.p2()), y(ym.p1()), y(ym.p2()));
}

void PlotNavigator::zoomToBand(const QRectF& band) {
    const QwtScaleMap xm = plot_->canvasMap(QwtAxis::XBottom);
    const QwtScaleMap ym = plot_->canvasMap(QwtAxis::YLeft);
    history_.push_back({xm.s1(), xm.s2(), ym.s1(), ym.s2(), zoomed_});
    // A box thinner than the click slop zooms only the other axis.
    double x1 = xm.s1(), x2 = xm.s2(), y1 = ym.s1(), y2 = ym.s2();
    if (band.width() >= kClickSlopPixels) {
        x1 = xm.invTransform(band.left());
        x2 = xm.invTransform(band.right());
    }
    if (band.height() >= kClickSlopPixels) {
        y1 = ym.invTransform(band.bottom());   // screen y grows downwards
        y2 = ym.invTransform(band.top());
    }
    setRange(std::min(x1, x2), std::max(x1, x2), std::min(y1, y2), std::max(y1, y2));
}

void PlotNavigator::zoomBack() {
    if (history_.empty()) return;
    const Range r = history_.back();
    history_.pop_back();
    if (!r.zoomed) {
        reset();
        return;
    }
    setRange(r.x1, r.x2, r.y1, r.y2);
}

void PlotNavigator::showMenu(const QPoint& globalPos) {
    QMenu menu(plot_);
    if (mode() == Mode::RubberBand)
        menu.addAction(tr("Zoom Back"), this, &PlotNavigator::zoomBack)->setEnabled(!history_.empty());
    menu.addAction(tr("Reset Zoom"), this, &PlotNavigator::reset)->setEnabled(zoomed_);
    menu.addSeparator();
    auto* group = new QActionGroup(&menu);
    QAction* drag = menu.addAction(tr("Drag to Zoom"), [] { setMode(Mode::Drag); });
    drag->setToolTip(tr("Right-drag zooms, left-drag scrolls"));
    QAction* band = menu.addAction(tr("Rubber-Band Zoom"), [] { setMode(Mode::RubberBand); });
    band->setToolTip(tr("Left-drag a box to zoom into it, right-drag scrolls"));
    for (QAction* a : {drag, band}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    (mode() == Mode::Drag ? drag : band)->setChecked(true);
    menu.setToolTipsVisible(true);
    if (!menuActions_.isEmpty()) {
        menu.addSeparator();
        menu.addActions(menuActions_);
    }
    menu.exec(globalPos);
}

bool PlotNavigator::eventFilter(QObject* watched, QEvent* event) {
    if (watched != canvas_) return QObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (drag_ != Drag::None) return true;   // a second button during a drag
        const bool right = mouse->button() == Qt::RightButton;
        if (!right && mouse->button() != Qt::LeftButton) break;
        if (mode() == Mode::Drag) drag_ = right ? Drag::Zoom : Drag::Pan;
        else drag_ = right ? Drag::Pan : Drag::Band;
        button_ = mouse->button();
        moved_ = false;
        press_ = mouse->position();
        xMap_ = plot_->canvasMap(QwtAxis::XBottom);
        yMap_ = plot_->canvasMap(QwtAxis::YLeft);
        return true;
    }
    case QEvent::MouseMove: {
        if (drag_ == Drag::None) break;   // hover: others may track it
        auto* mouse = static_cast<QMouseEvent*>(event);
        const QPointF d = mouse->position() - press_;
        if (!moved_ && std::abs(d.x()) < kClickSlopPixels && std::abs(d.y()) < kClickSlopPixels) return true;
        if (!moved_ && drag_ != Drag::Band)
            plot_->canvas()->setCursor(drag_ == Drag::Pan ? Qt::ClosedHandCursor : Qt::SizeAllCursor);
        moved_ = true;
        if (drag_ == Drag::Band) {
            if (!band_) band_ = new QRubberBand(QRubberBand::Rectangle, plot_->canvas());
            band_->setGeometry(QRectF(press_, mouse->position()).normalized().toRect());
            band_->show();
        } else {
            apply(mouse->position());
        }
        return true;
    }
    case QEvent::MouseButtonRelease: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (drag_ == Drag::None) break;
        if (mouse->button() != button_) return true;   // not the drag's button
        const Drag drag = drag_;
        drag_ = Drag::None;
        plot_->canvas()->unsetCursor();
        if (drag == Drag::Band && band_) band_->hide();
        if (!moved_) {
            if (button_ == Qt::RightButton) showMenu(mouse->globalPosition().toPoint());
        } else if (drag == Drag::Band) {
            zoomToBand(QRectF(press_, mouse->position()).normalized());
        }
        return true;
    }
    case QEvent::Wheel: {
        if (drag_ != Drag::None) return true;   // the drag has the view until the release
        auto* wheel = static_cast<QWheelEvent*>(event);
        // Some systems turn the wheel sideways with a modifier.
        const int delta = wheel->angleDelta().y() != 0 ? wheel->angleDelta().y() : wheel->angleDelta().x();
        if (delta == 0) return true;
        const double factor = std::pow(kWheelStep, delta / 120.0);
        const bool onlyX = wheel->modifiers().testFlag(Qt::ControlModifier);
        const bool onlyY = !onlyX && wheel->modifiers().testFlag(Qt::ShiftModifier);
        zoomAt(wheel->position(), onlyY ? 1.0 : factor, onlyX ? 1.0 : factor);
        return true;
    }
    case QEvent::MouseButtonDblClick:
        if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            reset();
            return true;
        }
        break;
    default: break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace fv::ui
