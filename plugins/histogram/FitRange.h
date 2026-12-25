#pragma once
// The fit range drawn on a histogram plot: a shaded band between two
// draggable edges, and Pick Range (two clicks, either side of a peak).
// Used on the Histogram panel's plot and the Fit dialog's.

#include <QObject>

#include <optional>
#include <utility>

class QwtPlot;
class QwtPlotMarker;
class QwtPlotZoneItem;

namespace fv::plugins::histogram {

using FitRangeValue = std::pair<double, double>;   ///< low, high

class RangeOverlay : public QObject {
    Q_OBJECT

public:
    /// Draws on `plot` and watches its canvas; a child of the plot. Create it
    /// after the plot's PlotNavigator, so that picks and edge drags reach it
    /// first.
    explicit RangeOverlay(QwtPlot* plot);

    /// The range shown; none hides it. Does not replot.
    void setRange(const std::optional<FitRangeValue>& range);
    bool picking() const { return picking_; }

public slots:
    /// In pick mode the next two left clicks set the range (in either order);
    /// Escape or a right click cancels.
    void setPicking(bool picking);

signals:
    /// A range was picked or an edge dragged to a new place.
    void rangeChosen(double low, double high);
    /// Picking was cancelled from the plot (Escape, right click).
    void pickCancelled();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    double toX(double pixel) const;
    double toPixel(double x) const;
    int edgeAt(double pixel) const;   ///< 0 low, 1 high, -1 neither
    void update();

    QwtPlot* plot_;
    QWidget* canvas_;   // the plot's; asking the plot is not safe while it is destroyed
    QwtPlotZoneItem* zone_;
    QwtPlotMarker* edges_[2];
    QwtPlotMarker* first_;   ///< the first click of a pick
    std::optional<FitRangeValue> range_;
    bool picking_ = false;
    std::optional<double> firstClick_;
    int dragging_ = -1;
};

} // namespace fv::plugins::histogram
