#include "fv/ui/plugin/CanvasTool.h"

#include "fv/ui/CanvasView.h"

namespace fv::ui {

QPointF CanvasTool::toScreen(QPointF frame) const {
    if (!canvas_) return {};
    return {canvas_->transform(QwtAxis::XBottom, frame.x()), canvas_->transform(QwtAxis::YLeft, frame.y())};
}

QPointF CanvasTool::toFrame(QPointF screen) const {
    if (!canvas_) return {};
    return {canvas_->invTransform(QwtAxis::XBottom, screen.x()), canvas_->invTransform(QwtAxis::YLeft, screen.y())};
}

void CanvasTool::update() {
    if (canvas_) canvas_->updateOverlay();
    emit redrawn();
}

} // namespace fv::ui
