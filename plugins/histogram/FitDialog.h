#pragma once
// The Fit dialog (docs/DESIGN.md §7, "Histogram fitting"): opened from the
// Histogram panel's Fit… button, one per panel, not modal. It fits the
// panel's histogram as it changes: the model and statistic, the range
// (typed, picked with two clicks or dragged), each parameter's start value,
// bounds and whether it is fixed, its own plot with the residuals, and the
// results to copy or export. The panel keeps the settings and the result.

#include "fv/core/Fit.h"

#include <QDialog>
#include <QPointF>
#include <qwt_scale_map.h>
#include <QString>
#include <QVector>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QTableWidget;
class QToolButton;
class QwtPlot;
class QwtPlotCurve;

namespace fv::ui {
class PlotNavigator;
}

namespace fv::plugins::histogram {

class Panel;
class RangeOverlay;

/// "4.123 ± 0.031": the value to the error's second significant figure.
QString formatFitValue(double value, double error);
/// "D/ndf" (Poisson) or "χ²/ndf".
QString fitStatisticLabel(fv::FitStatistic statistic);
/// One line: the free parameters with errors, then the statistic per ndf.
QString fitSummary(const fv::FitResult& result);
/// The fitted curve as counts per bin of `binWidth`, sampled across
/// [low, high]. On a log axis (`logFloor` > 0) values are kept above it.
QVector<QPointF> fitCurvePoints(const fv::FitResult& result, const std::vector<double>& values, double low,
                                double high, double binWidth, double logFloor = 0.0);
/// The expected count of the bin [a, b], as the fit computes it.
double fitExpected(const std::string& model, const std::vector<double>& values, double a, double b,
                   bool integrate);

class FitDialog : public QDialog {
    Q_OBJECT

public:
    explicit FitDialog(Panel& panel, QWidget* parent = nullptr);

protected:
    /// The residual plot's own navigation: vertical only (x follows the plot above).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum Column { Name, Start, Fixed, Lower, Upper, Value, Error, Columns };

    void syncControls();      ///< from the panel's fit settings
    void readControls();      ///< into the panel's fit settings
    void fillTable();         ///< rows for the model's parameters
    void updateResults();     ///< result columns, text and curves
    void updatePlot();        ///< bins, start curve, fit, residuals
    void setResidualRange(double low, double high);   ///< zoomed by the user
    void guess();
    void useResults();
    void clearParameters();
    void rangeFromLevels();
    QString text(QChar separator, bool withBins) const;
    void copy();
    void exportCsv();

    Panel& panel_;
    bool syncing_ = false;

    QComboBox* model_ = nullptr;
    QComboBox* statistic_ = nullptr;
    QCheckBox* integrate_ = nullptr;
    QCheckBox* autoRefit_ = nullptr;
    QCheckBox* log_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QToolButton* pick_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPlainTextEdit* results_ = nullptr;
    QLabel* status_ = nullptr;

    QwtPlot* plot_ = nullptr;
    QwtPlot* residualPlot_ = nullptr;
    QwtPlotCurve* bins_ = nullptr;
    QwtPlotCurve* start_ = nullptr;
    QwtPlotCurve* fit_ = nullptr;
    QwtPlotCurve* residuals_ = nullptr;
    RangeOverlay* overlay_ = nullptr;
    fv::ui::PlotNavigator* navigator_ = nullptr;

    // The residual plot's vertical zoom; unzoomed it is symmetric and automatic.
    bool residualZoomed_ = false;
    Qt::MouseButton residualButton_ = Qt::NoButton;   ///< dragging with it
    double residualPress_ = 0.0;                      ///< pixel y where the drag began
    double residualLow_ = 0.0, residualHigh_ = 0.0;   ///< the range when it began
    QwtScaleMap residualMap_;                         ///< the y map when it began
};

} // namespace fv::plugins::histogram
