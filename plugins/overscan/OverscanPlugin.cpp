#include "OverscanPlugin.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Metadata.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/io/Mosaic.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <qwt_legend.h>
#include <qwt_plot.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_grid.h>
#include <qwt_symbol.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace fv::plugins::overscan {

namespace {

using fv::remote::RemoteError;

constexpr int kDataDelayMs = 150;   // coalesce bursts (streams, ROI drags)
const QString kSeries = QStringLiteral("overscan:profile");

QString roiName(const QString& region) { return region.startsWith("roi:") ? region.mid(4) : QString(); }
QString headerKeyword(const QString& region) { return region.startsWith("header:") ? region.mid(7) : QString(); }
QString pluginRegionName(const QString& region) { return region.startsWith("region:") ? region.mid(7) : QString(); }

// The CCD Regions plugin's regions that stand in for BIASSEC and DATASEC (plugins/ccdregions).
const QString kCcdOverscan = QStringLiteral("serial overscan");
const QString kCcdImageArea = QStringLiteral("image area");

/// Plugin regions that may be an overscan (not the image area).
bool overscanRegionName(const QString& name) {
    const QString n = name.toLower();
    return n.contains("overscan") || n.contains("prescan") || n.contains("bias");
}

/// The region named `name` that describes layer `layer` (or the whole frame).
const fv::Region* findRegion(const std::vector<fv::Region>& regions, const QString& name, std::size_t layer) {
    for (const fv::Region& r : regions)
        if (QString::fromStdString(r.name) == name && r.isAxisRectangle() && (r.layer < 0 || std::size_t(r.layer) == layer))
            return &r;
    return nullptr;
}

/// A key for a list of regions, to tell whether it changed.
QString regionsKey(const std::vector<fv::Region>& regions) {
    QString key;
    for (const fv::Region& r : regions)
        key += QStringLiteral("%1|%2|%3|%4|%5|%6;")
                   .arg(QString::fromStdString(r.name))
                   .arg(r.layer)
                   .arg(r.xMin)
                   .arg(r.xMax)
                   .arg(r.yMin)
                   .arg(r.yMax);
    return key;
}

/// Header sections that may be an overscan: in the layer's own pixels and
/// not the data (DATASEC, TRIMSEC).
bool overscanCandidate(const std::string& keyword) {
    return fv::io::isImageFrameSection(keyword) && keyword != "DATASEC" && keyword != "TRIMSEC";
}

/// Names that say "overscan" (for "auto" when there is no BIASSEC).
bool overscanLikeName(const QString& keyword) {
    return keyword.contains("BIAS") || keyword.contains("OVER") || keyword.contains("OSCAN") ||
           keyword.contains("PRESC");
}

QJsonArray rectJson(const fv::PixelRect& r) { return {qint64(r.x0), qint64(r.x1), qint64(r.y0), qint64(r.y1)}; }

fv::remote::LayerData vectorArray(const std::string& name, const std::vector<double>& values) {
    dip::Image image({std::max<std::size_t>(values.size(), 1)}, 1, dip::DT_DFLOAT);
    if (values.empty()) static_cast<double*>(image.Origin())[0] = 0.0;
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    return {name, image, {}, {}, {}};
}

QString methodText(const fv::OverscanOptions& o, bool perRow) {
    const QString stat = o.statistic == fv::OverscanStatistic::Median ? QObject::tr("median") : QObject::tr("mean");
    switch (o.method) {
    case fv::OverscanMethod::Constant: return QObject::tr("one %1").arg(stat);
    case fv::OverscanMethod::PerLine: return QObject::tr("%1 per %2").arg(stat, perRow ? QObject::tr("row") : QObject::tr("column"));
    case fv::OverscanMethod::Polynomial:
        return QObject::tr("degree-%1 Chebyshev fit to the %2 per %3").arg(o.order).arg(stat, perRow ? QObject::tr("row") : QObject::tr("column"));
    }
    return {};
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, QWidget* parent) : QWidget(parent), host_(host) {
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &Panel::recompute);

    region_ = new QComboBox;
    region_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    region_->setToolTip(tr("The overscan: detected from the header (BIASSEC, else another overscan section "
                           "of each layer), a header section, or an ROI drawn over it"));
    method_ = new QComboBox;
    method_->addItem(tr("One value"), int(fv::OverscanMethod::Constant));
    method_->addItem(tr("Per row/column"), int(fv::OverscanMethod::PerLine));
    method_->addItem(tr("Polynomial"), int(fv::OverscanMethod::Polynomial));
    method_->setToolTip(tr("One value for the whole image; one value per row (or column); or a smooth "
                           "Chebyshev polynomial fitted to the per-row values"));
    statistic_ = new QComboBox;
    statistic_->addItem(tr("Median"), int(fv::OverscanStatistic::Median));
    statistic_->addItem(tr("Mean"), int(fv::OverscanStatistic::Mean));
    statistic_->setToolTip(tr("How the overscan pixels (of the whole region, or of each row) are combined"));
    axis_ = new QComboBox;
    axis_->addItem(tr("Auto"), int(fv::OverscanAxis::Auto));
    axis_->addItem(tr("Per row"), int(fv::OverscanAxis::Rows));
    axis_->addItem(tr("Per column"), int(fv::OverscanAxis::Columns));
    axis_->setToolTip(tr("Which way the bias varies: per row for a serial overscan (columns beside the data), "
                         "per column for a parallel overscan (rows above or below it). Auto: per row if the "
                         "overscan is taller than wide"));
    skip_ = new QSpinBox;
    skip_->setRange(0, 100000);
    skip_->setPrefix(tr("Skip "));
    skip_->setSuffix(tr(" px"));
    skip_->setToolTip(tr("Overscan columns (per-row model) or rows (per-column model) to ignore next to the "
                         "data, where charge-transfer-inefficiency trails spill into the overscan"));
    orderLabel_ = new QLabel(tr("Degree"));
    order_ = new QSpinBox;
    order_->setRange(0, 20);
    order_->setToolTip(tr("Degree of the Chebyshev polynomial"));
    clipLabel_ = new QLabel(tr("Clip"));
    clip_ = new QDoubleSpinBox;
    clip_->setRange(0.0, 100.0);
    clip_->setDecimals(1);
    clip_->setSingleStep(0.5);
    clip_->setSuffix(tr(" σ"));
    clip_->setSpecialValueText(tr("off"));
    clip_->setToolTip(tr("Leave out rows this many robust standard deviations off the fit, and refit "
                         "(rejected rows are crossed in the plot)"));
    autoUpdate_ = new QCheckBox(tr("Auto update"));
    autoUpdate_->setToolTip(tr("Recompute when the image, ROIs or settings change"));
    update_ = new QPushButton(tr("Update"));
    show_ = new QPushButton(tr("Show Corrected"));
    show_->setToolTip(tr("Show the corrected image in the main viewer (Python: fv.frame(\"%1\"))").arg(kTarget));
    layer_ = new QComboBox;
    layer_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    layer_->setToolTip(tr("The layer whose overscan the plot shows"));

    plot_ = new QwtPlot;
    plot_->setCanvasBackground(Qt::black);
    plot_->setMinimumHeight(120);
    auto* grid = new QwtPlotGrid;
    grid->setPen(QColor(80, 80, 80), 0.0, Qt::DotLine);
    grid->attach(plot_);
    measured_ = new QwtPlotCurve(tr("overscan"));
    measured_->setStyle(QwtPlotCurve::NoCurve);
    measured_->setSymbol(new QwtSymbol(QwtSymbol::Ellipse, QColor(0, 220, 255), QColor(0, 220, 255), QSize(3, 3)));
    measured_->attach(plot_);
    rejected_ = new QwtPlotCurve(tr("rejected"));
    rejected_->setStyle(QwtPlotCurve::NoCurve);
    rejected_->setSymbol(new QwtSymbol(QwtSymbol::XCross, Qt::NoBrush, QPen(QColor(255, 80, 80)), QSize(7, 7)));
    rejected_->attach(plot_);
    model_ = new QwtPlotCurve(tr("subtracted"));
    model_->setPen(QColor(255, 191, 0), 1.5);
    model_->setRenderHint(QwtPlotItem::RenderAntialiased);
    model_->attach(plot_);
    plot_->insertLegend(new QwtLegend, QwtPlot::TopLegend);
    plot_->setAxisTitle(QwtAxis::YLeft, tr("bias"));
    navigator_ = new fv::ui::PlotNavigator(plot_);
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info_->setWordWrap(true);

    auto* row1 = new QHBoxLayout;
    row1->addWidget(new QLabel(tr("Overscan")));
    row1->addWidget(region_);
    row1->addWidget(skip_);
    row1->addWidget(axis_);
    row1->addWidget(layer_);
    row1->addStretch(1);
    row1->addWidget(autoUpdate_);
    row1->addWidget(update_);
    auto* row2 = new QHBoxLayout;
    row2->addWidget(method_);
    row2->addWidget(statistic_);
    row2->addWidget(orderLabel_);
    row2->addWidget(order_);
    row2->addWidget(clipLabel_);
    row2->addWidget(clip_);
    row2->addStretch(1);
    row2->addWidget(show_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(row1);
    layout->addLayout(row2);
    layout->addWidget(plot_, 1);
    layout->addWidget(info_);

    refreshSource();
    syncControls();

    for (QComboBox* c : {region_, method_, statistic_, axis_}) connect(c, &QComboBox::activated, this, &Panel::readControls);
    for (QSpinBox* s : {skip_, order_}) connect(s, &QSpinBox::valueChanged, this, &Panel::readControls);
    connect(clip_, &QDoubleSpinBox::valueChanged, this, &Panel::readControls);
    connect(autoUpdate_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(layer_, &QComboBox::activated, this, [this] {
        updateDisplay();
        host_.notifySeriesChanged(kSeries);
    });
    connect(update_, &QPushButton::clicked, this, [this] {
        dirty_ = true;
        recompute();
    });
    connect(show_, &QPushButton::clicked, this, &Panel::showCorrected);

    connect(&host_, &fv::ui::PluginHost::dataChanged, this, [this] {
        if (windowShowsOwnTarget()) return;
        refreshSource();
        invalidate(kDataDelayMs);
    });
    connect(&host_, &fv::ui::PluginHost::roisChanged, this, [this] {
        if (windowShowsOwnTarget()) return;
        const QString before = regionsKey(sourceRegions_);
        const QString regionBefore = resolvedRegion();
        refreshSource();
        const QString region = resolvedRegion();
        // An ROI used moved; or plugin regions (an overscan or the
        // "image area" fallback) changed, or changed what "auto" picks.
        if (!roiName(region).isEmpty() || region != regionBefore || before != regionsKey(sourceRegions_))
            invalidate(kDataDelayMs);
    });
}

bool Panel::windowShowsOwnTarget() const { return host_.displayName() == kTarget; }

void Panel::refreshSource() {
    if (windowShowsOwnTarget()) return;
    source_ = host_.frame();
    sourceTitle_ = host_.displayName();
    sourcePlane_ = host_.plane();
    sourceRois_ = host_.rois();
    sourceRegions_ = host_.pluginRegions();
    refreshRegions();
}

void Panel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (dirty_) invalidate();
}

QString Panel::resolvedRegion() const {
    if (settings_.region != "auto") return settings_.region;
    std::vector<QString> found;
    for (const fv::Layer& layer : source_.layers()) {
        if (!layer.document) continue;
        // Without those the instrument profile says are wrong in this file.
        for (const fv::Region& r : fv::io::layerSectionRegions(layer))
            if (overscanCandidate(r.name)) found.push_back(QString::fromStdString(r.name));
    }
    if (std::find(found.begin(), found.end(), QStringLiteral("BIASSEC")) != found.end()) return "header:BIASSEC";
    // The CCD layout the user gave beats guessing from other keywords.
    for (const fv::Region& r : sourceRegions_)
        if (QString::fromStdString(r.name) == kCcdOverscan) return "region:" + kCcdOverscan;
    for (const QString& k : found)
        if (overscanLikeName(k)) return "header:" + k;
    return {};
}

void Panel::refreshRegions() {
    const QSignalBlocker blocker(region_);
    region_->clear();
    const QString resolved = resolvedRegion();
    const QString detected = headerKeyword(resolved).isEmpty() ? pluginRegionName(resolved) : headerKeyword(resolved);
    region_->addItem(detected.isEmpty() ? tr("Detected (none in the header)") : tr("Detected: %1").arg(detected),
                     QStringLiteral("auto"));
    std::set<std::string> keywords, ignored;   // ignored ones can still be picked
    for (const fv::Layer& layer : source_.layers())
        if (layer.document)
            for (const fv::Region& r : fv::io::headerSectionRegions(layer.document->metadata()))
                if (overscanCandidate(r.name)) {
                    keywords.insert(r.name);
                    if (layer.ignoresSection(r.name)) ignored.insert(r.name);
                }
    for (const std::string& k : keywords)
        region_->addItem((ignored.count(k) ? tr("%1 (header; ignored by the profile)") : tr("%1 (header)")).arg(QString::fromStdString(k)), "header:" + QString::fromStdString(k));
    std::set<QString> regionNames;
    for (const fv::Region& r : sourceRegions_) {
        const QString name = QString::fromStdString(r.name);
        if (!overscanRegionName(name) || !regionNames.insert(name).second) continue;
        region_->addItem(tr("%1 (%2)").arg(name, QString::fromStdString(r.source)), "region:" + name);
    }
    for (const fv::Region& roi : sourceRois_) {
        if (!roi.isAxisRectangle()) continue;   // the overscan is a rectangle of columns or rows
        const QString name = QString::fromStdString(roi.name);
        region_->addItem(tr("ROI %1").arg(name), "roi:" + name);
    }
    int index = region_->findData(settings_.region);
    if (index < 0) {   // gone (an ROI deleted, another file): keep it visible as the choice
        region_->addItem(tr("%1 (gone)").arg(settings_.region), settings_.region);
        index = region_->count() - 1;
    }
    region_->setCurrentIndex(index);
}

void Panel::syncControls() {
    const QSignalBlocker b1(method_), b2(statistic_), b3(axis_), b4(skip_), b5(order_), b6(clip_), b7(autoUpdate_);
    refreshRegions();
    const fv::OverscanOptions& o = settings_.options;
    method_->setCurrentIndex(method_->findData(int(o.method)));
    statistic_->setCurrentIndex(statistic_->findData(int(o.statistic)));
    axis_->setCurrentIndex(axis_->findData(int(o.axis)));
    skip_->setValue(o.skip);
    order_->setValue(o.order);
    clip_->setValue(o.clipSigma);
    autoUpdate_->setChecked(settings_.autoUpdate);
    const bool poly = o.method == fv::OverscanMethod::Polynomial;
    for (QWidget* w : std::initializer_list<QWidget*>{orderLabel_, order_, clipLabel_, clip_}) w->setVisible(poly);
}

void Panel::readControls() {
    Settings s = settings_;
    s.region = region_->currentData().toString();
    s.options.method = static_cast<fv::OverscanMethod>(method_->currentData().toInt());
    s.options.statistic = static_cast<fv::OverscanStatistic>(statistic_->currentData().toInt());
    s.options.axis = static_cast<fv::OverscanAxis>(axis_->currentData().toInt());
    s.options.skip = skip_->value();
    s.options.order = order_->value();
    s.options.clipSigma = clip_->value();
    s.autoUpdate = autoUpdate_->isChecked();
    setSettings(s);
}

void Panel::setSettings(const Settings& settings) {
    const fv::OverscanOptions &a = settings.options, &b = settings_.options;
    const bool compute = settings.region != settings_.region || a.method != b.method || a.statistic != b.statistic ||
                         a.axis != b.axis || a.skip != b.skip || a.order != b.order || a.clipSigma != b.clipSigma ||
                         (settings.autoUpdate && !settings_.autoUpdate);
    settings_ = settings;
    syncControls();
    if (compute) invalidate(kDataDelayMs);
}

void Panel::invalidate(int delayMs) {
    dirty_ = true;
    if (!settings_.autoUpdate) {
        info_->setText(tr("The image or settings changed; press Update."));
        return;
    }
    // Keep the target current even when the panel is hidden, once it exists.
    if (isVisible() || targetShown_) timer_->start(delayMs);
    else host_.notifySeriesChanged(kSeries);   // computed when a consumer (Plot, FFT) asks
}

void Panel::bringUpToDate() {
    if (dirty_ && settings_.autoUpdate) recompute();
}

void Panel::recompute() {
    dirty_ = false;
    timer_->stop();
    Result r;
    r.title = sourceTitle_.isEmpty() ? tr("the image") : sourceTitle_;
    r.plane = sourcePlane_;
    try {
        if (source_.empty()) throw std::invalid_argument(tr("no image").toStdString());
        r.regionUsed = resolvedRegion();
        if (r.regionUsed.isEmpty()) {
            const auto& layers = source_.layers();
            const bool ignored = std::any_of(layers.begin(), layers.end(),
                                             [](const fv::Layer& l) { return l.ignoresSection("BIASSEC"); });
            throw std::invalid_argument((ignored ? tr("the instrument profile ignores this file's BIASSEC: set up CCD "
                                                      "Regions, or draw an ROI over the overscan and pick it here")
                                                 : tr("no overscan section (BIASSEC) in the header: set up CCD Regions, or "
                                                      "draw an ROI over the overscan and pick it here"))
                                            .toStdString());
        }
        const QString keyword = headerKeyword(r.regionUsed);
        const QString roi = roiName(r.regionUsed);
        const QString pluginRegion = pluginRegionName(r.regionUsed);
        std::optional<fv::Region> roiRegion;
        if (!roi.isEmpty()) {
            for (const fv::Region& region : sourceRois_)
                if (QString::fromStdString(region.name) == roi) roiRegion = region;
            if (!roiRegion) throw std::invalid_argument(tr("no ROI named \"%1\"").arg(roi).toStdString());
            if (!roiRegion->isAxisRectangle())
                throw std::invalid_argument(tr("ROI \"%1\" is not a rectangle: the overscan needs one").arg(roi).toStdString());
        }
        for (std::size_t i = 0; i < source_.layers().size(); ++i) {
            const fv::Layer& layer = source_.layers()[i];
            if (!layer.document) continue;
            const fv::ImageDocument& doc = *layer.document;
            LayerResult lr;
            lr.name = QString::fromStdString(layer.name.empty() ? doc.displayName() : layer.name);
            const std::size_t plane = std::min(r.plane, doc.planeCount() - 1);
            const fv::PlaneView view = fv::planeView(doc, plane);
            const fv::Metadata& header = doc.metadata();
            std::optional<fv::PixelRect> dataSection;
            const auto ds = layer.ignoresSection("DATASEC")
                                ? std::nullopt
                                : fv::io::parseHeaderSection(header.value("DATASEC").value_or(""));
            if (ds)
                dataSection = fv::regionPixels(fv::io::sectionRegion("DATASEC", *ds), view.width, view.height);
            else if (const fv::Region* d = findRegion(sourceRegions_, kCcdImageArea, i))
                dataSection = fv::regionPixels(fv::transformed(*d, layer.toFrame.inverse()), view.width, view.height);
            std::optional<fv::PixelRect> overscan;
            if (!pluginRegion.isEmpty()) {
                const fv::Region* found = findRegion(sourceRegions_, pluginRegion, i);
                QString section = found ? QString::fromStdString(found->description) : QString();
                section = section.mid(std::max<qsizetype>(section.lastIndexOf('['), 0));   // without a mosaic's layer name
                lr.region = section.isEmpty() ? pluginRegion : pluginRegion + " " + section;
                if (!found) lr.error = tr("no %1 for this layer").arg(pluginRegion);
                else {
                    overscan = fv::regionPixels(fv::transformed(*found, layer.toFrame.inverse()), view.width, view.height);
                    if (overscan->empty()) lr.error = tr("%1 is not on this layer").arg(pluginRegion);
                }
            } else if (!keyword.isEmpty()) {
                const std::string value = header.value(keyword.toStdString()).value_or("");
                lr.region = keyword + " " + QString::fromStdString(value);
                if (const auto section = fv::io::parseHeaderSection(value))
                    overscan = fv::regionPixels(fv::io::sectionRegion(keyword.toStdString(), *section), view.width, view.height);
                else lr.error = value.empty() ? tr("no %1 in the header").arg(keyword) : tr("%1 is not a section").arg(keyword);
            } else {
                lr.region = tr("ROI %1").arg(roi);
                const fv::Region local = fv::transformed(*roiRegion, layer.toFrame.inverse());
                overscan = fv::regionPixels(local, view.width, view.height);
                if (overscan->empty()) lr.error = tr("the ROI is not on this layer");
            }
            if (lr.error.isEmpty()) {
                try {
                    lr.model = fv::fitOverscan(view, *overscan, dataSection, settings_.options);
                    lr.corrected = true;
                } catch (const std::exception& e) {
                    lr.error = QString::fromStdString(e.what());
                }
            }
            fv::OverscanModel applied = lr.model;
            if (!lr.corrected) {   // passed through unchanged
                applied = {};
                applied.model.assign(view.height, 0.0);
            }
            fv::Metadata header2 = header;
            if (lr.corrected) {
                header2.append({"BIASSUB", (lr.region + ", " + methodText(settings_.options, lr.model.perRow) +
                                            (settings_.options.skip > 0 ? tr(", skip %1").arg(settings_.options.skip) : QString()))
                                               .left(68)
                                               .toStdString(),
                                "overscan subtracted by FVoyager"});
                header2.append({"BIASLVL", QString::number(lr.model.level, 'g', 10).toStdString(), "mean overscan level subtracted"});
            }
            r.output.push_back({layer.name.empty() ? "corrected" : layer.name, fv::subtractOverscan(view, applied), header2,
                                layer.toFrame, layer.crop, layer.label, layer.ignoredSections, layer.scan, layer.ccd});
            r.layers.push_back(std::move(lr));
        }
        const bool any = std::any_of(r.layers.begin(), r.layers.end(), [](const LayerResult& l) { return l.corrected; });
        if (!any) {
            r.error = r.layers.empty() ? tr("no image") : r.layers.front().error;
            r.output.clear();
        }
    } catch (const std::exception& e) {
        r.error = QString::fromStdString(e.what());
        r.output.clear();
    }
    result_ = std::move(r);
    updateDisplay();
    if (result_.error.isEmpty() && targetShown_) updateTarget();
    host_.notifySeriesChanged(kSeries);
}

const Result& Panel::result() {
    if (dirty_) recompute();
    return result_;
}

void Panel::updateDisplay() {
    const Result& r = result_;
    show_->setEnabled(r.error.isEmpty());
    // Layers in the plot: the corrected ones.
    const QString previous = layer_->currentText();
    {
        const QSignalBlocker blocker(layer_);
        layer_->clear();
        for (std::size_t i = 0; i < r.layers.size(); ++i)
            if (r.layers[i].corrected) layer_->addItem(r.layers[i].name, int(i));
        const int keep = layer_->findText(previous);
        layer_->setCurrentIndex(keep >= 0 ? keep : 0);
        layer_->setVisible(layer_->count() > 1);
    }
    if (!r.error.isEmpty() || layer_->count() == 0) {
        measured_->setSamples(QVector<QPointF>{});
        rejected_->setSamples(QVector<QPointF>{});
        model_->setSamples(QVector<QPointF>{});
        plot_->replot();
        info_->setText(tr("Overscan: %1").arg(r.error));
        return;
    }
    const LayerResult& l = r.layers[std::size_t(layer_->currentData().toInt())];
    const fv::OverscanModel& m = l.model;
    QVector<QPointF> measured, rejected, model;
    std::size_t nRejected = 0;
    for (std::size_t i = 0; i < m.lines.size(); ++i) {
        if (!std::isfinite(m.measured[i])) continue;
        const bool rej = i < m.rejected.size() && m.rejected[i];
        (rej ? rejected : measured).append({m.lines[i], m.measured[i]});
        nRejected += rej;
    }
    for (std::size_t i = 0; i < m.model.size(); ++i) model.append({double(i), m.model[i]});
    measured_->setSamples(measured);
    rejected_->setSamples(rejected);
    model_->setSamples(model);
    plot_->setAxisTitle(QwtAxis::XBottom, m.perRow ? tr("row") : tr("column"));
    if (!navigator_->zoomed()) {
        // Zoom on the overscan's lines and the measured values (the model
        // may run off beyond them when extrapolated).
        double lo = INFINITY, hi = -INFINITY;
        for (const QPointF& p : measured) {
            lo = std::min(lo, p.y());
            hi = std::max(hi, p.y());
        }
        for (std::size_t i = std::size_t(m.perRow ? m.used.y0 : m.used.x0); i <= std::size_t(m.perRow ? m.used.y1 : m.used.x1) && i < m.model.size(); ++i) {
            lo = std::min(lo, m.model[i]);
            hi = std::max(hi, m.model[i]);
        }
        if (std::isfinite(lo) && std::isfinite(hi)) {
            const double pad = hi > lo ? 0.05 * (hi - lo) : std::max(1.0, std::abs(lo) * 1e-3);
            plot_->setAxisScale(QwtAxis::YLeft, lo - pad, hi + pad);
        } else {
            plot_->setAxisAutoScale(QwtAxis::YLeft);
        }
        plot_->setAxisScale(QwtAxis::XBottom, 0, double(std::max<std::size_t>(m.model.size(), 1) - 1));
    }
    plot_->replot();

    const std::size_t corrected =
        std::size_t(std::count_if(r.layers.begin(), r.layers.end(), [](const LayerResult& x) { return x.corrected; }));
    QString text = tr("%1 of %2: %3 of %L4 px in [%5:%6, %7:%8]")
                       .arg(l.region, l.name == r.title || r.layers.size() == 1 ? r.title : l.name)
                       .arg(methodText(settings_.options, m.perRow))
                       .arg(m.pixelsUsed)
                       .arg(m.used.x0 + 1)
                       .arg(m.used.x1 + 1)
                       .arg(m.used.y0 + 1)
                       .arg(m.used.y1 + 1);
    if (settings_.options.skip > 0)
        text += tr(" (skipping %1 %2 next to the data)").arg(settings_.options.skip).arg(m.perRow ? tr("columns") : tr("rows"));
    text += tr("; mean level %1, rms %2 about the model").arg(m.level, 0, 'g', 7).arg(m.rms, 0, 'g', 4);
    if (nRejected) text += tr(", %1 %2 rejected").arg(nRejected).arg(m.perRow ? tr("rows") : tr("columns"));
    text += '.';
    if (r.layers.size() > 1) {
        text += tr(" %1 of %2 layers corrected.").arg(corrected).arg(r.layers.size());
        for (const LayerResult& x : r.layers)
            if (!x.corrected) {
                text += tr(" %1: %2.").arg(x.name, x.error);
                break;
            }
    }
    info_->setText(text);
}

void Panel::updateTarget() {
    try {
        fv::remote::ShowCommand c;
        c.target = kTarget.toStdString();
        c.layers = result_.output;
        c.layout = "explicit";
        c.display = false;   // only Show Corrected puts it on screen
        host_.showTarget(std::move(c));
        targetShown_ = true;
    } catch (const std::exception& e) {
        info_->setText(info_->text() + tr(" (viewer target: %1)").arg(QString::fromStdString(e.what())));
    }
}

void Panel::showCorrected() {
    if (dirty_) recompute();
    if (!result_.error.isEmpty()) return;
    updateTarget();
    if (targetShown_) host_.displayTarget(kTarget);
}

std::vector<double> Panel::profileLines() const {
    const int i = layer_->currentData().isValid() ? layer_->currentData().toInt() : -1;
    if (i < 0 || std::size_t(i) >= result_.layers.size()) return {};
    return result_.layers[std::size_t(i)].model.lines;
}

std::vector<double> Panel::profileValues() const {
    const int i = layer_->currentData().isValid() ? layer_->currentData().toInt() : -1;
    if (i < 0 || std::size_t(i) >= result_.layers.size()) return {};
    return result_.layers[std::size_t(i)].model.measured;
}

QString Panel::profileTitle() const {
    const int i = layer_->currentData().isValid() ? layer_->currentData().toInt() : -1;
    if (i < 0 || std::size_t(i) >= result_.layers.size()) return tr("Overscan profile");
    const LayerResult& l = result_.layers[std::size_t(i)];
    if (layer_->count() > 1) return tr("Overscan profile of %1 (%2)").arg(l.name, l.region);
    return tr("Overscan profile (%1)").arg(l.region);
}

void Panel::applyJson(const QJsonObject& p) {
    Settings s = settings_;
    const auto bad = [](const std::string& why) { throw RemoteError(RemoteError::Code::BadRequest, "overscan: " + why); };
    const auto integer = [&](const QJsonValue& v, const char* key, int lo) {
        const double d = v.toDouble(-1e300);
        if (!v.isDouble() || d != std::floor(d) || d < lo || d > 1e6) bad(std::string("'") + key + "' must be an integer >= " + std::to_string(lo));
        return int(d);
    };
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const QJsonValue v = it.value();
        if (key == "region") {
            if (!v.isString()) bad("'region' must be a string");
            const QString r = v.toString();
            if (r == "auto" || r.startsWith("header:") || r.startsWith("region:") || r.startsWith("roi:")) s.region = r;
            else {
                // A bare name: a header keyword if a layer has it, else a
                // plugin's region (e.g. "serial overscan"), else an ROI.
                bool header = false;
                for (const fv::Layer& layer : source_.layers())
                    header = header || (layer.document && layer.document->metadata().value(r.toUpper().toStdString()));
                bool plugin = false;
                for (const fv::Region& x : sourceRegions_) plugin = plugin || QString::fromStdString(x.name) == r;
                s.region = header ? "header:" + r.toUpper() : plugin ? "region:" + r : "roi:" + r;
            }
        } else if (key == "method") {
            const auto m = fv::overscanMethodFromName(v.toString().toStdString());
            if (!m) bad("'method' must be constant, line (row/column) or polynomial");
            s.options.method = *m;
        } else if (key == "statistic") {
            const auto st = fv::overscanStatisticFromName(v.toString().toStdString());
            if (!st) bad("'statistic' must be median or mean");
            s.options.statistic = *st;
        } else if (key == "axis") {
            const auto a = fv::overscanAxisFromName(v.toString().toStdString());
            if (!a) bad("'axis' must be auto, rows or columns");
            s.options.axis = *a;
        } else if (key == "skip") {
            s.options.skip = integer(v, "skip", 0);
        } else if (key == "order") {
            s.options.order = integer(v, "order", 0);
            if (s.options.order > 20) bad("'order' must be at most 20");
        } else if (key == "clip_sigma") {
            if (!v.isDouble() || v.toDouble() < 0) bad("'clip_sigma' must be a number >= 0 (0: no clipping)");
            s.options.clipSigma = v.toDouble();
        } else {
            bad("unknown setting '" + key.toStdString() + "'");
        }
    }
    if (p.contains("method") && s.options.method == fv::OverscanMethod::PerLine && p.value("method").toString() != "line") {
        // "row" / "column" also pick the axis.
        s.options.axis = p.value("method").toString() == "row" ? fv::OverscanAxis::Rows : fv::OverscanAxis::Columns;
    }
    setSettings(s);
    dirty_ = true;   // computed on demand even while hidden
}

QJsonObject Panel::resultJson() {
    const Result& r = result();
    const fv::OverscanOptions& o = settings_.options;
    QJsonObject json{{"region", settings_.region},
                     {"region_used", r.regionUsed},
                     {"method", fv::overscanMethodName(o.method)},
                     {"statistic", fv::overscanStatisticName(o.statistic)},
                     {"axis", fv::overscanAxisName(o.axis)},
                     {"skip", o.skip},
                     {"order", o.order},
                     {"clip_sigma", o.clipSigma},
                     {"title", r.title},
                     {"plane", qint64(r.plane)},
                     {"target", kTarget},
                     {"error", r.error}};
    QJsonArray layers;
    for (const LayerResult& l : r.layers) {
        QJsonObject x{{"name", l.name}, {"region", l.region}, {"corrected", l.corrected}, {"error", l.error}};
        if (l.corrected) {
            const fv::OverscanModel& m = l.model;
            x["per_row"] = m.perRow;
            x["overscan"] = rectJson(m.region);
            x["used"] = rectJson(m.used);
            x["pixels"] = qint64(m.pixelsUsed);
            x["level"] = m.level;
            x["rms"] = m.rms;
            QJsonArray c;
            for (double v : m.coefficients) c.append(v);
            x["coefficients"] = c;
            x["domain"] = QJsonArray{m.domainMin, m.domainMax};
        }
        layers.append(x);
    }
    json["layers"] = layers;
    return json;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host);
    QDockWidget* dock = host.addDock(panel_, tr("Overscan"), QStringLiteral("overscanDock"));
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Overscan"));
    action->setShortcut(QKeySequence(Qt::Key_O));
    action->setToolTip(tr("Subtract the bias measured in the overscan (O)"));
    host.addToolAction(action);

    // The overscan profile, e.g. for the FFT panel (periodic pickup noise).
    host.addSeries(kSeries, tr("Overscan profile"), tr("Overscan"), [this] {
        panel_->bringUpToDate();
        fv::Series s;
        s.title = panel_->profileTitle().toStdString();
        s.x = {tr("row or column").toStdString(), "px"};
        s.y = {tr("overscan level").toStdString(), {}};
        if (const std::vector<double> lines = panel_->profileLines(); !lines.empty())   // one after another
            s.position = fv::Series::Steps{lines.front(), 1.0};
        s.values = panel_->profileValues();
        return s;
    });

    const auto reply = [this, dock](const QJsonObject& params, bool display) {
        panel_->applyJson(params);
        fv::remote::PluginResult out;
        if (display) {   // the corrected image and the panel with the profile
            dock->show();
            dock->raise();
            panel_->showCorrected();
        }
        const QJsonObject json = panel_->resultJson();   // computes if needed
        const Result& r = panel_->result();
        out.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
        if (!r.error.isEmpty()) return out;
        for (std::size_t i = 0; i < r.layers.size(); ++i) {
            const std::string n = "/" + std::to_string(i);
            out.arrays.push_back({"corrected" + n, r.output[i].image, {}, {}, {}});
            const LayerResult& l = r.layers[i];
            if (!l.corrected) continue;
            out.arrays.push_back(vectorArray("model" + n, l.model.model));
            out.arrays.push_back(vectorArray("lines" + n, l.model.lines));
            out.arrays.push_back(vectorArray("measured" + n, l.model.measured));
            std::vector<double> rejected(l.model.rejected.begin(), l.model.rejected.end());
            out.arrays.push_back(vectorArray("rejected" + n, rejected));
        }
        return out;
    };
    // Python: viewer.overscan(**settings) -> the corrected layers and their models.
    host.addRemoteMethod("overscan", "get", [reply](const QJsonObject& params) { return reply(params, false); });
    // Python: viewer.show_overscan(**settings): the same, with the corrected image and the panel on screen.
    host.addRemoteMethod("overscan", "show", [reply](const QJsonObject& params) { return reply(params, true); });
}

} // namespace fv::plugins::overscan
