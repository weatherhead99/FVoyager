#pragma once

#include "fv/ui/export.h"

#include <qwt_plot.h>

namespace fv::ui {

/// The image canvas of one frame. Milestone 1: an empty QwtPlot with
/// pan/zoom; image layers arrive in milestones 2–3 (docs/DESIGN.md §4).
class FV_UI_EXPORT CanvasView : public QwtPlot {
    Q_OBJECT

public:
    explicit CanvasView(QWidget* parent = nullptr);
};

} // namespace fv::ui
