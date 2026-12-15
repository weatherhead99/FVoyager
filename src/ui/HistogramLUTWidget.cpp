#include "fv/ui/HistogramLUTWidget.h"

#include "fv/ui/GradientEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPen>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_marker.h>
#include <qwt_plot_zoneitem.h>
#include <qwt_scale_engine.h>

#include <algorithm>
#include <cmath>

namespace fv::ui {

namespace {
constexpr int kGrabPixels = 5;
const QColor kLevelColour(255, 200, 0);
} // namespace

HistogramLUTWidget::HistogramLUTWidget(QWidget* parent) : QWidget(parent) {
    plot_ = new QwtPlot(this);
    plot_->setMinimumWidth(90);
    plot_->enableAxis(QwtAxis::XBottom, false);
    plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtLogScaleEngine);
    plot_->setAxisScale(QwtAxis::XBottom, 10.0, 1.0);   // reversed: counts grow leftwards
    plot_->setAxisScale(QwtAxis::YLeft, 0.0, 1.0);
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

    plot_->canvas()->setMouseTracking(true);
    plot_->canvas()->installEventFilter(this);

    gradient_ = new GradientEditor(this);
    connect(gradient_, &GradientEditor::colorMapChanged, this, &HistogramLUTWidget::colorMapChanged);

    stretchBox_ = new QComboBox(this);
    for (fv::Stretch s : fv::allStretches()) stretchBox_->addItem(QString::fromUtf8(fv::stretchName(s).data(),
                                                                                    static_cast<int>(fv::stretchName(s).size())));
    stretchBox_->setToolTip(tr("Stretch applied between the levels"));
    connect(stretchBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0) emit stretchChanged(fv::allStretches()[static_cast<std::size_t>(index)]);
    });

    auto* stretchedBox = new QCheckBox(tr("Stretched histogram"), this);
    stretchedBox->setChecked(gradient_->stretchedHistogramVisible());
    stretchedBox->setToolTip(tr("Show the histogram of stretched pixel values beside the colour bar"));
    connect(stretchedBox, &QCheckBox::toggled, this, [this](bool visible) {
        gradient_->setStretchedHistogramVisible(visible);
        emit stretchedHistogramToggled(visible);
    });

    auto* autoButton = new QToolButton(this);
    autoButton->setText(tr("Auto"));
    autoButton->setToolTip(tr("Levels from the 0.5–99.5 percentiles"));
    connect(autoButton, &QToolButton::clicked, this,
            [this] { emit autoLevelsRequested(fv::AutoLevelMode::Percentile); });

    auto* minMaxButton = new QToolButton(this);
    minMaxButton->setText(tr("Min/Max"));
    minMaxButton->setToolTip(tr("Levels from the data minimum and maximum"));
    connect(minMaxButton, &QToolButton::clicked, this,
            [this] { emit autoLevelsRequested(fv::AutoLevelMode::MinMax); });

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(2);
    top->addWidget(plot_, 1);
    top->addWidget(gradient_);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->addWidget(autoButton);
    buttons->addWidget(minMaxButton);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(top, 1);
    layout->addWidget(stretchBox_);
    layout->addWidget(stretchedBox);
    layout->addLayout(buttons);

    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setMinimumWidth(150);
    updateLevelItems();
}

void HistogramLUTWidget::setHistogram(const fv::Histogram& histogram) {
    QVector<QPointF> samples;
    samples.reserve(static_cast<qsizetype>(histogram.counts.size()) + 2);
    double maxCount = 1.0;
    // Close the outline at both ends so the fill looks like a histogram.
    samples.append({1.0, histogram.low});
    for (std::size_t i = 0; i < histogram.counts.size(); ++i) {
        const double count = static_cast<double>(histogram.counts[i]) + 1.0;
        maxCount = std::max(maxCount, count);
        samples.append({count, histogram.binCenter(i)});
    }
    samples.append({1.0, histogram.high});
    curve_->setSamples(samples);

    dataLow_ = histogram.low;
    dataHigh_ = histogram.high > histogram.low ? histogram.high : histogram.low + 1.0;
    hasData_ = true;
    plot_->setAxisScale(QwtAxis::XBottom, std::max(10.0, maxCount * 1.3), 1.0);
    updateValueAxis();
}

void HistogramLUTWidget::clearHistogram() {
    curve_->setSamples(QVector<QPointF>{});
    hasData_ = false;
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

void HistogramLUTWidget::setStretch(fv::Stretch stretch) {
    const auto& all = fv::allStretches();
    const auto it = std::find(all.begin(), all.end(), stretch);
    const QSignalBlocker blocker(stretchBox_);
    stretchBox_->setCurrentIndex(it == all.end() ? 0 : static_cast<int>(it - all.begin()));
}

void HistogramLUTWidget::updateLevelItems() {
    zone_->setInterval(levels_.low, levels_.high);
    lowLine_->setYValue(levels_.low);
    highLine_->setYValue(levels_.high);
    plot_->replot();
}

void HistogramLUTWidget::updateValueAxis() {
    double lo = hasData_ ? std::min(dataLow_, levels_.low) : levels_.low;
    double hi = hasData_ ? std::max(dataHigh_, levels_.high) : levels_.high;
    if (!(hi > lo)) hi = lo + 1.0;
    const double pad = (hi - lo) * 0.02;
    plot_->setAxisScale(QwtAxis::YLeft, lo - pad, hi + pad);
    plot_->replot();
}

HistogramLUTWidget::Drag HistogramLUTWidget::hitTest(double canvasY) const {
    const double yLow = plot_->transform(QwtAxis::YLeft, levels_.low);
    const double yHigh = plot_->transform(QwtAxis::YLeft, levels_.high);
    if (std::abs(canvasY - yHigh) <= kGrabPixels) return Drag::High;
    if (std::abs(canvasY - yLow) <= kGrabPixels) return Drag::Low;
    if (canvasY > std::min(yLow, yHigh) && canvasY < std::max(yLow, yHigh)) return Drag::Both;
    return Drag::None;
}

bool HistogramLUTWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched != plot_->canvas()) return QWidget::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) break;
        drag_ = hitTest(mouse->position().y());
        dragOffset_ = plot_->invTransform(QwtAxis::YLeft, mouse->position().y()) - levels_.low;
        return drag_ != Drag::None;
    }
    case QEvent::MouseMove: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const double value = plot_->invTransform(QwtAxis::YLeft, mouse->position().y());
        if (drag_ == Drag::None) {
            const Drag hover = hitTest(mouse->position().y());
            plot_->canvas()->setCursor(hover == Drag::Low || hover == Drag::High ? Qt::SizeVerCursor
                                       : hover == Drag::Both                    ? Qt::OpenHandCursor
                                                                                : Qt::ArrowCursor);
            break;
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
        case Drag::None: break;
        }
        updateLevelItems();
        emit levelsChanged(levels_);
        return true;
    }
    case QEvent::MouseButtonRelease:
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
            updateValueAxis();   // the band may have been dragged past the data range
            return true;
        }
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace fv::ui
