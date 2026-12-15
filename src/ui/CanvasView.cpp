#include "fv/ui/CanvasView.h"

#include <qwt_plot_grid.h>
#include <qwt_plot_magnifier.h>
#include <qwt_plot_panner.h>
#include <qwt_plot_textlabel.h>
#include <qwt_text.h>

#include <QPalette>

namespace fv::ui {

CanvasView::CanvasView(QWidget* parent) : QwtPlot(parent) {
    setCanvasBackground(palette().color(QPalette::Base));
    setAxisTitle(QwtAxis::XBottom, tr("x [px]"));
    setAxisTitle(QwtAxis::YLeft, tr("y [px]"));
    setAxisScale(QwtAxis::XBottom, 0.0, 1024.0);
    setAxisScale(QwtAxis::YLeft, 0.0, 1024.0);

    auto* grid = new QwtPlotGrid;
    grid->setMajorPen(palette().color(QPalette::Mid), 0.0, Qt::DotLine);
    grid->attach(this);

    QwtText placeholder(tr("No image loaded"));
    placeholder.setColor(palette().color(QPalette::PlaceholderText));
    auto* label = new QwtPlotTextLabel;
    label->setText(placeholder);
    label->attach(this);

    // Left-drag pans, wheel zooms. Owned by the canvas.
    new QwtPlotPanner(canvas());
    new QwtPlotMagnifier(canvas());
}

} // namespace fv::ui
