#include "FitDialog.h"

#include "FitRange.h"
#include "Histogram.h"

#include "fv/ui/PlotNavigator.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleValidator>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_grid.h>
#include <qwt_plot_marker.h>
#include <qwt_scale_div.h>
#include <qwt_scale_draw.h>
#include <qwt_scale_engine.h>
#include <qwt_scale_widget.h>
#include <qwt_symbol.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace fv::plugins::histogram {

namespace {

constexpr int kCurveSamples = 400;
const QColor kStartColour(170, 170, 170);
const QColor kFitColour(255, 80, 80);

QString number(double v) { return std::isfinite(v) ? QString::number(v, 'g', 8) : QString(); }

std::optional<double> parse(const QString& text) {
    if (text.trimmed().isEmpty()) return std::nullopt;
    bool ok = false;
    const double v = QLocale::c().toDouble(text.trimmed(), &ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString boundText(const std::optional<double>& bound) { return bound ? number(*bound) : QString(); }

/// Gives two plots' left axes the same width, so their canvases line up.
void alignLeftAxes(QwtPlot* a, QwtPlot* b) {
    double extent = 0.0;
    for (QwtPlot* p : {a, b}) {
        p->updateAxes();
        QwtScaleWidget* w = p->axisWidget(QwtAxis::YLeft);
        w->scaleDraw()->setMinimumExtent(0.0);
        extent = std::max(extent, w->scaleDraw()->extent(w->font()));
    }
    for (QwtPlot* p : {a, b}) p->axisWidget(QwtAxis::YLeft)->scaleDraw()->setMinimumExtent(extent);
}

QTableWidgetItem* readOnly(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

} // namespace

QString formatFitValue(double value, double error) {
    if (!std::isfinite(value)) return QStringLiteral("—");
    if (!(std::isfinite(error) && error > 0.0)) return QString::number(value, 'g', 6);
    const int decimals = 1 - static_cast<int>(std::floor(std::log10(error)));   // two significant figures
    const double magnitude = std::abs(value);
    if (decimals > 9 || (magnitude != 0.0 && (magnitude < 1e-3 || magnitude >= 1e8)))
        return QString::number(value, 'g', 6) + QStringLiteral(" ± ") + QString::number(error, 'g', 2);
    if (decimals >= 0)
        return QString::number(value, 'f', decimals) + QStringLiteral(" ± ") + QString::number(error, 'f', decimals);
    const double scale = std::pow(10.0, -decimals);   // e.g. 41230 ± 310 -> 41200 ± 300
    return QString::number(std::round(value / scale) * scale, 'f', 0) + QStringLiteral(" ± ") +
           QString::number(std::round(error / scale) * scale, 'f', 0);
}

QString fitStatisticLabel(fv::FitStatistic statistic) {
    return statistic == fv::FitStatistic::Poisson ? QStringLiteral("D/ndf") : QStringLiteral("χ²/ndf");
}

QString fitSummary(const fv::FitResult& result) {
    const fv::FitModelInfo* info = fv::findFitModel(result.model);
    QStringList parts;
    for (std::size_t i = 0; info && i < result.values.size() && i < info->parameters.size(); ++i) {
        const fv::FitParameterInfo& p = info->parameters[i];
        if (p.unit == fv::FitUnit::Counts) continue;   // areas: in the dialog
        const QString label = QString::fromStdString(p.label);
        if (result.fixed[i])
            parts << QStringLiteral("%1 = %2 (fixed)").arg(label, QString::number(result.values[i], 'g', 6));
        else
            parts << QStringLiteral("%1 = %2").arg(label, formatFitValue(result.values[i], result.errors[i]));
    }
    QString text = info ? QString::fromStdString(info->name) + QStringLiteral(": ") : QString();
    text += parts.join(QStringLiteral(", "));
    const double perNdf = result.ndf > 0 ? result.statisticValue / result.ndf : result.statisticValue;
    text += QStringLiteral("; %1 = %2").arg(fitStatisticLabel(result.statistic), QString::number(perNdf, 'f', 3));
    if (!result.converged) text += QObject::tr(" — did not converge");
    return text;
}

QVector<QPointF> fitCurvePoints(const fv::FitResult& result, const std::vector<double>& values, double low,
                                double high, double binWidth, double logFloor) {
    QVector<QPointF> points;
    if (!(high > low) || !(binWidth > 0.0)) return points;
    points.reserve(kCurveSamples + 1);
    for (int i = 0; i <= kCurveSamples; ++i) {
        const double x = low + (high - low) * i / kCurveSamples;
        double y = fv::fitDensity(result.model, values, x) * binWidth;
        if (!std::isfinite(y)) continue;
        if (logFloor > 0.0) y = std::max(y, logFloor);
        points.append({x, y});
    }
    return points;
}

double fitExpected(const std::string& model, const std::vector<double>& values, double a, double b,
                   bool integrate) {
    const double w = b - a;
    if (!integrate) return fv::fitDensity(model, values, 0.5 * (a + b)) * w;
    return (fv::fitDensity(model, values, a) + 4.0 * fv::fitDensity(model, values, 0.5 * (a + b)) +
            fv::fitDensity(model, values, b)) *
           (w / 6.0);
}

FitDialog::FitDialog(Panel& panel, QWidget* parent) : QDialog(parent), panel_(panel) {
    setWindowTitle(tr("Fit Histogram"));
    setModal(false);
    resize(720, 760);

    model_ = new QComboBox;
    for (const fv::FitModelInfo& m : fv::fitModels()) {
        model_->addItem(QString::fromStdString(m.name), QString::fromStdString(m.id));
        model_->setItemData(model_->count() - 1, QString::fromStdString(m.description), Qt::ToolTipRole);
    }
    model_->setToolTip(tr("The model fitted to the bins"));
    statistic_ = new QComboBox;
    statistic_->addItem(tr("Poisson likelihood"), static_cast<int>(fv::FitStatistic::Poisson));
    statistic_->setItemData(0, tr("Right for any counts, including the few in a peak's tails (the default)"),
                            Qt::ToolTipRole);
    statistic_->addItem(tr("Least squares (χ²)"), static_cast<int>(fv::FitStatistic::LeastSquares));
    statistic_->setItemData(1, tr("χ² with σ = √n: the usual choice when every bin has many counts"),
                            Qt::ToolTipRole);
    integrate_ = new QCheckBox(tr("Integrate bins"));
    integrate_->setToolTip(tr("Integrate the model over each bin rather than taking its value at the centre:\n"
                              "matters when bins are wide compared with the peak"));
    autoRefit_ = new QCheckBox(tr("Auto refit"));
    autoRefit_->setToolTip(tr("Fit again whenever the histogram or these settings change (e.g. as an ROI moves)"));
    log_ = new QCheckBox(tr("Log"));
    log_->setToolTip(tr("Logarithmic count axis"));
    log_->setChecked(panel_.logAxis());

    low_ = new QLineEdit;
    high_ = new QLineEdit;
    for (QLineEdit* e : {low_, high_}) {
        auto* validator = new QDoubleValidator(e);
        validator->setLocale(QLocale::c());
        e->setValidator(validator);
        e->setMaximumWidth(110);
        e->setPlaceholderText(tr("all"));
    }
    low_->setToolTip(tr("The fit uses the bins whose centres lie in the range; empty: every bin"));
    high_->setToolTip(low_->toolTip());
    pick_ = new QToolButton;
    pick_->setText(tr("Pick Range"));
    pick_->setCheckable(true);
    pick_->setToolTip(tr("Click either side of the peak, on this plot or the panel's. Escape or a right click "
                         "cancels.\nThe range's edges can be dragged afterwards."));
    auto* levels = new QToolButton;
    levels->setText(tr("Levels"));
    levels->setToolTip(tr("Use the display levels as the range"));
    auto* all = new QToolButton;
    all->setText(tr("All"));
    all->setToolTip(tr("Fit every bin"));

    plot_ = new QwtPlot;
    plot_->setCanvasBackground(Qt::black);
    plot_->setAxisTitle(QwtAxis::YLeft, tr("count"));
    plot_->setMinimumHeight(200);
    auto* grid = new QwtPlotGrid;
    grid->setPen(QColor(80, 80, 80), 0.0, Qt::DotLine);
    grid->attach(plot_);
    bins_ = new QwtPlotCurve;
    bins_->setStyle(QwtPlotCurve::Steps);
    bins_->setCurveAttribute(QwtPlotCurve::Inverted, true);
    bins_->setPen(QColor(0, 220, 255), 1.0);
    bins_->attach(plot_);
    start_ = new QwtPlotCurve;
    start_->setPen(kStartColour, 1.0, Qt::DashLine);
    start_->setItemAttribute(QwtPlotItem::AutoScale, false);
    start_->setRenderHint(QwtPlotItem::RenderAntialiased);
    start_->setZ(24.0);
    start_->attach(plot_);
    fit_ = new QwtPlotCurve;
    fit_->setPen(kFitColour, 1.5);
    fit_->setItemAttribute(QwtPlotItem::AutoScale, false);
    fit_->setRenderHint(QwtPlotItem::RenderAntialiased);
    fit_->setZ(25.0);
    fit_->attach(plot_);
    navigator_ = new fv::ui::PlotNavigator(plot_);
    overlay_ = new RangeOverlay(plot_);   // after the navigator

    residualPlot_ = new QwtPlot;
    residualPlot_->setCanvasBackground(Qt::black);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("value"));
    residualPlot_->enableAxis(QwtAxis::XBottom, false);   // the same x as the plot above
    residualPlot_->setAxisTitle(QwtAxis::YLeft, tr("residual"));
    residualPlot_->setMinimumHeight(70);
    residualPlot_->setToolTip(tr("Residuals: (n − m)/√m, each bin's count n against the model's m in units of its\n"
                                 "Poisson error. A good fit scatters about 0, mostly within the dotted lines at ±2.\n"
                                 "Right-drag up/down or the wheel zooms vertically, left-drag scrolls, a double-click\n"
                                 "resets. Horizontally it follows the plot above."));
    residualPlot_->canvas()->installEventFilter(this);
    residualPlot_->canvas()->setContextMenuPolicy(Qt::PreventContextMenu);
    for (double y : {0.0, -2.0, 2.0}) {
        auto* line = new QwtPlotMarker;
        line->setLineStyle(QwtPlotMarker::HLine);
        line->setLinePen(QColor(120, 120, 120), 1.0, y == 0.0 ? Qt::SolidLine : Qt::DotLine);
        line->setYValue(y);
        line->attach(residualPlot_);
    }
    residuals_ = new QwtPlotCurve;
    residuals_->setStyle(QwtPlotCurve::Sticks);
    residuals_->setPen(kFitColour, 1.0);
    residuals_->setSymbol(new QwtSymbol(QwtSymbol::Ellipse, QBrush(kFitColour), QPen(kFitColour), QSize(4, 4)));
    residuals_->attach(residualPlot_);

    table_ = new QTableWidget(0, Columns);
    table_->setHorizontalHeaderLabels(
        {tr("Parameter"), tr("Start"), tr("Fixed"), tr("Lower"), tr("Upper"), tr("Result"), tr("Error")});
    table_->horizontalHeaderItem(Start)->setToolTip(tr("Where the fit starts; empty: guessed from the data"));
    table_->horizontalHeaderItem(Fixed)->setToolTip(tr("Hold the parameter at its start value"));
    table_->horizontalHeaderItem(Lower)->setToolTip(tr("Bounds; empty: the model's own (e.g. σ > 0)"));
    table_->horizontalHeaderItem(Upper)->setToolTip(table_->horizontalHeaderItem(Lower)->toolTip());
    table_->verticalHeader()->setVisible(false);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(Fixed, QHeaderView::ResizeToContents);
    table_->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    auto* guessButton = new QToolButton;
    guessButton->setText(tr("Guess"));
    guessButton->setToolTip(tr("Fill the start values (except fixed ones) from the data in the range"));
    auto* useButton = new QToolButton;
    useButton->setText(tr("Use Results"));
    useButton->setToolTip(tr("Copy the fit's results into the start values, to refine the fit from them"));
    auto* resetButton = new QToolButton;
    resetButton->setText(tr("Reset"));
    resetButton->setToolTip(tr("Clear the start values, bounds and fixed parameters of this model"));

    results_ = new QPlainTextEdit;
    results_->setReadOnly(true);
    results_->setMaximumHeight(110);
    status_ = new QLabel;
    status_->setWordWrap(true);

    auto* fitButton = new QPushButton(tr("Fit"));
    fitButton->setDefault(true);
    auto* clearButton = new QPushButton(tr("Clear Fit"));
    clearButton->setToolTip(tr("Remove the fit from the Histogram panel"));
    auto* copyButton = new QPushButton(tr("Copy"));
    copyButton->setToolTip(tr("Copy the results as tab-separated text"));
    auto* exportButton = new QPushButton(tr("Export…"));
    exportButton->setToolTip(tr("Save the results, with each bin's count, model and residual, as CSV"));
    auto* closeButton = new QPushButton(tr("Close"));

    auto* options = new QHBoxLayout;
    options->addWidget(new QLabel(tr("Model")));
    options->addWidget(model_, 1);
    options->addWidget(statistic_);
    options->addWidget(integrate_);
    options->addWidget(autoRefit_);
    auto* range = new QHBoxLayout;
    range->addWidget(new QLabel(tr("Range")));
    range->addWidget(low_);
    range->addWidget(new QLabel(QStringLiteral("–")));
    range->addWidget(high_);
    range->addWidget(pick_);
    range->addWidget(levels);
    range->addWidget(all);
    range->addStretch(1);
    range->addWidget(log_);
    auto* parameterButtons = new QHBoxLayout;
    parameterButtons->addWidget(new QLabel(tr("Parameters")));
    parameterButtons->addStretch(1);
    parameterButtons->addWidget(guessButton);
    parameterButtons->addWidget(useButton);
    parameterButtons->addWidget(resetButton);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(fitButton);
    buttons->addWidget(clearButton);
    buttons->addStretch(1);
    buttons->addWidget(copyButton);
    buttons->addWidget(exportButton);
    buttons->addWidget(closeButton);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(options);
    layout->addLayout(range);
    auto* plots = new QSplitter(Qt::Vertical);   // drag the divider to resize the residuals
    plots->addWidget(plot_);
    plots->addWidget(residualPlot_);
    plots->setChildrenCollapsible(false);
    plots->setStretchFactor(0, 3);
    plots->setStretchFactor(1, 1);
    plots->setSizes({330, 120});
    layout->addWidget(plots, 1);
    layout->addLayout(parameterButtons);
    layout->addWidget(table_);
    layout->addWidget(results_);
    layout->addWidget(status_);
    layout->addLayout(buttons);

    syncControls();
    updatePlot();
    updateResults();

    connect(model_, &QComboBox::activated, this, &FitDialog::readControls);
    connect(statistic_, &QComboBox::activated, this, &FitDialog::readControls);
    connect(integrate_, &QCheckBox::toggled, this, &FitDialog::readControls);
    connect(autoRefit_, &QCheckBox::toggled, this, &FitDialog::readControls);
    connect(low_, &QLineEdit::editingFinished, this, &FitDialog::readControls);
    connect(high_, &QLineEdit::editingFinished, this, &FitDialog::readControls);
    connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (syncing_) return;
        // Fixing a parameter with no start value holds it at the result, else the guess.
        if (item->column() == Fixed && item->checkState() == Qt::Checked &&
            !parse(table_->item(item->row(), Start)->text())) {
            double v = std::numeric_limits<double>::quiet_NaN();
            const auto& r = panel_.fitResult();
            const std::size_t row = static_cast<std::size_t>(item->row());
            if (r && r->model == panel_.fitSettings().model && row < r->values.size()) {
                v = r->values[row];
            } else {
                try {
                    v = panel_.guessFit().at(row);
                } catch (const std::exception&) {
                }
            }
            const QSignalBlocker blocker(table_);
            if (std::isfinite(v)) table_->item(item->row(), Start)->setText(number(v));
            else item->setCheckState(Qt::Unchecked);
        }
        readControls();
    });
    connect(log_, &QCheckBox::toggled, this, &FitDialog::updatePlot);
    connect(pick_, &QToolButton::toggled, &panel_, &Panel::setPicking);
    connect(levels, &QToolButton::clicked, this, &FitDialog::rangeFromLevels);
    connect(all, &QToolButton::clicked, this, [this] {
        FitSettings f = panel_.fitSettings();
        f.range.reset();
        panel_.setFitSettings(f);
    });
    connect(guessButton, &QToolButton::clicked, this, &FitDialog::guess);
    connect(useButton, &QToolButton::clicked, this, &FitDialog::useResults);
    connect(resetButton, &QToolButton::clicked, this, &FitDialog::clearParameters);
    connect(fitButton, &QPushButton::clicked, &panel_, &Panel::runFit);
    connect(clearButton, &QPushButton::clicked, &panel_, &Panel::clearFit);
    connect(copyButton, &QPushButton::clicked, this, &FitDialog::copy);
    connect(exportButton, &QPushButton::clicked, this, &FitDialog::exportCsv);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);

    connect(overlay_, &RangeOverlay::rangeChosen, this, [this](double lo, double hi) {
        panel_.setPicking(false);
        FitSettings f = panel_.fitSettings();
        f.range = FitRangeValue{lo, hi};
        panel_.setFitSettings(f);
    });
    connect(overlay_, &RangeOverlay::pickCancelled, &panel_, [this] { panel_.setPicking(false); });
    connect(&panel_, &Panel::pickingChanged, overlay_, &RangeOverlay::setPicking);
    connect(&panel_, &Panel::pickingChanged, this, [this](bool picking) {
        const QSignalBlocker blocker(pick_);
        pick_->setChecked(picking);
    });
    connect(&panel_, &Panel::fitSettingsChanged, this, [this] {
        syncControls();
        updatePlot();
    });
    connect(&panel_, &Panel::histogramChanged, this, &FitDialog::updatePlot);
    connect(&panel_, &Panel::fitChanged, this, [this] {
        updateResults();
        updatePlot();
    });
    connect(navigator_, &fv::ui::PlotNavigator::rangeChanged, this, [this] {
        const QwtScaleDiv& x = plot_->axisScaleDiv(QwtAxis::XBottom);
        residualPlot_->setAxisScale(QwtAxis::XBottom, x.lowerBound(), x.upperBound());
        alignLeftAxes(plot_, residualPlot_);
        plot_->replot();
        residualPlot_->replot();
    });
}

void FitDialog::fillTable() {
    const fv::FitModelInfo* info = fv::findFitModel(panel_.fitSettings().model);
    const QSignalBlocker blocker(table_);
    table_->setRowCount(info ? static_cast<int>(info->parameters.size()) : 0);
    for (int row = 0; info && row < table_->rowCount(); ++row) {
        const fv::FitParameterInfo& p = info->parameters[static_cast<std::size_t>(row)];
        auto* name = readOnly(QString::fromStdString(p.label));
        QString tip = QString::fromStdString(p.name + ": " + p.description);
        if (p.lower || p.upper)
            tip += tr("\nModel bounds: %1 to %2")
                       .arg(p.lower ? number(*p.lower) : QStringLiteral("−∞"),
                            p.upper ? number(*p.upper) : QStringLiteral("∞"));
        name->setToolTip(tip);
        table_->setItem(row, Name, name);
        table_->setItem(row, Start, new QTableWidgetItem);
        auto* fixed = new QTableWidgetItem;
        fixed->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        fixed->setCheckState(Qt::Unchecked);
        table_->setItem(row, Fixed, fixed);
        auto* lower = new QTableWidgetItem;
        lower->setToolTip(p.lower ? tr("empty: %1 (the model's bound)").arg(number(*p.lower)) : tr("empty: none"));
        table_->setItem(row, Lower, lower);
        auto* upper = new QTableWidgetItem;
        upper->setToolTip(p.upper ? tr("empty: %1 (the model's bound)").arg(number(*p.upper)) : tr("empty: none"));
        table_->setItem(row, Upper, upper);
        table_->setItem(row, Value, readOnly({}));
        table_->setItem(row, Error, readOnly({}));
    }
}

void FitDialog::syncControls() {
    syncing_ = true;
    const FitSettings& f = panel_.fitSettings();
    {
        const QSignalBlocker b1(model_), b2(statistic_), b3(integrate_), b4(autoRefit_), b5(low_), b6(high_);
        model_->setCurrentIndex(model_->findData(QString::fromStdString(f.model)));
        statistic_->setCurrentIndex(statistic_->findData(static_cast<int>(f.statistic)));
        integrate_->setChecked(f.integrate);
        autoRefit_->setChecked(f.autoRefit);
        low_->setText(f.range ? number(f.range->first) : QString());
        high_->setText(f.range ? number(f.range->second) : QString());
    }
    const fv::FitModelInfo* info = fv::findFitModel(f.model);
    bool sameRows = info && table_->rowCount() == static_cast<int>(info->parameters.size());
    for (int row = 0; sameRows && row < table_->rowCount(); ++row)
        sameRows = table_->item(row, Name)->text() ==
                   QString::fromStdString(info->parameters[static_cast<std::size_t>(row)].label);
    if (!sameRows) fillTable();
    {
        const QSignalBlocker blocker(table_);
        const auto& specs = f.specs();
        for (int row = 0; info && row < table_->rowCount(); ++row) {
            const auto it = specs.find(info->parameters[static_cast<std::size_t>(row)].name);
            const fv::FitParameterSpec spec = it == specs.end() ? fv::FitParameterSpec{} : it->second;
            table_->item(row, Start)->setText(boundText(spec.value));
            table_->item(row, Fixed)->setCheckState(spec.fixed ? Qt::Checked : Qt::Unchecked);
            table_->item(row, Lower)->setText(boundText(spec.lower));
            table_->item(row, Upper)->setText(boundText(spec.upper));
        }
    }
    syncing_ = false;
    updateResults();
}

void FitDialog::readControls() {
    if (syncing_) return;
    FitSettings f = panel_.fitSettings();
    const std::string model = model_->currentData().toString().toStdString();
    const bool modelChanged = model != f.model;
    f.model = model;
    f.statistic = static_cast<fv::FitStatistic>(statistic_->currentData().toInt());
    f.integrate = integrate_->isChecked();
    f.autoRefit = autoRefit_->isChecked();
    const std::optional<double> lo = parse(low_->text()), hi = parse(high_->text());
    if (lo && hi && *lo < *hi) f.range = FitRangeValue{*lo, *hi};
    else if (low_->text().trimmed().isEmpty() && high_->text().trimmed().isEmpty()) f.range.reset();
    if (!modelChanged) {   // the table shows the old model's parameters until it is refilled
        const fv::FitModelInfo* info = fv::findFitModel(model);
        std::map<std::string, fv::FitParameterSpec> specs;
        for (int row = 0; info && row < table_->rowCount(); ++row) {
            fv::FitParameterSpec spec;
            spec.value = parse(table_->item(row, Start)->text());
            spec.fixed = table_->item(row, Fixed)->checkState() == Qt::Checked && spec.value;
            spec.lower = parse(table_->item(row, Lower)->text());
            spec.upper = parse(table_->item(row, Upper)->text());
            if (!(spec == fv::FitParameterSpec{})) specs[info->parameters[static_cast<std::size_t>(row)].name] = spec;
        }
        if (specs.empty()) f.parameters.erase(model);
        else f.parameters[model] = specs;
    }
    panel_.setFitSettings(f);   // syncs the controls back (e.g. a swapped or rejected range)
}

void FitDialog::guess() {
    std::vector<double> values;
    try {
        values = panel_.guessFit();
    } catch (const std::exception& e) {
        status_->setText(tr("Cannot guess: %1").arg(QString::fromStdString(e.what())));
        return;
    }
    {
        const QSignalBlocker blocker(table_);
        for (int row = 0; row < table_->rowCount() && static_cast<std::size_t>(row) < values.size(); ++row)
            if (table_->item(row, Fixed)->checkState() != Qt::Checked)
                table_->item(row, Start)->setText(number(values[static_cast<std::size_t>(row)]));
    }
    readControls();
}

void FitDialog::useResults() {
    const auto& r = panel_.fitResult();
    if (!r || r->model != panel_.fitSettings().model) {
        status_->setText(tr("No result of this model to use"));
        return;
    }
    {
        const QSignalBlocker blocker(table_);
        for (int row = 0; row < table_->rowCount() && static_cast<std::size_t>(row) < r->values.size(); ++row)
            table_->item(row, Start)->setText(number(r->values[static_cast<std::size_t>(row)]));
    }
    readControls();
}

void FitDialog::clearParameters() {
    FitSettings f = panel_.fitSettings();
    f.parameters.erase(f.model);
    panel_.setFitSettings(f);
}

void FitDialog::rangeFromLevels() {
    const FitRangeValue levels = panel_.displayLevels();
    if (!(levels.second > levels.first)) return;
    FitSettings f = panel_.fitSettings();
    f.range = levels;
    panel_.setFitSettings(f);
}

void FitDialog::updateResults() {
    const auto& r = panel_.fitResult();
    const bool same = r && r->model == panel_.fitSettings().model;
    {
        const QSignalBlocker blocker(table_);
        for (int row = 0; row < table_->rowCount(); ++row) {
            const std::size_t i = static_cast<std::size_t>(row);
            const bool has = same && i < r->values.size();
            table_->item(row, Value)->setText(has ? QString::number(r->values[i], 'g', 7) : QString());
            QString error;
            if (has) error = r->fixed[i] ? tr("fixed") : std::isfinite(r->errors[i]) ? QString::number(r->errors[i], 'g', 3)
                                                                                    : tr("unknown");
            table_->item(row, Error)->setText(error);
        }
    }

    if (!panel_.fitError().isEmpty()) {
        results_->clear();
        status_->setText(tr("<span style='color:#e05050'>%1</span>").arg(panel_.fitError().toHtmlEscaped()));
        return;
    }
    if (!r) {
        results_->clear();
        status_->setText(panel_.fitShown() ? QString() : tr("Choose a model and a range, then Fit."));
        return;
    }
    QStringList lines;
    const fv::FitModelInfo* info = fv::findFitModel(r->model);
    lines << tr("%1, %2; %3 bins in [%4, %5]")
                 .arg(info ? QString::fromStdString(info->name) : QString::fromStdString(r->model),
                      r->statistic == fv::FitStatistic::Poisson ? tr("Poisson likelihood") : tr("least squares"))
                 .arg(r->bins)
                 .arg(r->low, 0, 'g', 6)
                 .arg(r->high, 0, 'g', 6);
    const double perNdf = r->ndf > 0 ? r->statisticValue / r->ndf : std::numeric_limits<double>::quiet_NaN();
    lines << tr("%1 = %2 / %3 = %4")
                 .arg(fitStatisticLabel(r->statistic), QString::number(r->statisticValue, 'g', 6))
                 .arg(r->ndf)
                 .arg(perNdf, 0, 'f', 3);
    lines << (r->converged ? tr("Converged in %1 iterations").arg(r->iterations)
                           : tr("Did not converge after %1 iterations: %2")
                                 .arg(r->iterations)
                                 .arg(QString::fromStdString(r->message)));
    for (const auto& [name, value] : r->derived)
        lines << QStringLiteral("%1 = %2").arg(QString::fromStdString(name), QString::number(value, 'g', 6));
    results_->setPlainText(lines.join('\n'));
    QString status;
    if (panel_.fitStale()) status = tr("The histogram changed since the fit: Fit again (or tick Auto refit).");
    else if (!same) status = tr("The result is of another model: Fit again.");
    status_->setText(status);
}

void FitDialog::updatePlot() {
    const Result& result = panel_.shownResult();
    const fv::ValueHistogram& h = result.histogram;
    const FitSettings& f = panel_.fitSettings();
    const bool usable = !h.counts.empty() && !h.cumulative;
    const double logFloor = log_->isChecked() ? 0.5 : 0.0;

    // The bins around the range: half its width more on each side.
    QVector<QPointF> points;
    double shownLow = 0.0, shownHigh = 0.0;
    if (usable) {
        shownLow = h.edges.front();
        shownHigh = h.edges.back();
        if (f.range) {
            const double margin = 0.5 * (f.range->second - f.range->first);
            shownLow = std::max(shownLow, f.range->first - margin);
            shownHigh = std::min(shownHigh, f.range->second + margin);
        }
        std::size_t last = 0;
        bool any = false;
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            if (h.edges[i + 1] < shownLow || h.edges[i] > shownHigh) continue;
            points.append({h.edges[i], std::max(h.counts[i], logFloor)});
            last = i;
            any = true;
        }
        if (any) points.append({h.edges[last + 1], std::max(h.counts[last], logFloor)});
    }
    bins_->setSamples(points);
    const double width = usable ? (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size()) : 0.0;
    const double fitLow = f.range ? f.range->first : (usable ? h.edges.front() : 0.0);
    const double fitHigh = f.range ? f.range->second : (usable ? h.edges.back() : 0.0);

    // Where the fit starts from: the values given, the rest guessed.
    QVector<QPointF> start;
    if (usable) {
        try {
            std::vector<double> values = panel_.guessFit();
            const fv::FitModelInfo* info = fv::findFitModel(f.model);
            const auto& specs = f.specs();
            for (std::size_t i = 0; info && i < values.size(); ++i) {
                const auto it = specs.find(info->parameters[i].name);
                if (it != specs.end() && it->second.value) values[i] = *it->second.value;
            }
            fv::FitResult model;
            model.model = f.model;
            start = fitCurvePoints(model, values, fitLow, fitHigh, width, logFloor > 0.0 ? 1e-3 : 0.0);
        } catch (const std::exception&) {
        }
    }
    start_->setSamples(start);

    // The fit and its residuals.
    const auto& r = panel_.fitResult();
    QVector<QPointF> fitted, residuals;
    if (usable && r) {
        fitted = fitCurvePoints(*r, r->values, r->low, r->high, width, logFloor > 0.0 ? 1e-3 : 0.0);
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            const double centre = 0.5 * (h.edges[i] + h.edges[i + 1]);
            if (centre < r->low || centre > r->high) continue;
            const double m = fitExpected(r->model, r->values, h.edges[i], h.edges[i + 1], f.integrate);
            if (m > 0.0 && std::isfinite(m)) residuals.append({centre, (h.counts[i] - m) / std::sqrt(m)});
        }
    }
    fit_->setSamples(fitted);
    residuals_->setSamples(residuals);
    // Symmetric about 0, at least ±3, so the scale does not jump with each fit.
    double largest = 0.0;
    for (const QPointF& point : residuals) largest = std::max(largest, std::abs(point.y()));
    const double limit = std::max(3.0, std::ceil(1.1 * largest));
    if (!residualZoomed_) residualPlot_->setAxisScale(QwtAxis::YLeft, -limit, limit);

    if (log_->isChecked()) plot_->setAxisScaleEngine(QwtAxis::YLeft, new QwtLogScaleEngine);
    else plot_->setAxisScaleEngine(QwtAxis::YLeft, new QwtLinearScaleEngine);
    overlay_->setRange(f.range);
    plot_->replot();
    const QwtScaleDiv& x = plot_->axisScaleDiv(QwtAxis::XBottom);
    residualPlot_->setAxisScale(QwtAxis::XBottom, x.lowerBound(), x.upperBound());
    alignLeftAxes(plot_, residualPlot_);
    plot_->replot();
    residualPlot_->replot();

    if (!usable && panel_.fitError().isEmpty())
        status_->setText(h.cumulative ? tr("A cumulative histogram cannot be fitted: untick Cumulative in the panel.")
                                      : tr("No histogram to fit."));
}

void FitDialog::setResidualRange(double low, double high) {
    if (!(high > low) || !std::isfinite(low) || !std::isfinite(high)) return;
    residualZoomed_ = true;
    residualPlot_->setAxisScale(QwtAxis::YLeft, low, high);
    residualPlot_->replot();
}

bool FitDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched != residualPlot_->canvas()) return QDialog::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* e = static_cast<QMouseEvent*>(event);
        if (e->button() != Qt::LeftButton && e->button() != Qt::RightButton) return false;
        residualButton_ = e->button();
        residualPress_ = e->position().y();
        const QwtScaleDiv& y = residualPlot_->axisScaleDiv(QwtAxis::YLeft);
        residualLow_ = y.lowerBound();
        residualHigh_ = y.upperBound();
        residualMap_ = residualPlot_->canvasMap(QwtAxis::YLeft);
        return true;
    }
    case QEvent::MouseMove: {
        if (residualButton_ == Qt::NoButton) return false;
        const double now = static_cast<QMouseEvent*>(event)->position().y();
        if (residualButton_ == Qt::LeftButton) {   // scroll: the value pressed follows the pointer
            const double shift = residualMap_.invTransform(residualPress_) - residualMap_.invTransform(now);
            setResidualRange(residualLow_ + shift, residualHigh_ + shift);
        } else {   // zoom about the value pressed: up zooms in
            const double factor = std::exp((residualPress_ - now) / 100.0);
            const double anchor = residualMap_.invTransform(residualPress_);
            setResidualRange(anchor - (anchor - residualLow_) / factor, anchor + (residualHigh_ - anchor) / factor);
        }
        return true;
    }
    case QEvent::MouseButtonRelease:
        if (residualButton_ == Qt::NoButton) return false;
        residualButton_ = Qt::NoButton;
        return true;
    case QEvent::MouseButtonDblClick:
        residualZoomed_ = false;
        residualButton_ = Qt::NoButton;
        updatePlot();
        return true;
    case QEvent::Wheel: {
        auto* e = static_cast<QWheelEvent*>(event);
        const double steps = e->angleDelta().y() / 120.0;
        if (steps == 0.0) return true;
        const QwtScaleMap map = residualPlot_->canvasMap(QwtAxis::YLeft);
        const QwtScaleDiv& y = residualPlot_->axisScaleDiv(QwtAxis::YLeft);
        const double anchor = map.invTransform(e->position().y());
        const double factor = std::pow(1.25, steps);
        setResidualRange(anchor - (anchor - y.lowerBound()) / factor, anchor + (y.upperBound() - anchor) / factor);
        return true;
    }
    default:
        return QDialog::eventFilter(watched, event);
    }
}

QString FitDialog::text(QChar separator, bool withBins) const {
    const auto& r = panel_.fitResult();
    QString out;
    QTextStream s(&out);
    if (!r) return out;
    const Result& result = panel_.shownResult();
    s << "# source " << result.source << ", target " << result.target << ", plane " << result.plane << "\n";
    s << "# model " << QString::fromStdString(r->model) << ", statistic " << fv::fitStatisticName(r->statistic)
      << ", range " << QString::number(r->low, 'g', 17) << " to " << QString::number(r->high, 'g', 17) << ", bins "
      << r->bins << ", ndf " << r->ndf << ", statistic value " << QString::number(r->statisticValue, 'g', 10)
      << ", iterations " << r->iterations << ", converged " << (r->converged ? "yes" : "no") << "\n";
    s << "parameter" << separator << "value" << separator << "error" << separator << "fixed" << separator << "start"
      << "\n";
    for (std::size_t i = 0; i < r->names.size(); ++i)
        s << QString::fromStdString(r->names[i]) << separator << QString::number(r->values[i], 'g', 17) << separator
          << QString::number(r->errors[i], 'g', 17) << separator << (r->fixed[i] ? "yes" : "no") << separator
          << QString::number(r->start[i], 'g', 17) << "\n";
    for (const auto& [name, value] : r->derived)
        s << QString::fromStdString(name) << separator << QString::number(value, 'g', 17) << separator << separator
          << separator << "\n";
    if (!withBins) return out;
    const fv::ValueHistogram& h = result.histogram;
    s << "\nlow" << separator << "high" << separator << "count" << separator << "model" << separator << "residual"
      << "\n";
    for (std::size_t i = 0; i < h.counts.size() && !h.cumulative; ++i) {
        const double centre = 0.5 * (h.edges[i] + h.edges[i + 1]);
        if (centre < r->low || centre > r->high) continue;
        const double m = fitExpected(r->model, r->values, h.edges[i], h.edges[i + 1], panel_.fitSettings().integrate);
        s << QString::number(h.edges[i], 'g', 17) << separator << QString::number(h.edges[i + 1], 'g', 17)
          << separator << QString::number(h.counts[i], 'g', 17) << separator << QString::number(m, 'g', 17)
          << separator << (m > 0.0 ? QString::number((h.counts[i] - m) / std::sqrt(m), 'g', 10) : QString()) << "\n";
    }
    return out;
}

void FitDialog::copy() {
    if (!panel_.fitResult()) {
        status_->setText(tr("Nothing to copy: Fit first"));
        return;
    }
    QApplication::clipboard()->setText(text('\t', false));
}

void FitDialog::exportCsv() {
    if (!panel_.fitResult()) {
        status_->setText(tr("Nothing to export: Fit first"));
        return;
    }
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Export Fit"), QStringLiteral("histogram-fit.csv"), tr("CSV (*.csv)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(text(',', true).toUtf8()) < 0)
        QMessageBox::warning(this, tr("Export Fit"), tr("Cannot write %1: %2").arg(path, file.errorString()));
}

} // namespace fv::plugins::histogram
