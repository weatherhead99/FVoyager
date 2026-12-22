#include "Fft.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Metadata.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <diplib/math.h>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_grid.h>
#include <qwt_scale_engine.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace fv::plugins::fft {

namespace {

using fv::remote::RemoteError;

constexpr int kViewDelayMs = 300;   // panning emits many view changes
constexpr int kDataDelayMs = 100;   // coalesce bursts (streams, ROI drags)
const QString kShowSecondKey = QStringLiteral("showSecond");

QString roiName(const QString& source) { return source.startsWith("roi:") ? source.mid(4) : QString(); }

/// Component names for a form: [0] magnitude / real, [1] phase / imaginary.
std::array<QString, 2> components(Form form) {
    return form == Form::Polar ? std::array<QString, 2>{QStringLiteral("magnitude"), QStringLiteral("phase")}
                               : std::array<QString, 2>{QStringLiteral("real"), QStringLiteral("imag")};
}

std::array<dip::Image, 2> split(const dip::Image& spectrum, Form form) {
    std::array<dip::Image, 2> out;
    if (form == Form::Polar) {
        dip::Modulus(spectrum, out[0]);
        dip::Phase(spectrum, out[1]);
    } else {
        out[0] = dip::Real(spectrum);
        out[1] = dip::Imaginary(spectrum);
    }
    for (dip::Image& i : out) {
        dip::Image copy({i.Size(0), i.Size(1)}, 1, dip::DT_DFLOAT);   // own, contiguous buffer
        copy.Copy(i);
        i = std::move(copy);
    }
    return out;
}

/// FITS-style keywords locating zero frequency and the frequency step, so
/// the targets carry their axes (CRPIX: 1-based pixel of zero frequency).
fv::Metadata frequencyHeader(const Result& r, const QString& component) {
    fv::Metadata m;
    const auto w = r.spectrum.Size(0), h = r.spectrum.Size(1);
    m.append({"OBJECT", "FFT " + component.toStdString() + " of " + r.title.toStdString(), ""});
    m.append({"CTYPE1", "FREQ-X", "spatial frequency along x"});
    m.append({"CTYPE2", "FREQ-Y", "spatial frequency along y"});
    m.append({"CUNIT1", "cycles/pixel", ""});
    m.append({"CUNIT2", "cycles/pixel", ""});
    m.append({"CRPIX1", std::to_string(w / 2 + 1), "pixel of zero frequency"});
    m.append({"CRPIX2", std::to_string(h / 2 + 1), "pixel of zero frequency"});
    m.append({"CRVAL1", "0", ""});
    m.append({"CRVAL2", "0", ""});
    m.append({"CDELT1", QString::number(1.0 / double(w), 'g', 17).toStdString(), "1 / width"});
    m.append({"CDELT2", QString::number(1.0 / double(h), 'g', 17).toStdString(), "1 / height"});
    m.append({"FFTSRCX0", std::to_string(r.x0), "frame x of the transformed area's first pixel"});
    m.append({"FFTSRCY0", std::to_string(r.y0), "frame y of the transformed area's first pixel"});
    return m;
}

fv::remote::LayerData vectorArray(const std::string& name, const std::vector<double>& values) {
    dip::Image image({std::max<std::size_t>(values.size(), 1)}, 1, dip::DT_DFLOAT);
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    return {name, image, {}, {}, {}};
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)) {
    task_ = new fv::ui::LatestTask(this);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] { recompute(); });

    source_ = new QComboBox;
    source_->setToolTip(tr("What to transform: the image shown, the visible area or an ROI (2-D), "
                           "or a cut line's profile or the histogram (1-D)"));
    source_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    form_ = new QComboBox;
    form_->addItems({tr("Magnitude & phase"), tr("Real & imaginary")});
    window_ = new QComboBox;
    window_->addItems({tr("No window"), tr("Hann window"), tr("Hamming window")});
    window_->setToolTip(tr("Taper the edges before transforming, to reduce leakage from the discontinuity "
                           "between opposite edges"));
    subtractMean_ = new QCheckBox(tr("Subtract mean"));
    subtractMean_->setToolTip(tr("Remove the mean first, so zero frequency does not dominate"));
    logMagnitude_ = new QCheckBox(tr("Log"));
    logMagnitude_->setToolTip(tr("Logarithmic axis for the magnitude plot"));
    autoUpdate_ = new QCheckBox(tr("Auto update"));
    autoUpdate_->setToolTip(tr("Recompute when the data, ROI, view or series change"));
    showSecond_ = new QCheckBox;
    update_ = new QPushButton(tr("Update"));
    store_.adoptGroup(QStringLiteral("fft"));   // where it saved before the SDK had settings
    settings_.showSecond = store_.value(kShowSecondKey, true).toBool();
    for (QPushButton*& b : showButtons_) {
        b = new QPushButton;
        b->setToolTip(tr("Show this part as an image in the main viewer, with its colour bar and levels tools "
                         "(Python: fv.frame(name))"));
    }
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info_->setWordWrap(true);

    // 2-D page: two image views with their own colour bars.
    auto* imagesPage = new QSplitter(Qt::Horizontal);
    for (std::size_t i = 0; i < 2; ++i) {
        auto* box = imageBoxes_[i] = new QWidget;
        auto* l = new QVBoxLayout(box);
        l->setContentsMargins(0, 0, 0, 0);
        imageTitles_[i] = new QLabel;
        images_[i] = new fv::ui::ImageView;
        images_[i]->canvas()->setRoiDrawingEnabled(false);
        images_[i]->canvas()->setPlaceholderText(tr("No spectrum yet"));
        l->addWidget(imageTitles_[i]);
        l->addWidget(images_[i], 1);
        l->addWidget(showButtons_[i], 0, Qt::AlignLeft);
        imagesPage->addWidget(box);
    }
    // 1-D page: two plots against frequency.
    auto* plotsPage = new QSplitter(Qt::Vertical);
    for (std::size_t i = 0; i < 2; ++i) {
        plots_[i] = new QwtPlot;
        plots_[i]->setCanvasBackground(Qt::black);
        plots_[i]->setMinimumHeight(100);
        auto* grid = new QwtPlotGrid;
        grid->setPen(QColor(80, 80, 80), 0.0, Qt::DotLine);
        grid->attach(plots_[i]);
        curves_[i] = new QwtPlotCurve;
        curves_[i]->setPen(i == 0 ? QColor(0, 220, 255) : QColor(255, 191, 0), 1.0);
        curves_[i]->setRenderHint(QwtPlotItem::RenderAntialiased);
        curves_[i]->attach(plots_[i]);
        navigators_[i] = new fv::ui::PlotNavigator(plots_[i]);
        plotsPage->addWidget(plots_[i]);
    }
    stack_ = new QStackedWidget;
    stack_->addWidget(imagesPage);
    stack_->addWidget(plotsPage);

    auto* controls = new QHBoxLayout;
    controls->addWidget(source_);
    controls->addWidget(form_);
    controls->addWidget(window_);
    controls->addWidget(subtractMean_);
    controls->addWidget(logMagnitude_);
    controls->addWidget(showSecond_);
    controls->addStretch(1);
    controls->addWidget(autoUpdate_);
    controls->addWidget(update_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(stack_, 1);
    layout->addWidget(info_);

    refreshSources();
    syncControls();

    connect(source_, &QComboBox::activated, this, &Panel::readControls);
    connect(form_, &QComboBox::activated, this, &Panel::readControls);
    connect(window_, &QComboBox::activated, this, &Panel::readControls);
    for (QCheckBox* c : {subtractMean_, logMagnitude_, autoUpdate_, showSecond_})
        connect(c, &QCheckBox::toggled, this, &Panel::readControls);
    connect(update_, &QPushButton::clicked, this, [this] {
        dirty_ = true;
        recompute();
    });
    for (std::size_t i = 0; i < 2; ++i)
        connect(showButtons_[i], &QPushButton::clicked, this, [this, i] {
            if (dirty_ || task_->busy()) recompute(true);
            if (!result_.twoD || !result_.error.isEmpty()) return;
            if (!targetsShown_) updateTargets(true);
            host_.displayTarget(targetNames()[i]);
        });

    const auto onImageData = [this](int delay) {
        if (sourceIsImage() && !windowShowsOwnTarget()) invalidate(delay);
    };
    connect(&host_, &fv::ui::PluginHost::dataChanged, this, [onImageData] { onImageData(kDataDelayMs); });
    connect(&host_, &fv::ui::PluginHost::viewChanged, this, [this, onImageData] {
        if (settings_.source == "view") onImageData(kViewDelayMs);
    });
    connect(&host_, &fv::ui::PluginHost::roisChanged, this, [this, onImageData] {
        refreshSources();
        if (!roiName(settings_.source).isEmpty()) onImageData(kDataDelayMs);
    });
    connect(&host_, &fv::ui::PluginHost::seriesListChanged, this, &Panel::refreshSources);
    // The image views navigate like the main one (status bar ▸ Navigation).
    if (fv::ui::CanvasView* main = host_.canvas()) {
        for (fv::ui::ImageView* v : images_) v->canvas()->setNavigationMode(main->navigationMode());
        connect(main, &fv::ui::CanvasView::navigationModeChanged, this, [this](fv::ui::NavigationMode mode) {
            for (fv::ui::ImageView* v : images_) v->canvas()->setNavigationMode(mode);
        });
    }
    connect(&host_, &fv::ui::PluginHost::seriesChanged, this, [this](const QString& id) {
        if (id == settings_.source) invalidate(kDataDelayMs);
    });
}

std::array<QString, 2> Panel::targetNames() const {
    const auto c = components(settings_.form);
    return {QStringLiteral("fft.") + c[0], QStringLiteral("fft.") + c[1]};
}

bool Panel::sourceIsImage() const {
    return settings_.source == "image" || settings_.source == "view" || !roiName(settings_.source).isEmpty();
}

bool Panel::windowShowsOwnTarget() const {
    const QString shown = host_.displayName();
    for (Form f : {Form::Polar, Form::Cartesian})
        for (const QString& c : components(f))
            if (shown == QStringLiteral("fft.") + c) return true;
    return false;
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
    const auto series = host_.seriesList();
    if (!series.empty()) source_->insertSeparator(source_->count());
    for (const auto& [id, title] : series) source_->addItem(title, id);
    int index = source_->findData(settings_.source);
    if (index < 0) {   // gone (an ROI or line deleted): keep it visible as the choice
        source_->addItem(tr("%1 (gone)").arg(settings_.source), settings_.source);
        index = source_->count() - 1;
    }
    source_->setCurrentIndex(index);
}

void Panel::syncControls() {
    const QSignalBlocker b1(form_), b2(window_), b3(subtractMean_), b4(logMagnitude_), b5(autoUpdate_), b6(showSecond_);
    refreshSources();
    form_->setCurrentIndex(static_cast<int>(settings_.form));
    window_->setCurrentIndex(static_cast<int>(settings_.window));
    subtractMean_->setChecked(settings_.subtractMean);
    logMagnitude_->setChecked(settings_.logMagnitude);
    logMagnitude_->setVisible(settings_.form == Form::Polar && !sourceIsImage());
    autoUpdate_->setChecked(settings_.autoUpdate);
    showSecond_->setText(settings_.form == Form::Polar ? tr("Phase") : tr("Imaginary"));
    showSecond_->setToolTip(settings_.form == Form::Polar ? tr("Show the phase plot")
                                                          : tr("Show the imaginary-part plot"));
    showSecond_->setChecked(settings_.showSecond);
    imageBoxes_[1]->setVisible(settings_.showSecond);
    plots_[1]->setVisible(settings_.showSecond);
    const auto c = components(settings_.form);
    const QStringList titles = settings_.form == Form::Polar ? QStringList{tr("Magnitude"), tr("Phase [rad]")}
                                                             : QStringList{tr("Real part"), tr("Imaginary part")};
    for (std::size_t i = 0; i < 2; ++i) {
        imageTitles_[i]->setText(QStringLiteral("<b>%1</b>").arg(titles[static_cast<int>(i)]));
        showButtons_[i]->setText(tr("Show %1 in Viewer").arg(QStringLiteral("fft.") + c[i]));
        plots_[i]->setAxisTitle(QwtAxis::YLeft, titles[static_cast<int>(i)]);
    }
}

void Panel::readControls() {
    Settings s = settings_;
    s.source = source_->currentData().toString();
    s.form = static_cast<Form>(form_->currentIndex());
    s.window = static_cast<fv::FftWindow>(window_->currentIndex());
    s.subtractMean = subtractMean_->isChecked();
    s.logMagnitude = logMagnitude_->isChecked();
    s.autoUpdate = autoUpdate_->isChecked();
    s.showSecond = showSecond_->isChecked();
    setSettings(s);
}

void Panel::setSettings(const Settings& settings) {
    const bool formChanged = settings.form != settings_.form;
    const bool compute = settings.source != settings_.source || settings.window != settings_.window ||
                         settings.subtractMean != settings_.subtractMean ||
                         (settings.autoUpdate && !settings_.autoUpdate);
    const bool display = formChanged || settings.logMagnitude != settings_.logMagnitude;
    if (formChanged && targetsShown_)   // the other pair of targets replaces these
        for (const QString& name : targetNames()) host_.closeTarget(name);
    if (settings.showSecond != settings_.showSecond) store_.setValue(kShowSecondKey, settings.showSecond);
    settings_ = settings;
    syncControls();
    if (compute) {
        dirty_ = true;
        if (isVisible()) recompute();
    } else if (display) {
        if (formChanged) targetsShown_ = false;
        updateDisplay();
        if (formChanged && result_.twoD && result_.error.isEmpty()) updateTargets(true);
    }
}

void Panel::showSeries(const QString& id) {
    Settings s = settings_;
    s.source = id;
    setSettings(s);
}

void Panel::invalidate(int delayMs) {
    dirty_ = true;
    if (!settings_.autoUpdate) {
        info_->setText(tr("The data changed; press Update."));
        return;
    }
    // Keep the targets current even when the panel is hidden, if they are on screen.
    if (isVisible() || targetsShown_) timer_->start(delayMs);
}

void Panel::recompute(bool wait) {
    dirty_ = false;
    timer_->stop();
    Result r;
    r.source = settings_.source;
    try {
        if (sourceIsImage()) {
            r.twoD = true;
            std::optional<fv::Region> area;
            if (settings_.source == "view") {
                const QRectF v = host_.viewRect();
                area = fv::Region{};
                area->xMin = v.left();
                area->xMax = v.right();
                area->yMin = v.top();
                area->yMax = v.bottom();
                r.title = tr("the visible area of %1").arg(host_.displayName());
            } else if (const QString roi = roiName(settings_.source); !roi.isEmpty()) {
                for (const fv::Region& region : host_.rois())
                    if (QString::fromStdString(region.name) == roi) area = region;
                if (!area) throw std::invalid_argument(tr("no ROI named \"%1\"").arg(roi).toStdString());
                r.title = tr("ROI %1 of %2").arg(roi, host_.displayName());
            } else {
                r.title = host_.displayName();
            }
            if (r.title.isEmpty() || r.title.endsWith(QStringLiteral(" of "))) r.title += tr("the image");
            if (windowShowsOwnTarget()) {   // keep what we have: the "image" is our own output
                task_->cancel();
                result_.error.clear();
                return;
            }
            if (host_.frame().empty()) throw std::invalid_argument(tr("no image").toStdString());
            // Copies only: on a worker thread for a server's target.
            const auto transform = [frame = host_.frame(), plane = host_.plane(), area,
                                    options = fv::FftOptions{settings_.subtractMean, settings_.window}](Result& out) {
                try {
                    const fv::FrameRaster raster = fv::frameRaster(frame, plane, area);
                    if (raster.image.IsForged() == false || raster.valid == 0)
                        throw std::invalid_argument(tr("no pixels with data there").toStdString());
                    out.x0 = raster.x0;
                    out.y0 = raster.y0;
                    out.valid = raster.valid;
                    out.spectrum = fv::fft2D(raster.image, options);
                } catch (const std::exception& e) {
                    out.error = QString::fromStdString(e.what());
                }
            };
            if (!wait && fv::frameServer(host_.frame())) {
                info_->setText(tr("Fetching the pixels from the server…"));
                task_->run([this, r, transform]() mutable -> std::function<void()> {
                    transform(r);
                    return [this, r = std::move(r)]() mutable { apply(std::move(r)); };
                });
                return;
            }
            transform(r);
        } else {
            const std::optional<fv::ui::DataSeries> s = host_.series(settings_.source);
            if (!s) throw std::invalid_argument(tr("%1 is not available").arg(settings_.source).toStdString());
            r.title = s->title;
            r.xLabel = s->xLabel;
            if (s->y.size() < 2) throw std::invalid_argument(tr("%1 has too few samples").arg(s->title).toStdString());
            r.spacing = s->x.size() >= 2 ? (s->x.back() - s->x.front()) / double(s->x.size() - 1) : 1.0;
            if (!(r.spacing > 0.0)) r.spacing = 1.0;
            r.series = fv::fft1D(s->y, r.spacing, {settings_.subtractMean, settings_.window});
            if (r.series.frequency.empty()) throw std::invalid_argument(tr("%1 has no valid samples").arg(s->title).toStdString());
        }
    } catch (const std::exception& e) {
        r.error = QString::fromStdString(e.what());
    }
    task_->cancel();
    apply(std::move(r));
}

void Panel::apply(Result r) {
    const bool kindChanged = r.twoD != result_.twoD;
    result_ = std::move(r);
    if (kindChanged) targetsShown_ = false;
    updateDisplay();
    if (result_.twoD && result_.error.isEmpty()) updateTargets(false);
}

const Result& Panel::result() {
    if (dirty_ || task_->busy()) recompute(true);   // callers (remote API) need it now
    return result_;
}

void Panel::updateDisplay() {
    const Result& r = result_;
    stack_->setCurrentIndex(r.twoD || sourceIsImage() ? 0 : 1);
    for (QPushButton* b : showButtons_) b->setEnabled(r.twoD && r.error.isEmpty());
    if (!r.error.isEmpty()) {
        // No spectrum: an earlier one left on screen would look current.
        for (fv::ui::ImageView* view : images_) {
            view->canvas()->setPlaceholderText(tr("No spectrum — %1").arg(r.error));
            view->setFrame(fv::Frame{});
        }
        shownSizes_ = {};   // the next one is fitted
        for (std::size_t i = 0; i < 2; ++i) {
            curves_[i]->setSamples(QVector<QPointF>{});
            plots_[i]->replot();
        }
        info_->setText(tr("FFT: %1").arg(r.error));
        return;
    }
    if (r.twoD) {
        const auto parts = split(r.spectrum, settings_.form);
        const bool sameSize = shownSizes_ == r.spectrum.Sizes();
        for (std::size_t i = 0; i < 2; ++i) {
            fv::ui::ImageView* view = images_[i];
            view->setDocument(std::make_shared<fv::ImageDocument>(parts[i]), /*resetView=*/!sameSize);
            // Magnitudes span decades: log stretch; phase: its full range.
            if (i == 0) view->setStretch(settings_.form == Form::Polar ? fv::Stretch::Log : fv::Stretch::Linear);
            if (i == 1 && settings_.form == Form::Polar) view->setLevels({-std::numbers::pi, std::numbers::pi});
        }
        shownSizes_ = r.spectrum.Sizes();
        const auto w = r.spectrum.Size(0), h = r.spectrum.Size(1);
        info_->setText(tr("FFT of %1: %2 × %3 px from (%4, %5), %6 with data%7%8. Zero frequency at pixel "
                          "(%9, %10); one pixel = 1/%2 by 1/%3 cycles per image pixel.")
                           .arg(r.title)
                           .arg(w)
                           .arg(h)
                           .arg(r.x0)
                           .arg(r.y0)
                           .arg(r.valid)
                           .arg(r.valid < w * h ? tr(" (gaps filled with the mean)") : QString())
                           .arg(settings_.window != fv::FftWindow::None
                                    ? tr(", %1 window").arg(QString::fromUtf8(fv::fftWindowName(settings_.window)))
                                    : QString())
                           .arg(w / 2)
                           .arg(h / 2));
        return;
    }
    // 1-D: the non-negative frequencies (a real input's spectrum is symmetric).
    const fv::Spectrum1D& s = r.series;
    const std::size_t n = s.frequency.size();
    std::array<QVector<QPointF>, 2> points;
    double maxMagnitude = 0.0;
    for (std::size_t k = n / 2; k < n; ++k) {
        const double re = s.real[k], im = s.imag[k];
        const double a = settings_.form == Form::Polar ? std::hypot(re, im) : re;
        const double b = settings_.form == Form::Polar ? std::atan2(im, re) : im;
        points[0].append({s.frequency[k], a});
        points[1].append({s.frequency[k], b});
        maxMagnitude = std::max(maxMagnitude, std::abs(a));
    }
    // The smallest magnitude worth a log axis: round-off (e.g. at zero
    // frequency after subtracting the mean) would stretch it over decades.
    double minPositive = std::numeric_limits<double>::infinity();
    for (const QPointF& p : points[0])
        if (p.y() > maxMagnitude * 1e-9) minPositive = std::min(minPositive, p.y());
    const bool logAxis = settings_.form == Form::Polar && settings_.logMagnitude && std::isfinite(minPositive);
    if (logAxis)   // zeros (e.g. the removed mean) sit at the bottom
        for (QPointF& p : points[0]) p.setY(std::max(p.y(), minPositive / 2.0));
    // "distance along line [px]" -> "frequency [cycles / px]"
    QString frequencyTitle = tr("frequency [cycles per unit of %1]").arg(r.xLabel);
    if (const qsizetype open = r.xLabel.lastIndexOf('['); open >= 0 && r.xLabel.endsWith(']'))
        frequencyTitle = tr("frequency [cycles / %1]").arg(r.xLabel.mid(open + 1, r.xLabel.size() - open - 2));
    for (std::size_t i = 0; i < 2; ++i) {
        curves_[i]->setSamples(points[i]);
        plots_[i]->setAxisTitle(QwtAxis::XBottom, frequencyTitle);
    }
    plots_[0]->setAxisScaleEngine(QwtAxis::YLeft, logAxis ? static_cast<QwtScaleEngine*>(new QwtLogScaleEngine)
                                                          : new QwtLinearScaleEngine);
    for (std::size_t i = 0; i < 2; ++i) {
        if (!navigators_[i]->zoomed()) {
            plots_[i]->setAxisAutoScale(QwtAxis::XBottom);
            plots_[i]->setAxisAutoScale(QwtAxis::YLeft);
        }
        plots_[i]->replot();
    }
    info_->setText(tr("FFT of %1: %2 samples %3 apart; frequency step %4.%5")
                       .arg(r.title)
                       .arg(n)
                       .arg(r.spacing, 0, 'g', 6)
                       .arg(1.0 / (double(n) * r.spacing), 0, 'g', 6)
                       .arg(settings_.window != fv::FftWindow::None
                                ? tr(" %1 window.").arg(QString::fromUtf8(fv::fftWindowName(settings_.window)))
                                : QString()));
}

void Panel::updateTargets(bool formChanged) {
    const auto names = targetNames();
    const auto comps = components(settings_.form);
    const auto parts = split(result_.spectrum, settings_.form);
    try {
        for (std::size_t i = 0; i < 2; ++i) {
            const bool isNew = !host_.hasTarget(names[i]);
            fv::remote::ShowCommand c;
            c.target = names[i].toStdString();
            c.layers.push_back({comps[i].toStdString(), parts[i], frequencyHeader(result_, comps[i]), {}, {}});
            c.display = false;   // only the Show buttons put them on screen
            host_.showTarget(std::move(c));
            if (isNew || formChanged) {   // sensible first display; the user's later choices stay
                fv::remote::DisplayCommand d;
                d.target = names[i].toStdString();
                if (settings_.form == Form::Polar && i == 0) d.stretch = fv::stretchName(fv::Stretch::Log);
                if (settings_.form == Form::Polar && i == 1) {
                    d.low = -std::numbers::pi;
                    d.high = std::numbers::pi;
                }
                host_.setTargetDisplay(d);
            }
        }
        targetsShown_ = true;
    } catch (const std::exception& e) {
        info_->setText(info_->text() + tr(" (viewer targets: %1)").arg(QString::fromStdString(e.what())));
    }
}

void Panel::applyJson(const QJsonObject& p) {
    Settings s = settings_;
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const QJsonValue v = it.value();
        const auto bad = [&](const std::string& why) {
            throw RemoteError(RemoteError::Code::BadRequest, "fft: " + why);
        };
        if (key == "source") {
            if (!v.isString()) bad("'source' must be a string");
            const QString src = v.toString();
            bool series = false;
            for (const auto& [id, title] : host_.seriesList()) series = series || id == src;
            if (src == "image" || src == "view" || src.startsWith("roi:") || series) s.source = src;
            else if (src.startsWith("cutline:") || src == "histogram") bad("'" + src.toStdString() + "' is not available");
            else s.source = "roi:" + src;   // a bare ROI name
        } else if (key == "form") {
            const QString f = v.toString();
            if (f == "polar") s.form = Form::Polar;
            else if (f == "cartesian") s.form = Form::Cartesian;
            else bad("'form' must be polar or cartesian");
        } else if (key == "window") {
            const auto w = fv::fftWindowFromName(v.toString().toStdString());
            if (!w) bad("'window' must be none, hann or hamming");
            s.window = *w;
        } else if (key == "subtract_mean") {
            if (!v.isBool()) bad("'subtract_mean' must be true or false");
            s.subtractMean = v.toBool();
        } else {
            bad("unknown setting '" + key.toStdString() + "'");
        }
    }
    const bool changed = s.source != settings_.source || s.window != settings_.window ||
                         s.subtractMean != settings_.subtractMean;
    setSettings(s);
    if (changed) dirty_ = true;   // computed on demand even while hidden
}

QJsonObject Panel::resultJson() {
    const Result& r = result();
    QJsonObject o{{"source", r.source},
                  {"title", r.title},
                  {"kind", r.twoD ? "2d" : "1d"},
                  {"form", settings_.form == Form::Polar ? "polar" : "cartesian"},
                  {"window", fv::fftWindowName(settings_.window)},
                  {"subtract_mean", settings_.subtractMean},
                  {"error", r.error}};
    if (r.twoD && r.error.isEmpty()) {
        o["shape"] = QJsonArray{qint64(r.spectrum.Size(1)), qint64(r.spectrum.Size(0))};   // rows, columns
        o["x0"] = qint64(r.x0);
        o["y0"] = qint64(r.y0);
        o["valid"] = qint64(r.valid);
        const auto names = targetNames();
        o["targets"] = QJsonArray{names[0], names[1]};
    } else if (!r.twoD) {
        o["spacing"] = r.spacing;
        o["x_label"] = r.xLabel;
    }
    return o;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this));
    QDockWidget* dock = host.addDock(panel_, tr("FFT"), QStringLiteral("fftDock"));
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&FFT"));
    action->setShortcut(QKeySequence(Qt::Key_F));
    action->setToolTip(tr("Fourier transform of the image, an ROI, a cut line or the histogram (F)"));
    host.addToolAction(action);

    // Cut lines and the histogram ask for their FFT here.
    connect(&host, &fv::ui::PluginHost::seriesRequested, this, [this, dock](const QString& id) {
        panel_->showSeries(id);
        dock->show();
        dock->raise();
    });

    // Python: viewer.fft(**settings) -> the complex spectrum and its frequencies.
    host.addRemoteMethod("fft", "get", [this](const QJsonObject& params) {
        panel_->applyJson(params);
        fv::remote::PluginResult out;
        const QJsonObject json = panel_->resultJson();   // computes if needed
        const Result& r = panel_->result();
        out.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
        if (!r.error.isEmpty()) return out;
        if (r.twoD) {
            out.arrays.push_back({"real", dip::Image(dip::Real(r.spectrum)).Copy(), {}, {}, {}});
            out.arrays.push_back({"imag", dip::Image(dip::Imaginary(r.spectrum)).Copy(), {}, {}, {}});
            out.arrays.push_back(vectorArray("fx", fv::fftFrequencies(r.spectrum.Size(0))));
            out.arrays.push_back(vectorArray("fy", fv::fftFrequencies(r.spectrum.Size(1))));
        } else {
            out.arrays.push_back(vectorArray("real", r.series.real));
            out.arrays.push_back(vectorArray("imag", r.series.imag));
            out.arrays.push_back(vectorArray("frequency", r.series.frequency));
        }
        return out;
    });
}

} // namespace fv::plugins::fft
