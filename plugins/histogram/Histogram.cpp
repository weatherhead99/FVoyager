#include "Histogram.h"

#include "FitDialog.h"

#include "fv/core/FrameServer.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QSpinBox>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_grid.h>
#include <qwt_plot_marker.h>
#include <qwt_scale_engine.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace fv::plugins::histogram {

namespace {

using fv::remote::RemoteError;

constexpr int kViewDelayMs = 150;   // panning emits many view changes

const char* rangeName(RangeMode r) {
    switch (r) {
    case RangeMode::Levels: return "levels";
    case RangeMode::Manual: return "manual";
    default: return "data";
    }
}

QString roiName(const QString& source) { return source.startsWith("roi:") ? source.mid(4) : QString(); }

/// Adds a 1-D array to a reply; empty ones are left out (images cannot be
/// empty; the Python client fills them in).
void addArray(fv::remote::PluginResult& result, const std::string& name, const std::vector<double>& values) {
    if (values.empty()) return;
    dip::Image image({values.size()}, 1, dip::DT_DFLOAT);
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    result.arrays.push_back({name, image, {}, {}, {}});
}

double number(const QJsonValue& v, const char* key) {
    if (!v.isDouble() || !std::isfinite(v.toDouble()))
        throw RemoteError(RemoteError::Code::BadRequest, std::string("histogram: '") + key + "' must be a number");
    return v.toDouble();
}

/// Fills r's histogram (or error) from the frame: on a worker thread for a
/// server's target.
void computeHistogram(Result& r, const fv::Frame& frame, const std::optional<fv::Region>& area,
                      const fv::HistogramSpec& spec) {
    try {   // a target on a server: computed there, and that can fail
        fv::FrameHistogram h = fv::frameHistogram(frame, r.plane, area, spec);
        r.low = h.low;
        r.high = h.high;
        r.widened = h.widened;
        r.histogram = std::move(h.histogram);
        if (r.histogram.total == 0) r.error = Panel::tr("no valid pixels");
    } catch (const std::exception& e) {
        r.error = QString::fromStdString(e.what());
    }
}

/// "fit: no bins in the fit range" -> "no bins in the fit range".
QString fitMessage(const std::exception& e) {
    QString text = QString::fromStdString(e.what());
    if (text.startsWith(QStringLiteral("fit: "))) text = text.mid(5);
    return text;
}

const char* unitName(fv::FitUnit unit) {
    switch (unit) {
    case fv::FitUnit::Counts: return "counts";
    case fv::FitUnit::Data: return "data";
    case fv::FitUnit::PerData: return "per_data";
    case fv::FitUnit::PerData2: return "per_data2";
    default: return "none";
    }
}

/// Every model and its parameters, for viewer.fit_models().
QJsonObject modelsJson() {
    QJsonArray models;
    for (const fv::FitModelInfo& m : fv::fitModels()) {
        QJsonArray params;
        for (const fv::FitParameterInfo& p : m.parameters) {
            QJsonObject o{{"name", QString::fromStdString(p.name)},
                          {"label", QString::fromStdString(p.label)},
                          {"unit", unitName(p.unit)},
                          {"description", QString::fromStdString(p.description)}};
            if (p.lower) o["lower"] = *p.lower;
            if (p.upper) o["upper"] = *p.upper;
            params.append(o);
        }
        models.append(QJsonObject{{"id", QString::fromStdString(m.id)},
                                  {"name", QString::fromStdString(m.name)},
                                  {"description", QString::fromStdString(m.description)},
                                  {"parameters", params}});
    }
    return QJsonObject{{"models", models}};
}

/// JSON has no NaN: unknown values go as null.
QJsonValue finiteOrNull(double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); }

QJsonObject fitJson(const fv::FitResult& r) {
    QJsonObject values, errors, fixed, start, derived;
    QJsonArray names;
    for (std::size_t i = 0; i < r.names.size(); ++i) {
        const QString name = QString::fromStdString(r.names[i]);
        names.append(name);
        values[name] = finiteOrNull(r.values[i]);
        errors[name] = finiteOrNull(r.errors[i]);
        fixed[name] = static_cast<bool>(r.fixed[i]);
        start[name] = finiteOrNull(r.start[i]);
    }
    for (const auto& [name, value] : r.derived) derived[QString::fromStdString(name)] = finiteOrNull(value);
    return QJsonObject{{"model", QString::fromStdString(r.model)},
                       {"names", names},
                       {"values", values},
                       {"errors", errors},
                       {"fixed", fixed},
                       {"start", start},
                       {"derived", derived},
                       {"statistic", fv::fitStatisticName(r.statistic)},
                       {"statistic_value", finiteOrNull(r.statisticValue)},
                       {"ndf", r.ndf},
                       {"bins", static_cast<qint64>(r.bins)},
                       {"low", r.low},
                       {"high", r.high},
                       {"iterations", r.iterations},
                       {"converged", r.converged},
                       {"message", QString::fromStdString(r.message)}};
}

std::optional<double> numberOrNone(const QJsonValue& v) {
    if (v.isDouble() && std::isfinite(v.toDouble())) return v.toDouble();
    return std::nullopt;
}

} // namespace

const std::map<std::string, fv::FitParameterSpec>& FitSettings::specs() const {
    static const std::map<std::string, fv::FitParameterSpec> none;
    const auto it = parameters.find(model);
    return it == parameters.end() ? none : it->second;
}

QJsonObject FitSettings::toJson() const {
    QJsonObject json{{"model", QString::fromStdString(model)},
                     {"statistic", fv::fitStatisticName(statistic)},
                     {"integrate", integrate},
                     {"auto_refit", autoRefit}};
    if (range) json["range"] = QJsonArray{range->first, range->second};
    QJsonObject models;
    for (const auto& [id, specs] : parameters) {
        QJsonObject params;
        for (const auto& [name, spec] : specs) {
            if (spec == fv::FitParameterSpec{}) continue;
            QJsonObject p{{"fixed", spec.fixed}};
            if (spec.value) p["value"] = *spec.value;
            if (spec.lower) p["lower"] = *spec.lower;
            if (spec.upper) p["upper"] = *spec.upper;
            params[QString::fromStdString(name)] = p;
        }
        if (!params.isEmpty()) models[QString::fromStdString(id)] = params;
    }
    if (!models.isEmpty()) json["parameters"] = models;
    return json;
}

FitSettings FitSettings::fromJson(const QJsonObject& json, FitSettings f) {
    if (const std::string id = json.value("model").toString().toStdString(); fv::findFitModel(id)) f.model = id;
    if (auto s = fv::fitStatisticFromName(json.value("statistic").toString().toStdString())) f.statistic = *s;
    if (json.value("integrate").isBool()) f.integrate = json.value("integrate").toBool();
    if (json.value("auto_refit").isBool()) f.autoRefit = json.value("auto_refit").toBool();
    f.range.reset();
    if (const QJsonArray r = json.value("range").toArray(); r.size() == 2) {
        const std::optional<double> lo = numberOrNone(r[0]), hi = numberOrNone(r[1]);
        if (lo && hi && *lo < *hi) f.range = FitRangeValue{*lo, *hi};
    }
    f.parameters.clear();
    const QJsonObject models = json.value("parameters").toObject();
    for (auto m = models.begin(); m != models.end(); ++m) {
        const fv::FitModelInfo* info = fv::findFitModel(m.key().toStdString());
        if (!info) continue;
        const QJsonObject params = m.value().toObject();
        for (const fv::FitParameterInfo& p : info->parameters) {
            const QJsonObject o = params.value(QString::fromStdString(p.name)).toObject();
            if (o.isEmpty()) continue;
            fv::FitParameterSpec spec;
            spec.value = numberOrNone(o.value("value"));
            spec.fixed = o.value("fixed").toBool() && spec.value;
            spec.lower = numberOrNone(o.value("lower"));
            spec.upper = numberOrNone(o.value("upper"));
            f.parameters[info->id][p.name] = spec;
        }
    }
    return f;
}

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(store)), memory_(std::move(memory)) {
    // The last fit choices; the range and parameters come with each file.
    if (const std::string id = store_.value("fit/model").toString().toStdString(); fv::findFitModel(id))
        fit_.model = id;
    if (auto s = fv::fitStatisticFromName(store_.value("fit/statistic").toString().toStdString()))
        fit_.statistic = *s;
    fit_.integrate = store_.value("fit/integrate", false).toBool();
    fit_.autoRefit = store_.value("fit/autoRefit", true).toBool();

    task_ = new fv::ui::LatestTask(this);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (isVisible()) recompute();
    });

    source_ = new QComboBox;
    source_->setToolTip(tr("Pixels counted: the whole image, the visible area, or an ROI"));
    binRule_ = new QComboBox;
    struct RuleItem {
        fv::BinRule rule;
        QString text;
        QString tip;
    };
    const RuleItem rules[] = {
        {fv::BinRule::FreedmanDiaconis, tr("Auto (Freedman–Diaconis)"),
         tr("Bin width 2·IQR/n^⅓: robust to outliers; a good default")},
        {fv::BinRule::Scott, tr("Auto (Scott)"), tr("Bin width 3.49·σ/n^⅓: best for roughly Gaussian data")},
        {fv::BinRule::Doane, tr("Auto (Doane)"), tr("Sturges corrected for skewness: suits skewed data (e.g. a bright tail)")},
        {fv::BinRule::Entropy, tr("Auto (Entropy)"),
         tr("Bin width e^h/n^(1/M) from the data's entropy h (Watts & Crow 2022); M = 2 keeps fine "
            "structure without Poisson noise. Whole-step bins for integer data")},
        {fv::BinRule::Sturges, tr("Auto (Sturges)"), tr("log₂n + 1 bins: few bins, for small samples")},
        {fv::BinRule::Rice, tr("Auto (Rice)"), tr("2·n^⅓ bins")},
        {fv::BinRule::SquareRoot, tr("Auto (√N)"), tr("√n bins")},
        {fv::BinRule::Integer, tr("One per integer"),
         tr("A bin per integer value, centred on it: for inspecting individual pixel values")},
        {fv::BinRule::Count, tr("Fixed count"), tr("A given number of bins")},
        {fv::BinRule::Width, tr("Fixed width"), tr("Bins of a given width, starting at the low end of the range")},
    };
    for (const RuleItem& item : rules) {
        binRule_->addItem(item.text, static_cast<int>(item.rule));
        binRule_->setItemData(binRule_->count() - 1, item.tip, Qt::ToolTipRole);
    }
    binRule_->setToolTip(tr("How the bins are chosen (n: values in the range). Integer and width bins are "
                            "merged into whole multiples if they would exceed %L1 bins.")
                             .arg(fv::kMaxHistogramBins));
    bins_ = new QSpinBox;
    bins_->setRange(1, static_cast<int>(fv::kMaxHistogramBins));
    bins_->setSuffix(tr(" bins"));
    binWidth_ = new QLineEdit;
    {
        auto* validator = new QDoubleValidator(binWidth_);
        validator->setLocale(QLocale::c());
        validator->setBottom(0.0);
        binWidth_->setValidator(validator);
        binWidth_->setMaximumWidth(90);
        binWidth_->setToolTip(tr("Bin width"));
    }
    entropyM_ = new QDoubleSpinBox;
    entropyM_->setRange(1.0, 10.0);
    entropyM_->setDecimals(2);
    entropyM_->setSingleStep(0.1);
    entropyM_->setPrefix(tr("M = "));
    entropyM_->setToolTip(tr("The histogram holds (1/M)·log n of entropy, so larger M gives wider bins.\n"
                             "Below 2 the bins over-resolve and Poisson noise shows; 2 to 3 is well binned;\n"
                             "above 3 shape is lost (3 matches Scott's rule). Default 2."));
    range_ = new QComboBox;
    range_->addItems({tr("Data range"), tr("Display levels"), tr("Manual")});
    range_->setToolTip(tr("Value range binned; values outside it are counted as below/above"));
    low_ = new QLineEdit;
    high_ = new QLineEdit;
    for (QLineEdit* e : {low_, high_}) {
        auto* validator = new QDoubleValidator(e);
        validator->setLocale(QLocale::c());
        e->setValidator(validator);
        e->setMaximumWidth(110);
    }
    log_ = new QCheckBox(tr("Log"));
    log_->setToolTip(tr("Logarithmic count axis"));
    cumulative_ = new QCheckBox(tr("Cumulative"));
    auto* exportButton = new QToolButton;
    exportButton->setText(tr("Export…"));
    exportButton->setToolTip(tr("Save the histogram as CSV (bin edges and counts)"));
    auto* copyButton = new QToolButton;
    copyButton->setText(tr("Copy"));
    copyButton->setToolTip(tr("Copy the histogram as tab-separated text"));
    auto* fitButton = new QToolButton;
    fitButton->setText(tr("Fit…"));
    fitButton->setToolTip(tr("Fit a model (Gaussian, Poisson, …) to the histogram, e.g. to measure read noise"));
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fitInfo_ = new QLabel;
    fitInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fitInfo_->setWordWrap(true);
    fitInfo_->setVisible(false);

    plot_ = new QwtPlot;
    plot_->setCanvasBackground(Qt::black);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("value"));
    plot_->setAxisTitle(QwtAxis::YLeft, tr("count"));
    plot_->setMinimumHeight(120);
    auto* grid = new QwtPlotGrid;
    grid->setPen(QColor(80, 80, 80), 0.0, Qt::DotLine);
    grid->attach(plot_);
    curve_ = new QwtPlotCurve;
    curve_->setStyle(QwtPlotCurve::Steps);
    curve_->setCurveAttribute(QwtPlotCurve::Inverted, true);   // step at each left edge
    curve_->setPen(QColor(0, 220, 255), 1.0);
    curve_->attach(plot_);
    fitCurve_ = new QwtPlotCurve;
    fitCurve_->setPen(QColor(255, 80, 80), 1.5);
    fitCurve_->setRenderHint(QwtPlotItem::RenderAntialiased);
    fitCurve_->setItemAttribute(QwtPlotItem::AutoScale, false);   // its tails would stretch a log axis
    fitCurve_->setZ(25.0);
    fitCurve_->setVisible(false);
    fitCurve_->attach(plot_);
    lowMarker_ = new QwtPlotMarker;
    highMarker_ = new QwtPlotMarker;
    for (QwtPlotMarker* m : {lowMarker_, highMarker_}) {
        m->setLineStyle(QwtPlotMarker::VLine);
        m->setLinePen(QColor(255, 191, 0), 1.0, Qt::DashLine);
        m->attach(plot_);
    }
    // Right-drag zooms, left-drag scrolls (as on the levels histogram).
    navigator_ = new fv::ui::PlotNavigator(plot_);
    auto* fft = new QAction(tr("FFT of Histogram"), this);
    connect(fft, &QAction::triggered, this, [this] {
        if (!host_.requestSeries(QStringLiteral("histogram")))
            QMessageBox::information(this, tr("FFT"), tr("The FFT plugin is not loaded."));
    });
    navigator_->addMenuActions({fft});
    rangeOverlay_ = new RangeOverlay(plot_);   // after the navigator: picks and edge drags come first
    connect(rangeOverlay_, &RangeOverlay::rangeChosen, this, [this](double lo, double hi) {
        setPicking(false);
        FitSettings f = fit_;
        f.range = FitRangeValue{lo, hi};
        setFitSettings(f);
    });
    connect(rangeOverlay_, &RangeOverlay::pickCancelled, this, [this] { setPicking(false); });
    connect(this, &Panel::pickingChanged, rangeOverlay_, &RangeOverlay::setPicking);

    auto* controls = new QHBoxLayout;
    controls->addWidget(source_);
    controls->addWidget(binRule_);
    controls->addWidget(bins_);
    controls->addWidget(binWidth_);
    controls->addWidget(entropyM_);
    controls->addWidget(range_);
    controls->addWidget(low_);
    controls->addWidget(new QLabel(QStringLiteral("–")));
    controls->addWidget(high_);
    controls->addWidget(log_);
    controls->addWidget(cumulative_);
    controls->addStretch(1);
    controls->addWidget(fitButton);
    controls->addWidget(exportButton);
    controls->addWidget(copyButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(plot_, 1);
    layout->addWidget(info_);
    layout->addWidget(fitInfo_);

    refreshSources();
    syncControls();

    connect(source_, &QComboBox::activated, this, &Panel::readControls);
    connect(binRule_, &QComboBox::activated, this, &Panel::readControls);
    connect(bins_, &QSpinBox::editingFinished, this, &Panel::readControls);
    connect(binWidth_, &QLineEdit::editingFinished, this, &Panel::readControls);
    // Arrows and typing apply at once, so M can be stepped while watching the plot.
    connect(entropyM_, &QDoubleSpinBox::valueChanged, this, &Panel::readControls);
    connect(range_, &QComboBox::activated, this, &Panel::readControls);
    connect(low_, &QLineEdit::editingFinished, this, &Panel::readControls);
    connect(high_, &QLineEdit::editingFinished, this, &Panel::readControls);
    connect(log_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(cumulative_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(exportButton, &QToolButton::clicked, this, &Panel::exportCsv);
    connect(copyButton, &QToolButton::clicked, this, &Panel::copy);
    connect(fitButton, &QToolButton::clicked, this, &Panel::openFitDialog);
    connect(&host_, &fv::ui::PluginHost::shownEntryChanged, this, &Panel::recallFit);

    connect(&host_, &fv::ui::PluginHost::dataChanged, this, [this] { invalidate(); });
    connect(&host_, &fv::ui::PluginHost::displayChanged, this, [this] {
        updateLevelMarkers();
        if (settings_.range == RangeMode::Levels) invalidate();
    });
    connect(&host_, &fv::ui::PluginHost::viewChanged, this, [this] {
        if (settings_.source == "view") invalidate(kViewDelayMs);
    });
    connect(&host_, &fv::ui::PluginHost::roisChanged, this, [this] {
        refreshSources();
        if (!roiName(settings_.source).isEmpty()) invalidate();
    });
}

void Panel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (dirty_) invalidate();
}

void Panel::refreshSources() {
    const QSignalBlocker blocker(source_);
    source_->clear();
    source_->addItem(tr("Whole image"), QStringLiteral("image"));
    source_->addItem(tr("Visible area"), QStringLiteral("view"));
    for (const fv::Region& roi : host_.rois()) {
        const QString name = QString::fromStdString(roi.name);
        source_->addItem(tr("ROI %1").arg(name), QStringLiteral("roi:") + name);
    }
    int index = source_->findData(settings_.source);
    if (index < 0) {   // a removed ROI: keep it selectable so the choice is visible
        source_->addItem(tr("ROI %1 (gone)").arg(roiName(settings_.source)), settings_.source);
        index = source_->count() - 1;
    }
    source_->setCurrentIndex(index);
}

void Panel::syncControls() {
    const QSignalBlocker b1(source_), b2(bins_), b3(range_), b4(low_), b5(high_), b6(log_), b7(cumulative_),
        b8(binRule_), b9(binWidth_), b10(entropyM_);
    refreshSources();
    binRule_->setCurrentIndex(binRule_->findData(static_cast<int>(settings_.binRule)));
    bins_->setValue(settings_.bins);
    bins_->setVisible(settings_.binRule == fv::BinRule::Count);
    binWidth_->setText(QString::number(settings_.binWidth, 'g', 8));
    binWidth_->setVisible(settings_.binRule == fv::BinRule::Width);
    entropyM_->setValue(settings_.entropyM);
    entropyM_->setVisible(settings_.binRule == fv::BinRule::Entropy);
    range_->setCurrentIndex(static_cast<int>(settings_.range));
    const bool manual = settings_.range == RangeMode::Manual;
    low_->setEnabled(manual);
    high_->setEnabled(manual);
    // Shows the range used, so switching to Manual starts from it.
    const double lo = manual || result_.histogram.edges.empty() ? settings_.low : result_.low;
    const double hi = manual || result_.histogram.edges.empty() ? settings_.high : result_.high;
    low_->setText(QString::number(lo, 'g', 8));
    high_->setText(QString::number(hi, 'g', 8));
    log_->setChecked(settings_.log);
    cumulative_->setChecked(settings_.cumulative);
}

void Panel::readControls() {
    Settings s = settings_;
    s.source = source_->currentData().toString();
    const auto rule = static_cast<fv::BinRule>(binRule_->currentData().toInt());
    if (rule == fv::BinRule::Count && settings_.binRule != fv::BinRule::Count && !result_.histogram.counts.empty())
        s.bins = static_cast<int>(result_.histogram.counts.size());   // start from the bins shown
    else
        s.bins = bins_->value();
    bool okWidth = false;
    const double width = QLocale::c().toDouble(binWidth_->text(), &okWidth);
    if (rule == fv::BinRule::Width && settings_.binRule != fv::BinRule::Width && !result_.histogram.counts.empty())
        s.binWidth = (result_.histogram.edges.back() - result_.histogram.edges.front()) /
                     static_cast<double>(result_.histogram.counts.size());
    else if (okWidth && width > 0.0)
        s.binWidth = width;
    s.entropyM = entropyM_->value();
    s.binRule = rule;
    s.range = static_cast<RangeMode>(range_->currentIndex());
    if (s.range == RangeMode::Manual) {
        bool okLow = false, okHigh = false;
        const double lo = QLocale::c().toDouble(low_->text(), &okLow);
        const double hi = QLocale::c().toDouble(high_->text(), &okHigh);
        if (okLow) s.low = lo;
        if (okHigh) s.high = hi;
        if (settings_.range != RangeMode::Manual && !result_.histogram.edges.empty()) {
            s.low = result_.low;   // start from the range shown
            s.high = result_.high;
        }
    }
    s.log = log_->isChecked();
    s.cumulative = cumulative_->isChecked();
    setSettings(s);
}

void Panel::setSettings(const Settings& settings) {
    const bool display = settings.log != settings_.log;
    const bool compute = settings.source != settings_.source || settings.binRule != settings_.binRule ||
                         (settings.binRule == fv::BinRule::Count && settings.bins != settings_.bins) ||
                         (settings.binRule == fv::BinRule::Width && settings.binWidth != settings_.binWidth) ||
                         (settings.binRule == fv::BinRule::Entropy && settings.entropyM != settings_.entropyM) ||
                         settings.range != settings_.range || settings.cumulative != settings_.cumulative ||
                         (settings.range == RangeMode::Manual &&
                          (settings.low != settings_.low || settings.high != settings_.high));
    settings_ = settings;
    syncControls();
    if (compute || display) navigator_->reset();   // new range or axis type: show it all
    if (compute) invalidate();
    else if (display) updatePlot();
}

void Panel::invalidate(int delayMs) {
    dirty_ = true;
    if (isVisible()) timer_->start(delayMs);
    else host_.notifySeriesChanged(QStringLiteral("histogram"));   // a consumer (FFT) recomputes it when it asks
}

void Panel::recompute(bool wait) {
    dirty_ = false;
    timer_->stop();
    Result r;
    r.source = settings_.source;
    r.target = host_.displayName();
    r.plane = host_.plane();
    const fv::Frame& frame = host_.frame();
    std::optional<fv::Region> area;
    if (settings_.source == "view") {
        const QRectF v = host_.viewRect();
        area = fv::Region{};
        area->xMin = v.left();
        area->xMax = v.right();
        area->yMin = v.top();
        area->yMax = v.bottom();
    } else if (const QString roi = roiName(settings_.source); !roi.isEmpty()) {
        for (const fv::Region& region : host_.rois())
            if (QString::fromStdString(region.name) == roi) area = region;
        if (!area) r.error = tr("no ROI named \"%1\"").arg(roi);
    }
    if (frame.empty()) r.error = tr("no image");

    if (r.error.isEmpty()) {
        fv::HistogramSpec spec;
        if (settings_.range == RangeMode::Levels) {
            spec.low = host_.imageView()->displaySettings().levels.low;
            spec.high = host_.imageView()->displaySettings().levels.high;
        } else if (settings_.range == RangeMode::Manual) {
            spec.low = settings_.low;
            spec.high = settings_.high;
        }
        spec.bins.rule = settings_.binRule;
        spec.bins.count = static_cast<std::size_t>(std::max(settings_.bins, 1));
        spec.bins.width = settings_.binWidth;
        spec.bins.entropyM = settings_.entropyM;
        spec.cumulative = settings_.cumulative;
        if (!wait && fv::frameServer(frame)) {
            info_->setText(tr("Computing on the server…"));
            task_->run([this, r, frame, area, spec]() mutable -> std::function<void()> {
                computeHistogram(r, frame, area, spec);
                return [this, r = std::move(r)]() mutable { apply(std::move(r)); };
            });
            return;
        }
        computeHistogram(r, frame, area, spec);
    }
    task_->cancel();
    apply(std::move(r));
}

void Panel::apply(Result r) {
    result_ = std::move(r);
    syncControls();
    updatePlot();
    host_.notifySeriesChanged(QStringLiteral("histogram"));
    emit histogramChanged();
    if (!fitShown_) return;
    if (fit_.autoRefit) {
        runFit();
    } else {
        fitStale_ = true;
        updateFitPlot();
        emit fitChanged();
    }
}

const Result& Panel::result() {
    if (dirty_ || task_->busy()) recompute(true);   // callers (remote API, series) need it now
    return result_;
}

void Panel::updatePlot() {
    const fv::ValueHistogram& h = result_.histogram;
    const double floor = settings_.log ? 0.5 : 0.0;   // zero counts sit at the bottom of a log axis
    QVector<QPointF> points;
    for (std::size_t i = 0; i < h.counts.size(); ++i) points.append({h.edges[i], std::max(h.counts[i], floor)});
    if (!h.counts.empty()) points.append({h.edges.back(), std::max(h.counts.back(), floor)});
    curve_->setSamples(points);
    if (settings_.log) plot_->setAxisScaleEngine(QwtAxis::YLeft, new QwtLogScaleEngine);
    else plot_->setAxisScaleEngine(QwtAxis::YLeft, new QwtLinearScaleEngine);
    updateFitPlot();
    updateLevelMarkers();   // replots; a zoomed view is kept across data updates

    if (!result_.error.isEmpty()) {
        info_->setText(result_.error);
        return;
    }
    const double width = h.counts.empty() ? 0.0 : (h.edges.back() - h.edges.front()) / double(h.counts.size());
    QString text = tr("%1 values, %2 below and %3 above [%4, %5]; %6 bins of %7")
                       .arg(h.total)
                       .arg(h.below)
                       .arg(h.above)
                       .arg(result_.low, 0, 'g', 6)
                       .arg(result_.high, 0, 'g', 6)
                       .arg(h.counts.size())
                       .arg(width, 0, 'g', 4);
    if (result_.widened)
        text += tr(" (merged: one bin each would need more than %L1)").arg(fv::kMaxHistogramBins);
    info_->setText(text);
}

void Panel::updateLevelMarkers() {
    const fv::Levels levels = host_.imageView()->displaySettings().levels;
    lowMarker_->setXValue(levels.low);
    highMarker_->setXValue(levels.high);
    const bool show = !host_.frame().empty();
    lowMarker_->setVisible(show);
    highMarker_->setVisible(show);
    plot_->replot();
}

void Panel::setFitSettings(const FitSettings& fit) {
    fit_ = fit;
    store_.setValue(QStringLiteral("fit/model"), QString::fromStdString(fit_.model));
    store_.setValue(QStringLiteral("fit/statistic"), QString::fromLatin1(fv::fitStatisticName(fit_.statistic)));
    store_.setValue(QStringLiteral("fit/integrate"), fit_.integrate);
    store_.setValue(QStringLiteral("fit/autoRefit"), fit_.autoRefit);
    if (memory_.available()) memory_.setValue(QStringLiteral("fit"), fit_.toJson());
    emit fitSettingsChanged();
    if (fitShown_ && fit_.autoRefit) {
        runFit();
    } else {
        updateFitPlot();
        plot_->replot();
    }
}

void Panel::recallFit() {
    if (!memory_.available()) return;
    const QJsonValue saved = memory_.value(QStringLiteral("fit"));
    if (!saved.isObject()) return;
    fit_ = FitSettings::fromJson(saved.toObject(), fit_);
    emit fitSettingsChanged();
    updateFitPlot();
    plot_->replot();
}

std::vector<double> Panel::guessFit() const {
    const fv::ValueHistogram& h = result_.histogram;
    if (h.counts.empty() || h.cumulative) throw std::invalid_argument("fit: no histogram to fit");
    const double lo = fit_.range ? fit_.range->first : 0.0;
    const double hi = fit_.range ? fit_.range->second : 0.0;
    return fv::guessFit(fit_.model, h.edges, h.counts, lo, hi);
}

FitRangeValue Panel::displayLevels() const {
    const fv::Levels levels = host_.imageView()->displaySettings().levels;
    return {std::min(levels.low, levels.high), std::max(levels.low, levels.high)};
}

void Panel::runFit() {
    fitShown_ = true;
    fitStale_ = false;
    fitError_.clear();
    fitResult_.reset();
    const fv::ValueHistogram& h = result_.histogram;
    if (h.counts.empty()) {
        fitError_ = result_.error.isEmpty() ? tr("no histogram to fit") : result_.error;
    } else if (h.cumulative) {
        fitError_ = tr("a cumulative histogram cannot be fitted: untick Cumulative");
    } else {
        try {
            fv::FitOptions options;
            options.model = fit_.model;
            options.statistic = fit_.statistic;
            options.integrate = fit_.integrate;
            if (fit_.range) {
                options.low = fit_.range->first;
                options.high = fit_.range->second;
            }
            options.parameters = fit_.specs();
            // A parameter fixed without a value is held at its guess.
            std::optional<std::vector<double>> guess;
            const fv::FitModelInfo* info = fv::findFitModel(fit_.model);
            for (std::size_t i = 0; info && i < info->parameters.size(); ++i) {
                auto it = options.parameters.find(info->parameters[i].name);
                if (it == options.parameters.end() || !it->second.fixed || it->second.value) continue;
                if (!guess) guess = guessFit();
                it->second.value = (*guess)[i];
            }
            fitResult_ = fv::fitHistogram(h.edges, h.counts, options);
        } catch (const std::exception& e) {
            fitError_ = fitMessage(e);
        }
    }
    updateFitPlot();
    plot_->replot();
    emit fitChanged();
}

void Panel::clearFit() {
    fitShown_ = false;
    fitStale_ = false;
    fitResult_.reset();
    fitError_.clear();
    updateFitPlot();
    plot_->replot();
    emit fitChanged();
}

void Panel::setPicking(bool picking) {
    emit pickingChanged(picking);
    updateFitPlot();   // the range is shown while picking
    plot_->replot();
}

void Panel::openFitDialog() {
    if (!fitDialog_) {
        fitDialog_ = new FitDialog(*this, this);
        connect(fitDialog_, &QDialog::finished, this, [this] {
            setPicking(false);
            updateFitPlot();
            plot_->replot();
        });
    }
    fitDialog_->show();
    fitDialog_->raise();
    fitDialog_->activateWindow();
    updateFitPlot();
    plot_->replot();
}

void Panel::updateFitPlot() {
    const fv::ValueHistogram& h = result_.histogram;
    const bool dialogOpen = fitDialog_ && fitDialog_->isVisible();
    rangeOverlay_->setRange(fitShown_ || dialogOpen || rangeOverlay_->picking() ? fit_.range : std::nullopt);
    const bool curve = fitShown_ && fitResult_ && !h.cumulative && !h.counts.empty();
    if (curve) {
        const double width = (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size());
        fitCurve_->setSamples(fitCurvePoints(*fitResult_, fitResult_->values, fitResult_->low, fitResult_->high,
                                             width, settings_.log ? 1e-3 : 0.0));
    }
    fitCurve_->setVisible(curve);
    fitInfo_->setVisible(fitShown_);
    if (!fitShown_) return;
    if (!fitError_.isEmpty() || !fitResult_) {
        fitInfo_->setText(tr("Fit: %1").arg(fitError_));
        return;
    }
    QString text = fitSummary(*fitResult_);
    if (fitStale_) text += tr(" (out of date: the histogram changed)");
    fitInfo_->setText(text);
}

QString Panel::csv(QChar separator) const {
    QString text;
    QTextStream out(&text);
    const fv::ValueHistogram& h = result_.histogram;
    out << "# source " << result_.source << ", target " << result_.target << ", plane " << result_.plane
        << ", below " << h.below << ", above " << h.above << ", total " << h.total << "\n";
    out << "low" << separator << "high" << separator << (h.cumulative ? "cumulative" : "count") << "\n";
    for (std::size_t i = 0; i < h.counts.size(); ++i)
        out << QString::number(h.edges[i], 'g', 17) << separator << QString::number(h.edges[i + 1], 'g', 17)
            << separator << QString::number(h.counts[i], 'g', 17) << "\n";
    return text;
}

void Panel::exportCsv() {
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Export Histogram"), QStringLiteral("histogram.csv"), tr("CSV (*.csv)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(csv(',').toUtf8()) < 0)
        QMessageBox::warning(this, tr("Export Histogram"), tr("Cannot write %1: %2").arg(path, file.errorString()));
}

void Panel::copy() { QApplication::clipboard()->setText(csv('\t')); }

void Panel::applyJson(const QJsonObject& p) {
    Settings s = settings_;
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const QJsonValue v = it.value();
        if (key == "fit" || key == "fit_range" || key == "params" || key == "statistic" || key == "integrate" ||
            key == "auto_refit") {
            continue;   // below, once the histogram's settings are applied
        } else if (key == "source") {
            if (!v.isString()) throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'source' must be a string");
            const QString src = v.toString();
            s.source = src == "image" || src == "view" || src.startsWith("roi:") ? src : "roi:" + src;
        } else if (key == "bins") {
            if (v.isString()) {
                const std::optional<fv::BinRule> rule = fv::binRuleFromName(v.toString().toStdString());
                if (!rule || *rule == fv::BinRule::Count || *rule == fv::BinRule::Width)
                    throw RemoteError(RemoteError::Code::BadRequest,
                                      "histogram: 'bins' must be a count or one of auto, fd, scott, doane, "
                                      "entropy, sturges, rice, sqrt, integer (use bin_width= for fixed widths)");
                s.binRule = *rule;
            } else if (const double b = number(v, "bins"); b == 0) {   // 0: automatic, as before
                s.binRule = fv::BinRule::FreedmanDiaconis;
            } else if (b >= 1 && b <= double(fv::kMaxHistogramBins) && b == std::floor(b)) {
                s.binRule = fv::BinRule::Count;
                s.bins = static_cast<int>(b);
            } else {
                throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'bins' must be 1.." +
                                                                     std::to_string(fv::kMaxHistogramBins) + " or a rule name");
            }
        } else if (key == "bin_width") {
            const double w = number(v, "bin_width");
            if (!(w > 0.0)) throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'bin_width' must be > 0");
            s.binRule = fv::BinRule::Width;
            s.binWidth = w;
        } else if (key == "entropy_m") {
            const double m = number(v, "entropy_m");
            if (!(m >= 1.0 && m <= 10.0))
                throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'entropy_m' must be 1..10");
            s.entropyM = m;
        } else if (key == "range") {
            const QString r = v.toString();
            if (r == "data") s.range = RangeMode::Data;
            else if (r == "levels") s.range = RangeMode::Levels;
            else if (r == "manual") s.range = RangeMode::Manual;
            else throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'range' must be data, levels or manual");
        } else if (key == "low") {
            s.low = number(v, "low");
            s.range = RangeMode::Manual;
        } else if (key == "high") {
            s.high = number(v, "high");
            s.range = RangeMode::Manual;
        } else if (key == "log" || key == "cumulative") {
            if (!v.isBool()) throw RemoteError(RemoteError::Code::BadRequest, "histogram: '" + key.toStdString() + "' must be true or false");
            (key == "log" ? s.log : s.cumulative) = v.toBool();
        } else {
            throw RemoteError(RemoteError::Code::BadRequest, "histogram: unknown setting '" + key.toStdString() + "'");
        }
    }
    // entropy_m alone selects the entropy rule; with bins it only sets M.
    if (p.contains("entropy_m") && !p.contains("bins") && !p.contains("bin_width")) s.binRule = fv::BinRule::Entropy;
    // Only one of low/high given: keep the other from the range shown.
    if (s.range == RangeMode::Manual && settings_.range != RangeMode::Manual && !result_.histogram.edges.empty()) {
        if (!p.contains("low")) s.low = result_.low;
        if (!p.contains("high")) s.high = result_.high;
    }

    // The fit: checked in full before anything changes.
    const auto bad = [](const std::string& text) { return RemoteError(RemoteError::Code::BadRequest, "histogram: " + text); };
    FitSettings f = fit_;
    enum class FitAction { Keep, Run, Clear } action = FitAction::Keep;
    if (p.contains("fit")) {
        const QJsonValue v = p.value("fit");
        if (v.isString()) {
            const std::string id = v.toString().toStdString();
            if (!fv::findFitModel(id)) {
                std::string ids;
                for (const fv::FitModelInfo& m : fv::fitModels()) ids += (ids.empty() ? "" : ", ") + m.id;
                throw bad("no fit model \"" + id + "\" (models: " + ids + ")");
            }
            f.model = id;
            action = FitAction::Run;
        } else if (v.isBool()) {
            action = v.toBool() ? FitAction::Run : FitAction::Clear;
        } else if (v.isNull()) {
            action = FitAction::Clear;
        } else {
            throw bad("'fit' must be a model name, true, false or null");
        }
    }
    if (p.contains("fit_range")) {
        const QJsonValue v = p.value("fit_range");
        if (v.isNull()) {
            f.range.reset();
        } else if (v.isString() && v.toString() == "levels") {
            f.range = displayLevels();
        } else {
            const QJsonArray a = v.toArray();
            const std::optional<double> lo = a.size() == 2 ? numberOrNone(a[0]) : std::nullopt;
            const std::optional<double> hi = a.size() == 2 ? numberOrNone(a[1]) : std::nullopt;
            if (!lo || !hi || !(*lo < *hi)) throw bad("'fit_range' must be (low, high) with low < high, \"levels\" or null");
            f.range = FitRangeValue{*lo, *hi};
        }
    }
    if (p.contains("statistic")) {
        const auto st = fv::fitStatisticFromName(p.value("statistic").toString().toStdString());
        if (!st) throw bad("'statistic' must be \"poisson\" or \"least_squares\" (\"chi2\")");
        f.statistic = *st;
    }
    for (const char* key : {"integrate", "auto_refit"}) {
        if (!p.contains(key)) continue;
        if (!p.value(key).isBool()) throw bad(std::string("'") + key + "' must be true or false");
        (std::strcmp(key, "integrate") == 0 ? f.integrate : f.autoRefit) = p.value(key).toBool();
    }
    if (p.contains("params")) {   // replaces what was set for the model
        const QJsonValue v = p.value("params");
        if (!v.isObject() && !v.isNull()) throw bad("'params' must be a dict of parameter name to settings");
        const fv::FitModelInfo* info = fv::findFitModel(f.model);
        std::map<std::string, fv::FitParameterSpec> specs;
        const QJsonObject params = v.toObject();
        for (auto it = params.begin(); it != params.end(); ++it) {
            const std::string name = it.key().toStdString();
            const bool known = std::any_of(info->parameters.begin(), info->parameters.end(),
                                           [&](const fv::FitParameterInfo& q) { return q.name == name; });
            if (!known) {
                std::string names;
                for (const fv::FitParameterInfo& q : info->parameters) names += (names.empty() ? "" : ", ") + q.name;
                throw bad("the " + info->id + " model has no parameter \"" + name + "\" (it has " + names + ")");
            }
            fv::FitParameterSpec spec;
            if (it.value().isDouble()) {   // a number alone: the start value
                spec.value = numberOrNone(it.value());
            } else if (it.value().isObject()) {
                const QJsonObject o = it.value().toObject();
                for (auto k = o.begin(); k != o.end(); ++k) {
                    const QString& field = k.key();
                    if (field == "fixed") {
                        if (!k.value().isBool()) throw bad("'fixed' of " + name + " must be true or false");
                        spec.fixed = k.value().toBool();
                        continue;
                    }
                    std::optional<double> number;
                    if (!k.value().isNull()) {
                        number = numberOrNone(k.value());
                        if (!number) throw bad("'" + field.toStdString() + "' of " + name + " must be a number");
                    }
                    if (field == "value") spec.value = number;
                    else if (field == "lower" || field == "min") spec.lower = number;
                    else if (field == "upper" || field == "max") spec.upper = number;
                    else throw bad("unknown setting '" + field.toStdString() + "' of " + name +
                                   " (value, fixed, lower/min, upper/max)");
                }
            } else {
                throw bad("the settings of " + name + " must be a number (the start) or a dict");
            }
            if (spec.lower && spec.upper && !(*spec.lower <= *spec.upper))
                throw bad("the bounds of " + name + " are empty");
            specs[name] = spec;
        }
        if (specs.empty()) f.parameters.erase(f.model);
        else f.parameters[f.model] = specs;
    }

    setSettings(s);
    const bool fitChangedHere = p.contains("fit") || p.contains("fit_range") || p.contains("params") ||
                                p.contains("statistic") || p.contains("integrate") || p.contains("auto_refit");
    if (action == FitAction::Clear) clearFit();
    if (fitChangedHere) setFitSettings(f);
    if (action == FitAction::Run) {
        result();   // the histogram for these settings, computed now
        runFit();
    }
}

QJsonObject Panel::resultJson() {
    const Result& r = result();
    const fv::ValueHistogram& h = r.histogram;
    QJsonObject json{{"source", r.source},
                       {"target", r.target},
                       {"plane", static_cast<qint64>(r.plane)},
                       {"bins", static_cast<qint64>(h.counts.size())},
                       {"bin_rule", fv::binRuleName(settings_.binRule)},
                       {"bin_width", h.counts.empty() ? 0.0
                                                      : (h.edges.back() - h.edges.front()) / double(h.counts.size())},
                       {"widened", r.widened},
                       {"entropy_m", settings_.entropyM},
                       {"low", r.low},
                       {"high", r.high},
                       {"range", rangeName(settings_.range)},
                       {"log", settings_.log},
                       {"cumulative", h.cumulative},
                       {"below", static_cast<qint64>(h.below)},
                       {"above", static_cast<qint64>(h.above)},
                       {"total", static_cast<qint64>(h.total)},
                       {"error", r.error}};
    if (fitShown_ && fitResult_) json["fit"] = fitJson(*fitResult_);
    else if (fitShown_) json["fit_error"] = fitError_;
    return json;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Histogram"), QStringLiteral("histogramDock"));
    auto* action = dock->toggleViewAction();
    action->setText(tr("&Histogram"));
    action->setShortcut(QKeySequence(Qt::Key_H));
    action->setToolTip(tr("Show the value histogram (H)"));
    host.addToolAction(action);

    // The counts for other plugins (FFT), with its bins.
    host.addSeries(QStringLiteral("histogram"), tr("Histogram"), tr("Histogram"), [this] {
        const Result& r = panel_->result();
        const fv::ValueHistogram& h = r.histogram;
        fv::Series s;
        s.title = tr("Histogram (%1)").arg(r.source).toStdString();
        s.x = {tr("value").toStdString(), {}};
        s.y = {(h.cumulative ? tr("cumulative count") : tr("count")).toStdString(), {}};
        if (!h.counts.empty()) s.position = fv::Series::Bins{h.edges};
        s.values = h.counts;
        return s;
    });

    // Python: viewer.histogram(**settings) -> the plotted data. Settings, if
    // given, change the panel first.
    host.addRemoteMethod("histogram", "get", [this](const QJsonObject& params) {
        panel_->applyJson(params);
        fv::remote::PluginResult result;
        const QJsonObject json = panel_->resultJson();   // computes if needed
        const fv::ValueHistogram& h = panel_->result().histogram;
        result.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
        addArray(result, "edges", h.edges);
        addArray(result, "counts", h.counts);
        // The fit shown: its curve as counts per bin, and its covariance.
        if (const auto& fit = panel_->fitResult(); panel_->fitShown() && fit && !h.counts.empty() && !h.cumulative) {
            const double width = (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size());
            std::vector<double> x, y;
            for (const QPointF& point : fitCurvePoints(*fit, fit->values, fit->low, fit->high, width)) {
                x.push_back(point.x());
                y.push_back(point.y());
            }
            addArray(result, "fit_x", x);
            addArray(result, "fit_y", y);
            addArray(result, "fit_covariance", fit->covariance);
        }
        return result;
    });

    // Python: viewer.fit_models() -> the models and their parameters.
    host.addRemoteMethod("histogram", "models", [](const QJsonObject&) {
        fv::remote::PluginResult result;
        result.json = QJsonDocument(modelsJson()).toJson(QJsonDocument::Compact).toStdString();
        return result;
    });
}

} // namespace fv::plugins::histogram
