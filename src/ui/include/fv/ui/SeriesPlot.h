#pragma once
// A plot of 1-D data (fv::Series): several curves over one another, as
// lines, steps or points with error bars, on linear or logarithmic axes,
// with the mouse navigation of the other plots (PlotNavigator).

#include "fv/core/Series.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QString>
#include <qwt_plot.h>

#include <vector>

namespace fv::ui {

class PlotNavigator;

/// How a curve is drawn.
enum class CurveStyle {
    Auto,     ///< by its positions: steps a line, points as points, bins as steps
    Line,
    Points,
    LineAndPoints,
    Steps,    ///< level over each bin, or half-way to the neighbours
};

struct PlotCurve {
    fv::Series series;
    QColor color = Qt::white;
    CurveStyle style = CurveStyle::Auto;
    bool visible = true;
};

/// Lines and points are thinned to what the screen can show, keeping the
/// lowest and highest value in each column of pixels, so spikes stay
/// visible. Excluded points are drawn faintly, and lines pass them by.
class FV_UI_EXPORT SeriesPlot : public QwtPlot {
    Q_OBJECT

public:
    explicit SeriesPlot(QWidget* parent = nullptr);
    ~SeriesPlot() override;

    /// Replaces the curves. Axis titles come from the visible ones.
    void setCurves(std::vector<PlotCurve> curves);
    const std::vector<PlotCurve>& curves() const { return curves_; }

    /// Logarithmic axes; changing one shows everything again.
    void setLogarithmic(bool x, bool y);
    bool logX() const { return logX_; }
    bool logY() const { return logY_; }

    /// What the plot cannot show of the visible curves, in words: points at or
    /// below zero on a logarithmic axis, error bars of very long curves.
    /// Empty: nothing.
    QString note() const;

    /// The visible curves as text, one line per point under a line of
    /// column names: tab-separated, or CSV with `separator` ','.
    QString text(QChar separator) const;

    PlotNavigator* navigator() const { return navigator_; }

signals:
    /// The point under or nearest the mouse; curve -1: none.
    void pointHovered(int curve, qsizetype point);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class CurveItem;
    class Ring;
    void updateTitles();
    void hover(QPointF pos);
    void clearHover();

    std::vector<PlotCurve> curves_;
    std::vector<CurveItem*> items_;   // of curves_, owned by the plot while attached
    PlotNavigator* navigator_ = nullptr;
    QWidget* canvas_ = nullptr;
    Ring* ring_ = nullptr;            // round the point under the mouse
    bool logX_ = false;
    bool logY_ = false;
};

} // namespace fv::ui
