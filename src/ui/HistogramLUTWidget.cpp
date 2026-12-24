#include "fv/ui/HistogramLUTWidget.h"

#include "fv/ui/GradientEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QSettings>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPen>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_marker.h>
#include <qwt_interval.h>
#include <qwt_plot_zoneitem.h>
#include <qwt_scale_div.h>
#include <qwt_scale_draw.h>
#include <qwt_scale_map.h>
#include <qwt_scale_widget.h>
#include <qwt_scale_engine.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <utility>

namespace fv::ui {

namespace {
constexpr int kGrabPixels = 5;
constexpr int kClickSlopPixels = 3;      // right-press moves less than this → context menu
constexpr double kZoomPerPixel = 0.01;   // exp(pixels × this) = zoom factor
const QColor kLevelColour(255, 200, 0);
const QColor kContrastBiasColour(0, 190, 230);   // as in GradientEditor

/// `value` with `digits` significant digits as short as possible:
/// 12500 → "1.25e4", 0.00031 → "3.1e-4", 2 → "2", 0 → "0".
std::string compactScientific(double value, int digits) {
    if (value == 0.0 || !std::isfinite(value)) return value == 0.0 ? "0" : std::to_string(value);
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.*e", std::max(0, digits - 1), value);
    std::string text(buffer);
    const std::size_t e = text.find('e');
    std::string mantissa = text.substr(0, e);
    const int exponent = std::stoi(text.substr(e + 1));
    if (mantissa.find('.') != std::string::npos) {
        mantissa.erase(mantissa.find_last_not_of('0') + 1);
        if (mantissa.back() == '.') mantissa.pop_back();
    }
    return exponent == 0 ? mantissa : mantissa + "e" + std::to_string(exponent);
}

/// Fewest significant digits (1–15) that give every tick a distinct label
/// that reads back within 0.1% of the tick spacing.
int digitsForTicks(const QList<double>& ticks) {
    if (ticks.size() < 2) return 3;
    double step = std::abs(ticks[1] - ticks[0]);
    for (qsizetype i = 2; i < ticks.size(); ++i) step = std::min(step, std::abs(ticks[i] - ticks[i - 1]));
    for (int digits = 1; digits < 15; ++digits) {
        std::vector<std::string> labels;
        bool ok = true;
        for (double t : ticks) {
            const std::string label = compactScientific(t, digits);
            if (std::abs(std::stod(label) - t) > step * 1e-3 ||
                std::find(labels.begin(), labels.end(), label) != labels.end()) {
                ok = false;
                break;
            }
            labels.push_back(label);
        }
        if (ok) return digits;
    }
    return 15;
}

/// Value-axis labels: Qwt's default, or compact scientific notation.
class ValueScaleDraw : public QwtScaleDraw {
public:
    explicit ValueScaleDraw(bool scientific) : scientific_(scientific) {}

    QwtText label(double value) const override {
        if (!scientific_) return QwtScaleDraw::label(value);
        const QList<double> ticks = scaleDiv().ticks(QwtScaleDiv::MajorTick);
        // Ticks at (rounding-error) zero print as "0", not "1e-17".
        const double step = ticks.size() > 1 ? std::abs(ticks[1] - ticks[0]) : 0.0;
        if (std::abs(value) < step * 1e-9) value = 0.0;
        return QwtText(QString::fromStdString(compactScientific(value, digitsForTicks(ticks))));
    }

private:
    bool scientific_;
};
} // namespace

HistogramLUTWidget::HistogramLUTWidget(QWidget* parent) : QWidget(parent) {
    plot_ = new QwtPlot(this);
    plot_->setMinimumWidth(90);
    plot_->enableAxis(QwtAxis::XBottom, false);
    plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtLogScaleEngine);
    plot_->setAxisScale(QwtAxis::XBottom, 10.0, 1.0);   // reversed: counts grow leftwards
    plot_->setAxisScale(QwtAxis::YLeft, 0.0, 1.0);
    plot_->setAxisScaleDraw(QwtAxis::YLeft, new ValueScaleDraw(scientific_));
    QwtScaleWidget* valueAxis = plot_->axisWidget(QwtAxis::YLeft);
    valueAxis->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(valueAxis, &QWidget::customContextMenuRequested, this, [this, valueAxis](const QPoint& pos) {
        QMenu menu(this);
        QAction* scientific = menu.addAction(tr("Scientific notation"));
        scientific->setCheckable(true);
        scientific->setChecked(scientific_);
        connect(scientific, &QAction::toggled, this, &HistogramLUTWidget::setScientificLabels);
        menu.exec(valueAxis->mapToGlobal(pos));
    });
    plot_->setCanvasBackground(palette().color(QPalette::Base));

    curve_ = new QwtPlotCurve(tr("histogram"));
    curve_->setOrientation(Qt::Horizontal);   // fill towards the vertical baseline
    curve_->setBaseline(1.0);                  // counts are plotted as count + 1 (log axis)
    curve_->setPen(QColor(130, 130, 170));
    curve_->setBrush(QColor(130, 130, 170, 110));
    curve_->setRenderHint(QwtPlotItem::RenderAntialiased);
    curve_->attach(plot_);

    zone_ = new QwtPlotZoneItem;
    zone_->setOrientation(Qt::Horizontal);   // band between two y values
    zone_->setBrush(QColor(kLevelColour.red(), kLevelColour.green(), kLevelColour.blue(), 45));
    zone_->setPen(QPen(Qt::NoPen));
    zone_->attach(plot_);

    for (QwtPlotMarker** line : {&lowLine_, &highLine_}) {
        *line = new QwtPlotMarker;
        (*line)->setLineStyle(QwtPlotMarker::HLine);
        (*line)->setLinePen(kLevelColour, 2.0);
        (*line)->attach(plot_);
    }
    effectiveZone_ = new QwtPlotZoneItem;
    effectiveZone_->setOrientation(Qt::Horizontal);
    effectiveZone_->setBrush(QColor(kContrastBiasColour.red(), kContrastBiasColour.green(),
                                    kContrastBiasColour.blue(), 70));
    effectiveZone_->setPen(QPen(Qt::NoPen));
    effectiveZone_->setZ(zone_->z() + 1);
    effectiveZone_->setVisible(false);
    effectiveZone_->attach(plot_);
    for (QwtPlotMarker** line : {&effectiveLowLine_, &effectiveHighLine_}) {
        *line = new QwtPlotMarker;
        (*line)->setLineStyle(QwtPlotMarker::HLine);
        (*line)->setLinePen(kContrastBiasColour, 2.0, Qt::DashLine);
        (*line)->setVisible(false);
        (*line)->attach(plot_);
    }

    plot_->canvas()->setMouseTracking(true);
    // Right button events go to the event filter: a click opens the menu, a drag zooms.
    plot_->canvas()->setContextMenuPolicy(Qt::PreventContextMenu);
    plot_->canvas()->installEventFilter(this);

    gradient_ = new GradientEditor(this);
    connect(gradient_, &GradientEditor::colorMapChanged, this, &HistogramLUTWidget::colorMapChanged);

    stretchBox_ = new QComboBox(this);
    for (fv::Stretch s : fv::allStretches()) stretchBox_->addItem(QString::fromUtf8(fv::stretchName(s).data(),
                                                                                    static_cast<int>(fv::stretchName(s).size())));
    stretchBox_->setToolTip(tr("Stretch applied between the levels"));
    connect(stretchBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        updateLevelItems();   // the contrast/bias markers move with the stretch
        if (index >= 0) emit stretchChanged(fv::allStretches()[static_cast<std::size_t>(index)]);
    });

    auto* stretchedBox = new QCheckBox(tr("Stretched histogram"), this);
    stretchedBox->setChecked(gradient_->stretchedHistogramVisible());
    stretchedBox->setToolTip(tr("Show the histogram of stretched pixel values beside the colour bar"));
    connect(stretchedBox, &QCheckBox::toggled, this, [this](bool visible) {
        gradient_->setStretchedHistogramVisible(visible);
        emit stretchedHistogramToggled(visible);
    });

    // Auto: the chosen method; its arrow chooses (for every view, saved).
    auto* autoButton = autoButton_ = new QToolButton(this);
    autoButton->setText(tr("Auto"));
    autoButton->setPopupMode(QToolButton::MenuButtonPopup);
    autoMenu_ = new QMenu(autoButton);
    autoButton->setMenu(autoMenu_);
    connect(autoMenu_, &QMenu::aboutToShow, this, &HistogramLUTWidget::fillAutoMenu);
    autoButton->installEventFilter(this);   // its tooltip names the method in use
    connect(autoButton, &QToolButton::clicked, this, [this] { emit autoLevelsRequested(autoMethod()); });

    auto* minMaxButton = new QToolButton(this);
    minMaxButton->setText(tr("Min/Max"));
    minMaxButton->setToolTip(tr("Levels from the data minimum and maximum"));
    connect(minMaxButton, &QToolButton::clicked, this, [this] {
        fv::AutoLevels minMax;
        minMax.mode = fv::AutoLevelMode::MinMax;
        emit autoLevelsRequested(minMax);
    });

    boxButton_ = new QToolButton(this);
    boxButton_->setText(tr("Box"));
    boxButton_->setCheckable(true);
    boxButton_->setToolTip(tr("Levels from a box: drag a box on the image to set the levels from the pixels "
                              "inside it, with the Auto method. Esc cancels."));
    connect(boxButton_, &QToolButton::toggled, this, &HistogramLUTWidget::boxLevelsRequested);

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(2);
    top->addWidget(plot_, 1);
    top->addWidget(gradient_);

    logButton_ = new QToolButton(this);
    logButton_->setText(tr("Log"));
    logButton_->setCheckable(true);
    logButton_->setChecked(logCounts_);
    logButton_->setToolTip(tr("Log histogram counts (unchecked: linear)"));
    connect(logButton_, &QToolButton::toggled, this, &HistogramLUTWidget::setLogCounts);

    auto* reverseButton = new QToolButton(this);
    reverseButton->setText(QStringLiteral("⇅"));
    reverseButton->setToolTip(tr("Reverse the colour map (e.g. grey_r: brighter values darker, the usual way "
                                 "to print astronomical images); also in the colour bar's right-click menu"));
    connect(reverseButton, &QToolButton::clicked, gradient_, &GradientEditor::reverse);

    // Shown only while the colour map has a contrast or bias of its own,
    // with their values.
    contrastBiasButton_ = new QToolButton(this);
    contrastBiasButton_->setToolTip(tr("The colour map's contrast and bias (set by right-dragging the image in "
                                       "Contrast/bias mode). Click to reset them to 1 and 0.5."));
    contrastBiasButton_->hide();
    connect(contrastBiasButton_, &QToolButton::clicked, this, &HistogramLUTWidget::contrastBiasResetRequested);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->addWidget(autoButton);
    buttons->addWidget(minMaxButton);
    buttons->addWidget(boxButton_);
    buttons->addStretch(1);
    buttons->addWidget(reverseButton);
    buttons->addWidget(logButton_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(top, 1);
    auto* stretchRow = new QHBoxLayout;
    stretchRow->setContentsMargins(0, 0, 0, 0);
    stretchRow->addWidget(stretchBox_, 1);
    stretchRow->addWidget(contrastBiasButton_);
    layout->addLayout(stretchRow);
    layout->addWidget(stretchedBox);
    layout->addLayout(buttons);

    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setMinimumWidth(150);
    updateLevelItems();
}

void HistogramLUTWidget::setHistogram(const fv::Histogram& histogram) {
    histogram_ = histogram;
    dataLow_ = histogram.low;
    dataHigh_ = histogram.high > histogram.low ? histogram.high : histogram.low + 1.0;
    hasData_ = true;
    hasDetail_ = false;   // the owner sends a new one for the zoomed range
    if (zoomed_ && (viewHigh_ <= dataLow_ || viewLow_ >= dataHigh_)) zoomed_ = false;   // new data elsewhere
    updateCurve();
    updateValueAxis();
}

void HistogramLUTWidget::updateCurve() {
    // Log axis: counts are plotted as count + 1 so empty bins sit on the
    // baseline at 1. Linear axis: plain counts from 0.
    const double offset = logCounts_ ? 1.0 : 0.0;
    // Zoomed: use the detail histogram while it covers the visible part of the data.
    bool useDetail = false;
    if (zoomed_ && hasDetail_) {
        const double tol = (detail_.high - detail_.low) * 1e-9;
        useDetail = detail_.low <= std::max(viewLow_, dataLow_) + tol &&
                    detail_.high >= std::min(viewHigh_, dataHigh_) - tol;
    }
    const fv::Histogram& h = useDetail ? detail_ : histogram_;
    QVector<QPointF> samples;
    if (hasData_) {
        samples.reserve(static_cast<qsizetype>(h.counts.size()) + 2);
        // Close the outline at both ends so the fill looks like a histogram.
        samples.append({offset, h.low});
        for (std::size_t i = 0; i < h.counts.size(); ++i)
            samples.append({static_cast<double>(h.counts[i]) + offset, h.binCenter(i)});
        samples.append({offset, h.high});
    }
    double maxCount = offset;
    for (const QPointF& p : samples) maxCount = std::max(maxCount, p.x());

    curve_->setBaseline(offset);
    curve_->setSamples(samples);
    // Reversed axes: counts grow leftwards.
    if (logCounts_) {
        plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtLogScaleEngine);
        plot_->setAxisScale(QwtAxis::XBottom, std::max(10.0, maxCount * 1.3), 1.0);
    } else {
        plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtLinearScaleEngine);
        plot_->setAxisScale(QwtAxis::XBottom, std::max(1.0, maxCount * 1.05), 0.0);
    }
    plot_->replot();
}

void HistogramLUTWidget::setScientificLabels(bool scientific) {
    if (scientific == scientific_) return;
    scientific_ = scientific;
    // A new scale draw drops the cached labels; the axis re-measures its width.
    plot_->setAxisScaleDraw(QwtAxis::YLeft, new ValueScaleDraw(scientific_));
    plot_->replot();
}

void HistogramLUTWidget::setLogCounts(bool log) {
    {
        const QSignalBlocker blocker(logButton_);
        logButton_->setChecked(log);
    }
    gradient_->setLogCounts(log);
    if (log == logCounts_) return;
    logCounts_ = log;
    updateCurve();
}

std::optional<std::pair<double, double>> HistogramLUTWidget::zoomRange() const {
    if (!zoomed_) return std::nullopt;
    return std::make_pair(viewLow_, viewHigh_);
}

void HistogramLUTWidget::setDetailHistogram(const fv::Histogram& histogram) {
    if (!zoomed_) return;
    detail_ = histogram;
    hasDetail_ = !histogram.counts.empty() && histogram.high > histogram.low;
    updateCurve();
}

void HistogramLUTWidget::resetZoom() {
    if (!zoomed_) return;
    zoomed_ = false;
    hasDetail_ = false;
    updateCurve();
    updateValueAxis();
    emit viewRangeChanged();
}

void HistogramLUTWidget::setView(double low, double high) {
    const double minSpan = std::max(1e-12, (dataHigh_ - dataLow_) * 1e-6);
    if (high - low < minSpan) {
        const double mid = 0.5 * (low + high);
        low = mid - 0.5 * minSpan;
        high = mid + 0.5 * minSpan;
    }
    zoomed_ = true;
    viewLow_ = low;
    viewHigh_ = high;
    updateCurve();   // falls back to the coarse histogram outside the detail range
    updateValueAxis();
}

void HistogramLUTWidget::showMenu(const QPoint& globalPos) {
    QMenu menu(this);
    QAction* reset = menu.addAction(tr("Reset zoom"), this, [this] { resetZoom(); });
    reset->setEnabled(zoomed_);
    menu.exec(globalPos);
}

void HistogramLUTWidget::clearHistogram() {
    hasData_ = false;
    zoomed_ = false;
    hasDetail_ = false;
    updateCurve();
    updateValueAxis();
    gradient_->clearStretchedHistogram();
}

bool HistogramLUTWidget::stretchedHistogramVisible() const {
    return gradient_->stretchedHistogramVisible();
}

void HistogramLUTWidget::setStretchedHistogram(const fv::StretchedHistogram& histogram) {
    gradient_->setStretchedHistogram(histogram);
}

void HistogramLUTWidget::setLevels(fv::Levels levels) {
    levels_ = levels;
    updateLevelItems();
    updateValueAxis();
}

void HistogramLUTWidget::setColorMap(const fv::ColorMap& map) {
    gradient_->setColorMap(map);
}

void HistogramLUTWidget::setContrastBias(double contrast, double bias) {
    contrast_ = contrast;
    bias_ = bias;
    gradient_->setContrastBias(contrast, bias);
    contrastBiasButton_->setText(tr("C %1  B %2").arg(contrast, 0, 'f', 2).arg(bias, 0, 'f', 2));
    contrastBiasButton_->setVisible(contrast != fv::kDefaultColorContrast || bias != fv::kDefaultColorBias);
    updateLevelItems();
}

void HistogramLUTWidget::setStretch(fv::Stretch stretch) {
    const auto& all = fv::allStretches();
    const auto it = std::find(all.begin(), all.end(), stretch);
    {
        const QSignalBlocker blocker(stretchBox_);
        stretchBox_->setCurrentIndex(it == all.end() ? 0 : static_cast<int>(it - all.begin()));
    }
    updateLevelItems();
}

fv::Stretch HistogramLUTWidget::currentStretch() const {
    const int index = stretchBox_->currentIndex();
    const auto& all = fv::allStretches();
    return index >= 0 && static_cast<std::size_t>(index) < all.size() ? all[static_cast<std::size_t>(index)]
                                                                      : fv::Stretch::Linear;
}

void HistogramLUTWidget::updateLevelItems() {
    zone_->setInterval(levels_.low, levels_.high);
    lowLine_->setYValue(levels_.low);
    highLine_->setYValue(levels_.high);
    // Contrast/bias: where the colours reach the map's ends, as data values
    // (the levels a window/level drag would give). Only inside the levels:
    // beyond them nothing changes colour.
    const bool contrastBias = contrast_ != fv::kDefaultColorContrast || bias_ != fv::kDefaultColorBias;
    const fv::Levels ends = fv::contrastBiasLevels(levels_, currentStretch(), contrast_, bias_);
    const bool showLow = contrastBias && ends.low > levels_.low && ends.low < levels_.high;
    const bool showHigh = contrastBias && ends.high > levels_.low && ends.high < levels_.high;
    effectiveLowLine_->setVisible(showLow);
    effectiveHighLine_->setVisible(showHigh);
    if (showLow) effectiveLowLine_->setYValue(ends.low);
    if (showHigh) effectiveHighLine_->setYValue(ends.high);
    // Shaded between the ends while at least one is inside the levels
    // (otherwise it would cover the whole band and hide the levels drag).
    effectiveZone_->setVisible(showLow || showHigh);
    if (showLow || showHigh)
        effectiveZone_->setInterval(std::max(ends.low, levels_.low), std::min(ends.high, levels_.high));
    plot_->replot();
}

void HistogramLUTWidget::updateValueAxis() {
    if (zoomed_) {
        plot_->setAxisScale(QwtAxis::YLeft, viewLow_, viewHigh_);
        plot_->replot();
        return;
    }
    double lo = hasData_ ? std::min(dataLow_, levels_.low) : levels_.low;
    double hi = hasData_ ? std::max(dataHigh_, levels_.high) : levels_.high;
    if (!(hi > lo)) hi = lo + 1.0;
    const double pad = (hi - lo) * 0.02;
    plot_->setAxisScale(QwtAxis::YLeft, lo - pad, hi + pad);
    plot_->replot();
}

HistogramLUTWidget::Drag HistogramLUTWidget::hitTest(double canvasY, bool shift) const {
    const double yLow = plot_->transform(QwtAxis::YLeft, levels_.low);
    const double yHigh = plot_->transform(QwtAxis::YLeft, levels_.high);
    auto near = [&](const QwtPlotMarker* m) {
        return m->isVisible() && std::abs(canvasY - plot_->transform(QwtAxis::YLeft, m->yValue())) <= kGrabPixels;
    };
    // Shift on a level edge grabs that end of the colours instead: the way
    // to start contrast/bias from the panel when the markers are hidden.
    if (std::abs(canvasY - yHigh) <= kGrabPixels) return shift ? Drag::EndHigh : Drag::High;
    if (std::abs(canvasY - yLow) <= kGrabPixels) return shift ? Drag::EndLow : Drag::Low;
    if (near(effectiveHighLine_)) return Drag::EndHigh;
    if (near(effectiveLowLine_)) return Drag::EndLow;
    if (effectiveZone_->isVisible()) {
        const QwtInterval z = effectiveZone_->interval();
        const double y0 = plot_->transform(QwtAxis::YLeft, z.minValue());
        const double y1 = plot_->transform(QwtAxis::YLeft, z.maxValue());
        if (canvasY > std::min(y0, y1) && canvasY < std::max(y0, y1)) return Drag::EndBoth;
    }
    if (canvasY > std::min(yLow, yHigh) && canvasY < std::max(yLow, yHigh))
        return shift ? Drag::EndBoth : Drag::Both;
    return Drag::None;
}

double HistogramLUTWidget::stretchedAt(double value) const {
    const double span = levels_.high - levels_.low;
    if (!(span > 0.0)) return 0.0;
    return fv::applyStretch(currentStretch(), std::clamp((value - levels_.low) / span, 0.0, 1.0));
}

void HistogramLUTWidget::dragColorEnd(double value) {
    // In stretched units s the colours run from s0 = bias - 0.5/contrast to
    // s1 = bias + 0.5/contrast. The dragged end follows the cursor, kept
    // inside the levels; the other stays where it is.
    if (!(levels_.high > levels_.low)) return;
    if (drag_ == Drag::EndBoth) {   // slide both ends: the bias, by the move in s
        setContrastBias(contrast_, pressBias_ + stretchedAt(value) - pressStretched_);
        emit contrastBiasChanged(contrast_, bias_);
        return;
    }
    const double s = stretchedAt(value);
    double s0 = bias_ - 0.5 / contrast_;
    double s1 = bias_ + 0.5 / contrast_;
    constexpr double kMinWidth = 1.0 / 50.0;   // the view's highest contrast
    if (drag_ == Drag::EndLow) s0 = std::min(s, s1 - kMinWidth);
    else s1 = std::max(s, s0 + kMinWidth);
    setContrastBias(1.0 / (s1 - s0), 0.5 * (s0 + s1));
    emit contrastBiasChanged(contrast_, bias_);
}

namespace {

const QString kAutoModeKey = QStringLiteral("levels/autoMethod");
const QString kLowPercentKey = QStringLiteral("levels/lowPercent");
const QString kHighPercentKey = QStringLiteral("levels/highPercent");
const QString kContrastKey = QStringLiteral("levels/zscaleContrast");
const QString kSigmaKey = QStringLiteral("levels/clipSigma");

fv::AutoLevels& currentAutoMethod() {
    static fv::AutoLevels method = [] {
        const QSettings settings;
        fv::AutoLevels m;
        const std::string name = settings.value(kAutoModeKey).toString().toStdString();
        if (const auto mode = fv::autoLevelModeFromName(name); mode && *mode != fv::AutoLevelMode::MinMax)
            m.mode = *mode;
        m.lowPercent = settings.value(kLowPercentKey, m.lowPercent).toDouble();
        m.highPercent = settings.value(kHighPercentKey, m.highPercent).toDouble();
        m.contrast = settings.value(kContrastKey, m.contrast).toDouble();
        m.sigma = settings.value(kSigmaKey, m.sigma).toDouble();
        if (!(m.lowPercent >= 0 && m.lowPercent < m.highPercent && m.highPercent <= 100)) {
            m.lowPercent = 0.5;
            m.highPercent = 99.5;
        }
        if (!(m.contrast > 0)) m.contrast = 0.25;
        if (!(m.sigma > 0)) m.sigma = 3.0;
        return m;
    }();
    return method;
}

QString number(double v) {
    return QLocale().toString(v, 'g', 4);
}

} // namespace

fv::AutoLevels HistogramLUTWidget::autoMethod() {
    return currentAutoMethod();
}

void HistogramLUTWidget::setAutoMethod(const fv::AutoLevels& method) {
    currentAutoMethod() = method;
    QSettings settings;
    const std::string_view mode = fv::autoLevelModeName(method.mode);
    settings.setValue(kAutoModeKey, QString::fromUtf8(mode.data(), static_cast<qsizetype>(mode.size())));
    settings.setValue(kLowPercentKey, method.lowPercent);
    settings.setValue(kHighPercentKey, method.highPercent);
    settings.setValue(kContrastKey, method.contrast);
    settings.setValue(kSigmaKey, method.sigma);
}

QString HistogramLUTWidget::describe(const fv::AutoLevels& method) {
    switch (method.mode) {
    case fv::AutoLevelMode::MinMax: return tr("Min/Max");
    case fv::AutoLevelMode::Percentile:
        return tr("Percentiles %1–%2 %").arg(number(method.lowPercent), number(method.highPercent));
    case fv::AutoLevelMode::ZScale: return tr("ZScale (contrast %1)").arg(number(method.contrast));
    case fv::AutoLevelMode::SigmaClip: return tr("σ-clipped (median ± %1σ)").arg(number(method.sigma));
    }
    return {};
}

void HistogramLUTWidget::chooseAutoMethod(const fv::AutoLevels& method) {
    setAutoMethod(method);
    emit autoLevelsRequested(method);
}

void HistogramLUTWidget::fillAutoMenu() {
    autoMenu_->clear();
    const fv::AutoLevels current = autoMethod();
    auto addChoice = [this, &current](QMenu* menu, const QString& label, const fv::AutoLevels& method) {
        QAction* a = menu->addAction(label, this, [this, method] { chooseAutoMethod(method); });
        a->setCheckable(true);
        a->setChecked(method == current);
    };

    QMenu* percentiles = autoMenu_->addMenu(tr("Percentiles"));
    bool presetPercentiles = false;
    for (const auto& [low, high] : std::vector<std::pair<double, double>>{
             {0.1, 99.9}, {0.25, 99.75}, {0.5, 99.5}, {1, 99}, {2, 98}, {5, 95}}) {
        fv::AutoLevels m = current;
        m.mode = fv::AutoLevelMode::Percentile;
        m.lowPercent = low;
        m.highPercent = high;
        addChoice(percentiles, tr("%1–%2 %").arg(number(low), number(high)), m);
        presetPercentiles = presetPercentiles || m == current;
    }
    percentiles->addSeparator();
    QAction* custom = percentiles->addAction(tr("Custom…"), this, [this] {
        fv::AutoLevels m = autoMethod();
        bool ok = false;
        const double low = QInputDialog::getDouble(this, tr("Auto Levels"), tr("Low percentile:"), m.lowPercent,
                                                   0.0, 99.99, 2, &ok);
        if (!ok) return;
        const double high = QInputDialog::getDouble(this, tr("Auto Levels"), tr("High percentile:"),
                                                    std::max(m.highPercent, low + 0.01), low + 0.01, 100.0, 2,
                                                    &ok);
        if (!ok) return;
        m.mode = fv::AutoLevelMode::Percentile;
        m.lowPercent = low;
        m.highPercent = high;
        chooseAutoMethod(m);
    });
    custom->setCheckable(true);
    custom->setChecked(current.mode == fv::AutoLevelMode::Percentile && !presetPercentiles);
    if (custom->isChecked()) custom->setText(tr("Custom (%1–%2 %)…").arg(number(current.lowPercent),
                                                                         number(current.highPercent)));

    fv::AutoLevels zscale = current;
    zscale.mode = fv::AutoLevelMode::ZScale;
    addChoice(autoMenu_, describe(zscale), zscale);
    fv::AutoLevels clipped = current;
    clipped.mode = fv::AutoLevelMode::SigmaClip;
    addChoice(autoMenu_, describe(clipped), clipped);

    autoMenu_->addSeparator();
    autoMenu_->addAction(tr("ZScale Contrast…"), this, [this] {
        fv::AutoLevels m = autoMethod();
        bool ok = false;
        const double c = QInputDialog::getDouble(
            this, tr("ZScale"), tr("Contrast (larger narrows the levels; ds9 uses 0.25):"), m.contrast, 0.01, 10.0,
            2, &ok);
        if (!ok) return;
        m.mode = fv::AutoLevelMode::ZScale;
        m.contrast = c;
        chooseAutoMethod(m);
    });
    autoMenu_->addAction(tr("σ-Clipped Width…"), this, [this] {
        fv::AutoLevels m = autoMethod();
        bool ok = false;
        const double k = QInputDialog::getDouble(this, tr("σ-Clipped Levels"),
                                                 tr("Levels at the median ± k·σ; k:"), m.sigma, 0.1, 100.0, 2, &ok);
        if (!ok) return;
        m.mode = fv::AutoLevelMode::SigmaClip;
        m.sigma = k;
        chooseAutoMethod(m);
    });
}

bool HistogramLUTWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == autoButton_ && event->type() == QEvent::ToolTip)
        autoButton_->setToolTip(tr("Auto levels: %1, used for every view and whenever levels are reset; the "
                                   "arrow chooses the method")
                                    .arg(describe(autoMethod())));
    if (watched != plot_->canvas()) return QWidget::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (drag_ != Drag::None) return true;   // a second button during a drag
        const double y = mouse->position().y();
        auto startViewDrag = [&](Drag kind) {
            drag_ = kind;
            const QwtScaleMap map = plot_->canvasMap(QwtAxis::YLeft);
            valuePerPixel_ = map.pDist() > 0.0 ? map.sDist() / map.pDist() : 0.0;
            pressY_ = y;
            pressValue_ = map.invTransform(y);
            const QwtInterval shown = plot_->axisInterval(QwtAxis::YLeft);
            pressLow_ = shown.minValue();
            pressHigh_ = shown.maxValue();
            zoomMoved_ = false;
        };
        if (mouse->button() == Qt::RightButton) {
            startViewDrag(Drag::Zoom);
            return true;
        }
        if (mouse->button() != Qt::LeftButton) break;
        drag_ = hitTest(y, mouse->modifiers().testFlag(Qt::ShiftModifier));
        if (drag_ == Drag::EndBoth) {
            pressStretched_ = stretchedAt(plot_->invTransform(QwtAxis::YLeft, y));
            pressBias_ = bias_;
            plot_->canvas()->setCursor(Qt::ClosedHandCursor);
        }
        dragOffset_ = plot_->invTransform(QwtAxis::YLeft, y) - levels_.low;
        if (drag_ == Drag::None && zoomed_) {
            startViewDrag(Drag::Pan);
            plot_->canvas()->setCursor(Qt::ClosedHandCursor);
        }
        return drag_ != Drag::None;
    }
    case QEvent::MouseMove: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const double y = mouse->position().y();
        if (drag_ == Drag::Zoom) {
            if (!zoomMoved_ && std::abs(y - pressY_) < kClickSlopPixels) return true;
            zoomMoved_ = true;
            const double factor = std::exp((y - pressY_) * kZoomPerPixel);   // drag up → zoom in
            setView(pressValue_ - (pressValue_ - pressLow_) * factor,
                    pressValue_ + (pressHigh_ - pressValue_) * factor);
            return true;
        }
        if (drag_ == Drag::Pan) {
            zoomMoved_ = true;
            const double shift = (y - pressY_) * valuePerPixel_;   // drag down → show higher values
            setView(pressLow_ + shift, pressHigh_ + shift);
            return true;
        }
        const double value = plot_->invTransform(QwtAxis::YLeft, y);
        if (drag_ == Drag::None) {
            const Drag hover = hitTest(mouse->position().y());
            plot_->canvas()->setCursor(hover == Drag::Low || hover == Drag::High || hover == Drag::EndLow ||
                                               hover == Drag::EndHigh
                                           ? Qt::SizeVerCursor
                                       : hover == Drag::Both || hover == Drag::EndBoth ? Qt::OpenHandCursor
                                                                                : Qt::ArrowCursor);
            break;
        }
        if (drag_ == Drag::EndLow || drag_ == Drag::EndHigh || drag_ == Drag::EndBoth) {
            dragColorEnd(value);
            return true;
        }
        const double minGap = std::max(1e-12, (dataHigh_ - dataLow_) * 1e-6);
        switch (drag_) {
        case Drag::Low: levels_.low = std::min(value, levels_.high - minGap); break;
        case Drag::High: levels_.high = std::max(value, levels_.low + minGap); break;
        case Drag::Both: {
            const double width = levels_.high - levels_.low;
            levels_.low = value - dragOffset_;
            levels_.high = levels_.low + width;
            break;
        }
        case Drag::None:
        case Drag::EndLow:
        case Drag::EndHigh:
        case Drag::EndBoth:
        case Drag::Zoom:
        case Drag::Pan: break;
        }
        updateLevelItems();
        emit levelsChanged(levels_);
        return true;
    }
    case QEvent::MouseButtonRelease: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (drag_ == Drag::Zoom || drag_ == Drag::Pan) {
            const bool zoomDrag = drag_ == Drag::Zoom;
            if ((mouse->button() == Qt::RightButton) != zoomDrag) return true;   // not the drag's button
            drag_ = Drag::None;
            plot_->canvas()->setCursor(Qt::ArrowCursor);
            if (zoomMoved_) emit viewRangeChanged();
            else if (zoomDrag) showMenu(mouse->globalPosition().toPoint());
            return true;
        }
        if (drag_ == Drag::EndLow || drag_ == Drag::EndHigh || drag_ == Drag::EndBoth) {
            drag_ = Drag::None;
            plot_->canvas()->setCursor(Qt::ArrowCursor);
            return true;
        }
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
            updateValueAxis();   // the band may have been dragged past the data range
            emit levelsDragFinished();
            return true;
        }
        break;
    }
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void HistogramLUTWidget::setBoxLevelsChecked(bool on) {
    const QSignalBlocker blocker(boxButton_);
    boxButton_->setChecked(on);
}

} // namespace fv::ui
