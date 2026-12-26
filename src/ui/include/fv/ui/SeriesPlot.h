#pragma once
// A plot of 1-D data (fv::Series): several curves over one another, as
// lines, steps or points with error bars, on linear or logarithmic axes,
// with PlotNavigator's mouse navigation. Every panel that plots uses it.

#include "fv/core/Series.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QString>
#include <Qt>
#include <qwt_plot.h>

#include <vector>

class QAction;

namespace fv::ui {

class PlotNavigator;

/// How a curve is drawn.
enum class CurveStyle {
    Auto,     ///< by its positions: steps a line, points as points, bins as steps
    Line,
    Points,
    LineAndPoints,
    Steps,    ///< level over each bin, or half-way to the neighbours
    Sticks,   ///< a point with a line to it from zero
    Crosses,
};

struct PlotCurve {
    fv::Series series;
    QColor color = Qt::white;
    CurveStyle style = CurveStyle::Auto;
    bool visible = true;
    double width = 0.0;              ///< of its lines, in pixels; 0: the thinnest
    Qt::PenStyle pen = Qt::SolidLine;
    bool smooth = false;             ///< antialiased
    double pointSize = 5.0;          ///< in pixels; long curves get smaller ones
    bool scalesAxes = true;          ///< false: drawn as far as it is in view
    bool selected = false;           ///< stands out from the others (setGreyOthers)
    bool alone = false;              ///< goes with no other (a fit): neither thickened nor greyed
};

/// Lines and points are thinned to what the screen can show, keeping the
/// lowest and highest value in each column of pixels, so spikes stay
/// visible. Excluded points are drawn faintly, and lines pass them by.
class FV_UI_EXPORT SeriesPlot : public QwtPlot {
    Q_OBJECT

public:
    /// `navigation` false: no navigator, for a plot that follows another.
    explicit SeriesPlot(QWidget* parent = nullptr, bool navigation = true);
    ~SeriesPlot() override;

    /// Replaces the curves; later ones are drawn over earlier ones. A zoomed
    /// view stays as it is.
    void setCurves(std::vector<PlotCurve> curves);
    const std::vector<PlotCurve>& curves() const { return curves_; }

    /// Selects these curves (indices) and no others, without the cost of
    /// setCurves().
    void setSelected(const std::vector<std::size_t>& curves);

    /// While a curve shown is selected, it is thicker and above the others.
    /// With this on, for every plot (saved in the application settings), the
    /// others are drawn in grey as well.
    static bool greyOthers();
    static void setGreyOthers(bool on);
    /// For what the panels grey on the image to match: lighter than in the
    /// plots, whose canvas is black.
    static QColor greyOnImage() { return {150, 150, 150}; }
    /// Switches it: in the right-click menu from the first call on, and for a
    /// button.
    QAction* greyOthersAction();

    /// Whether axis titles come from the visible curves (the default) or are
    /// the caller's, set with setAxisTitle().
    void setTitlesFromCurves(bool on) { titlesFromCurves_ = on; }
    /// A legend above the plot, of the curves' titles.
    void setLegendShown(bool on);
    /// Rings the point under or nearest the mouse and emits pointHovered().
    void setPointTracking(bool on);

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

    PlotNavigator* navigator() const { return navigator_; }   ///< null without navigation

signals:
    /// Grey Others was switched, in this plot or another.
    void greyOthersChanged(bool on);
    /// With setPointTracking: the point under or nearest the mouse; curve -1: none.
    void pointHovered(int curve, qsizetype point);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class CurveItem;
    class Ring;
    void updateStanding();
    void updateTitles();
    void hover(QPointF pos);
    void clearHover();

    std::vector<PlotCurve> curves_;
    std::vector<CurveItem*> items_;   // of curves_, owned by the plot while attached
    bool standOut_ = false;           // some of the curves shown are selected, and others not
    QAction* greyAction_ = nullptr;
    PlotNavigator* navigator_ = nullptr;
    QWidget* canvas_ = nullptr;
    Ring* ring_ = nullptr;            // round the point under the mouse
    bool logX_ = false;
    bool logY_ = false;
    bool titlesFromCurves_ = true;
    bool tracking_ = false;
};

/// Asks where to save `text` as a CSV file, by default `fileName`, and says
/// so if it cannot be written. `title`: of the dialog.
FV_UI_EXPORT void saveCsv(QWidget* parent, const QString& title, const QString& fileName, const QString& text);

} // namespace fv::ui
