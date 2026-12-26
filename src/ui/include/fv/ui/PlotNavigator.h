#pragma once
// Mouse navigation for a QwtPlot, in one of two modes chosen from its
// right-click menu (a saved preference shared by every plot using it):
//
// - Drag to zoom (default, as on the levels histogram): right-drag zooms
//   about the point pressed (drag right / up to zoom in the x / y axis,
//   left / down to zoom out), left-drag scrolls.
// - Rubber-band zoom: left-drag a box to zoom into it (a thin box zooms one
//   axis), right-drag scrolls, Zoom Back in the menu undoes a box.
//
// In both, the wheel zooms about the mouse, as on the image: both axes, with
// Ctrl only the x axis, with Shift only the y axis.
//
// In both, a right-click without dragging opens the menu (Reset Zoom, the
// mode) and a double-click resets. Works on linear and log axes. Used by
// plugin plots (cut-line profiles, histogram).

#include "fv/ui/export.h"

#include <QList>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <qwt_axis_id.h>
#include <qwt_scale_map.h>

#include <vector>

class QAction;
class QRubberBand;
class QwtPlot;

namespace fv::ui {

class FV_UI_EXPORT PlotNavigator : public QObject {
    Q_OBJECT

public:
    enum class Mode { Drag, RubberBand };

    /// Navigates `plot`'s bottom and left axes; a child of the plot.
    explicit PlotNavigator(QwtPlot* plot);
    ~PlotNavigator() override;

    /// The mode of every navigator (saved in the application settings).
    static Mode mode();
    static void setMode(Mode mode);

    /// The user zoomed or scrolled since the last reset: the axes are fixed
    /// (otherwise they autoscale to the data).
    bool zoomed() const { return zoomed_; }
    /// Back to autoscaled axes (replots).
    void reset();
    /// Extra entries for the right-click menu, after the navigation ones.
    void addMenuActions(const QList<QAction*>& actions) { menuActions_ += actions; }

signals:
    /// The visible range changed (zoom, scroll or reset).
    void rangeChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Drag { None, Zoom, Pan, Band };
    void apply(QPointF pos);
    void zoomAt(QPointF pos, double xFactor, double yFactor);
    void zoomToBand(const QRectF& band);
    void zoomBack();
    void setRange(double x1, double x2, double y1, double y2);
    void showMenu(const QPoint& globalPos);
    void updateToolTip();

    QwtPlot* plot_;
    QWidget* canvas_;   // the plot's; asking the plot is not safe while it is destroyed
    Drag drag_ = Drag::None;
    Qt::MouseButton button_ = Qt::NoButton;   // that started the drag
    bool moved_ = false;
    bool zoomed_ = false;
    QPointF press_;
    QwtScaleMap xMap_;
    QwtScaleMap yMap_;
    QRubberBand* band_ = nullptr;
    struct Range {
        double x1, x2, y1, y2;
        bool zoomed;
    };
    std::vector<Range> history_;   // before each rubber-band zoom
    QList<QAction*> menuActions_;
};

} // namespace fv::ui
