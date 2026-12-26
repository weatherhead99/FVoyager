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
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <diplib/math.h>
#include <diplib/statistics.h>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_grid.h>
#include <qwt_scale_engine.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <stdexcept>
#include <vector>

namespace fv::plugins::fft {

namespace {

using fv::remote::RemoteError;

constexpr int kViewDelayMs = 300;   // panning emits many view changes
constexpr int kDataDelayMs = 100;   // coalesce bursts (streams, ROI drags)
constexpr long long kInWindow = 1 << 20;   // pixels averaged without a worker thread
const QString kShowSecondKey = QStringLiteral("showSecond");

QString roiName(const QString& source) { return source.startsWith("roi:") ? source.mid(4) : QString(); }

/// What a form shows: its one or two parts, as the targets are named.
QStringList components(Form form) {
    switch (form) {
    case Form::Polar: return {QStringLiteral("magnitude"), QStringLiteral("phase")};
    case Form::Cartesian: return {QStringLiteral("real"), QStringLiteral("imag")};
    case Form::Psd: return {QStringLiteral("psd")};
    case Form::Autocorrelation: return {QStringLiteral("autocorrelation")};
    }
    return {};
}

constexpr std::array kForms{Form::Polar, Form::Cartesian, Form::Psd, Form::Autocorrelation};

const char* formName(Form form) {
    switch (form) {
    case Form::Cartesian: return "cartesian";
    case Form::Psd: return "psd";
    case Form::Autocorrelation: return "autocorrelation";
    default: return "polar";
    }
}

/// The value at lag 0 (index n/2 of each axis), to divide by; 1 if it is 0
/// (a constant).
double zeroLag(const dip::Image& a) {
    const double v = a.At(a.Size(0) / 2, a.Size(1) / 2).As<double>();
    return v > 0.0 ? v : 1.0;
}

/// The parts `form` shows, each with its own contiguous buffer.
std::vector<dip::Image> parts(const Result& r, Form form, bool normalise) {
    std::vector<dip::Image> out;
    if (form == Form::Polar) {
        out.push_back(dip::Modulus(r.spectrum));
        out.push_back(dip::Phase(r.spectrum));
    } else if (form == Form::Cartesian) {
        out.push_back(dip::Real(r.spectrum));
        out.push_back(dip::Imaginary(r.spectrum));
    } else {
        out.push_back(r.estimate.values);
    }
    for (dip::Image& i : out) {
        dip::Image copy({i.Size(0), i.Size(1)}, 1, dip::DT_DFLOAT);
        copy.Copy(i);
        i = std::move(copy);
    }
    if (form == Form::Autocorrelation && normalise) out[0] /= zeroLag(out[0]);
    return out;
}

/// The range of an autocovariance without lag 0, which is far above the rest.
fv::Levels lagLevels(const dip::Image& a) {
    const auto* v = static_cast<const double*>(a.Origin());
    const std::size_t n = a.NumberOfPixels(), zero = (a.Size(1) / 2) * a.Size(0) + a.Size(0) / 2;
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (std::size_t i = 0; i < n; ++i)
        if (i != zero && std::isfinite(v[i])) {
            low = std::min(low, v[i]);
            high = std::max(high, v[i]);
        }
    return low < high ? fv::Levels{low, high} : fv::Levels{v[zero] - 1.0, v[zero] + 1.0};
}

/// FITS-style keywords locating zero frequency (or lag) and the step, so
/// the targets carry their axes (CRPIX: 1-based pixel of the zero).
fv::Metadata axesHeader(const Result& r, const QString& component) {
    fv::Metadata m;
    const dip::Image& image = r.spec ? r.estimate.values : r.spectrum;
    const auto w = image.Size(0), h = image.Size(1);
    const bool lags = r.spec && r.spec->quantity == fv::SpectralQuantity::Autocovariance;
    const std::string zero = lags ? "pixel of zero lag" : "pixel of zero frequency";
    m.append({"OBJECT", "FFT " + component.toStdString() + " of " + r.title.toStdString(), ""});
    m.append({"CTYPE1", lags ? "LAG-X" : "FREQ-X", lags ? "lag along x" : "spatial frequency along x"});
    m.append({"CTYPE2", lags ? "LAG-Y" : "FREQ-Y", lags ? "lag along y" : "spatial frequency along y"});
    m.append({"CUNIT1", lags ? "pixel" : "cycles/pixel", ""});
    m.append({"CUNIT2", lags ? "pixel" : "cycles/pixel", ""});
    m.append({"CRPIX1", std::to_string(w / 2 + 1), zero});
    m.append({"CRPIX2", std::to_string(h / 2 + 1), zero});
    m.append({"CRVAL1", "0", ""});
    m.append({"CRVAL2", "0", ""});
    m.append({"CDELT1", QString::number(lags ? 1.0 : 1.0 / double(w), 'g', 17).toStdString(), lags ? "" : "1 / width"});
    m.append({"CDELT2", QString::number(lags ? 1.0 : 1.0 / double(h), 'g', 17).toStdString(), lags ? "" : "1 / height"});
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
    form_->addItems({tr("Magnitude & phase"), tr("Real & imaginary"), tr("Power spectral density"),
                     tr("Autocorrelation")});
    form_->setToolTip(tr("The complex transform, or: the power spectral density, whose sum over frequency is the "
                         "variance; the autocorrelation, its Fourier transform, against lag"));
    window_ = new QComboBox;
    window_->addItems({tr("No window"), tr("Hann window"), tr("Hamming window")});
    subtractMean_ = new QCheckBox(tr("Subtract mean"));
    subtractMean_->setToolTip(tr("Remove the mean first, so zero frequency does not dominate"));
    logMagnitude_ = new QCheckBox(tr("Log"));
    logMagnitude_->setToolTip(tr("Logarithmic axis for the plot"));
    method_ = new QComboBox;
    method_->addItems({tr("One periodogram"), tr("Bartlett's method"), tr("Welch's method")});
    method_->setToolTip(tr("Average over segments for less noise at coarser frequencies: Bartlett's side by side "
                           "without a window, Welch's overlapping with one (with 0 % overlap: side by side)"));
    average_ = new QComboBox;
    average_->addItems({tr("Mean of segments"), tr("Median of segments")});
    average_->setToolTip(tr("The median is hardly moved by a few segments with something bright in them, such as a "
                            "cosmic ray; it is scaled to the mean's level for noise"));
    segment_ = new QSpinBox;
    segment_->setRange(2, 65536);
    segment_->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    segment_->setKeyboardTracking(false);
    segment_->setToolTip(tr("Samples along each axis of a segment (all of a shorter axis): longer segments resolve finer "
                            "frequencies, shorter ones average more"));
    segmentLabel_ = new QLabel(tr("Segment length"));
    segmentLabel_->setBuddy(segment_);
    overlap_ = new QSpinBox;
    overlap_->setRange(0, static_cast<int>(std::lround(100.0 * fv::SpectralSpec::kMaxOverlap)));
    overlap_->setSingleStep(5);
    overlap_->setSuffix(tr(" %"));
    overlap_->setKeyboardTracking(false);
    overlap_->setToolTip(tr("How much neighbouring segments share; 50 % suits a Hann window"));
    overlapLabel_ = new QLabel(tr("Overlap"));
    overlapLabel_->setBuddy(overlap_);
    normalise_ = new QCheckBox(tr("Divide by lag 0"));
    normalise_->setToolTip(tr("Show the autocorrelation, 1 at lag 0; unticked, the autocovariance in data units², the "
                              "variance at lag 0"));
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
    spectralRow_ = new QWidget;
    auto* spectral = new QHBoxLayout(spectralRow_);
    spectral->setContentsMargins(0, 0, 0, 0);
    for (QWidget* w : std::initializer_list<QWidget*>{method_, average_, segmentLabel_, segment_, overlapLabel_, overlap_,
                                                      normalise_})
        spectral->addWidget(w);
    spectral->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(spectralRow_);
    layout->addWidget(stack_, 1);
    layout->addWidget(info_);

    refreshSources();
    syncControls();

    connect(source_, &QComboBox::activated, this, &Panel::readControls);
    connect(form_, &QComboBox::activated, this, &Panel::readControls);
    for (QComboBox* c : {window_, method_, average_}) connect(c, &QComboBox::activated, this, &Panel::readControls);
    for (QSpinBox* b : {segment_, overlap_}) connect(b, &QSpinBox::valueChanged, this, &Panel::readControls);
    for (QCheckBox* c : {subtractMean_, logMagnitude_, autoUpdate_, showSecond_, normalise_})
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
            if (const QStringList names = targetNames(); static_cast<qsizetype>(i) < names.size())
                host_.displayTarget(names[static_cast<qsizetype>(i)]);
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
    // The image views navigate like the main one (status bar ▸ Right drag).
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

QStringList Panel::targetNames() const {
    QStringList names = components(settings_.form);
    for (QString& name : names) name.prepend(QStringLiteral("fft."));
    return names;
}

bool Panel::resultFits() const {
    if (!isSpectral(settings_.form)) return !result_.spec;
    return result_.spec && result_.spec->quantity == spectralSpec().quantity;
}

fv::SpectralSpec Panel::spectralSpec() const {
    fv::SpectralSpec s;
    s.quantity = settings_.form == Form::Autocorrelation ? fv::SpectralQuantity::Autocovariance : fv::SpectralQuantity::Psd;
    s.window = settings_.window;
    s.subtractMean = settings_.subtractMean;
    s.method = settings_.method;
    s.average = settings_.average;
    s.segment = static_cast<std::size_t>(settings_.segment);
    s.overlap = settings_.overlap;
    return s;
}

bool Panel::sourceIsImage() const {
    return settings_.source == "image" || settings_.source == "view" || !roiName(settings_.source).isEmpty();
}

bool Panel::windowShowsOwnTarget() const {
    const QString shown = host_.displayName();
    for (Form f : kForms)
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
    const QSignalBlocker b1(form_), b2(window_), b3(subtractMean_), b4(logMagnitude_), b5(autoUpdate_), b6(showSecond_),
        b7(method_), b8(average_), b9(segment_), b10(overlap_), b11(normalise_);
    const Form form = settings_.form;
    const bool spectral = isSpectral(form), averaged = settings_.method != fv::SpectralMethod::Periodogram;
    refreshSources();
    form_->setCurrentIndex(static_cast<int>(settings_.form));
    window_->setCurrentIndex(static_cast<int>(settings_.window));
    subtractMean_->setChecked(settings_.subtractMean);
    logMagnitude_->setChecked(settings_.logMagnitude);
    logMagnitude_->setVisible((form == Form::Polar || form == Form::Psd) && !sourceIsImage());
    const bool windowless = spectral && settings_.method == fv::SpectralMethod::Bartlett;
    window_->setEnabled(!windowless);
    window_->setToolTip(windowless ? tr("Bartlett's method has no window. For segments side by side with one, choose "
                                        "Welch's method with 0 % overlap")
                                   : tr("Taper the edges before transforming, to reduce leakage from the discontinuity "
                                        "between opposite edges"));
    spectralRow_->setVisible(spectral);
    method_->setCurrentIndex(static_cast<int>(settings_.method));
    average_->setCurrentIndex(static_cast<int>(settings_.average));
    average_->setVisible(averaged);
    segment_->setValue(settings_.segment);
    segment_->setVisible(averaged);
    segmentLabel_->setVisible(averaged);
    overlap_->setValue(static_cast<int>(std::lround(100.0 * settings_.overlap)));
    overlap_->setVisible(settings_.method == fv::SpectralMethod::Welch);
    overlapLabel_->setVisible(settings_.method == fv::SpectralMethod::Welch);
    normalise_->setChecked(settings_.normalise);
    normalise_->setVisible(form == Form::Autocorrelation);
    autoUpdate_->setChecked(settings_.autoUpdate);
    showSecond_->setVisible(!spectral);
    showSecond_->setText(form == Form::Polar ? tr("Phase") : tr("Imaginary"));
    showSecond_->setToolTip(form == Form::Polar ? tr("Show the phase plot") : tr("Show the imaginary-part plot"));
    showSecond_->setChecked(settings_.showSecond);
    imageBoxes_[1]->setVisible(settings_.showSecond && !spectral);
    plots_[1]->setVisible(settings_.showSecond && !spectral);
    QStringList titles;
    switch (form) {
    case Form::Polar: titles = {tr("Magnitude"), tr("Phase [rad]")}; break;
    case Form::Cartesian: titles = {tr("Real part"), tr("Imaginary part")}; break;
    case Form::Psd: titles = {tr("Power spectral density")}; break;
    case Form::Autocorrelation: titles = {settings_.normalise ? tr("Autocorrelation") : tr("Autocovariance")}; break;
    }
    const QStringList names = targetNames();
    for (qsizetype i = 0; i < names.size(); ++i) {
        const auto k = static_cast<std::size_t>(i);
        imageTitles_[k]->setText(QStringLiteral("<b>%1</b>").arg(titles[i]));
        showButtons_[k]->setText(tr("Show %1 in Viewer").arg(names[i]));
        plots_[k]->setAxisTitle(QwtAxis::YLeft, titles[i]);
    }
}

void Panel::readControls() {
    Settings s = settings_;
    s.source = source_->currentData().toString();
    s.form = static_cast<Form>(form_->currentIndex());
    s.window = static_cast<fv::FftWindow>(window_->currentIndex());
    s.subtractMean = subtractMean_->isChecked();
    s.method = static_cast<fv::SpectralMethod>(method_->currentIndex());
    s.average = static_cast<fv::SpectralAverage>(average_->currentIndex());
    s.segment = segment_->value();
    // The box rounds to percent; keep what Python set unless it was changed.
    if (overlap_->value() != static_cast<int>(std::lround(100.0 * s.overlap))) s.overlap = overlap_->value() / 100.0;
    s.normalise = normalise_->isChecked();
    // Welch's method is made for a window; another choice stays.
    if (s.method == fv::SpectralMethod::Welch && settings_.method != s.method && s.window == fv::FftWindow::None)
        s.window = fv::FftWindow::Hann;
    s.logMagnitude = logMagnitude_->isChecked();
    s.autoUpdate = autoUpdate_->isChecked();
    s.showSecond = showSecond_->isChecked();
    setSettings(s);
}

void Panel::setSettings(const Settings& settings, bool later) {
    const bool formChanged = settings.form != settings_.form;
    const bool spectral = isSpectral(settings.form);
    const bool compute = (formChanged && (spectral || isSpectral(settings_.form))) ||
                         (spectral && (settings.method != settings_.method || settings.average != settings_.average ||
                                       settings.segment != settings_.segment || settings.overlap != settings_.overlap)) ||
                         settings.source != settings_.source || settings.window != settings_.window ||
                         settings.subtractMean != settings_.subtractMean ||
                         (settings.autoUpdate && !settings_.autoUpdate);
    const bool display = formChanged || settings.logMagnitude != settings_.logMagnitude ||
                         settings.normalise != settings_.normalise;
    if (formChanged && targetsShown_) {   // the new form's targets replace these
        for (const QString& name : targetNames()) host_.closeTarget(name);
        targetsShown_ = false;
    }
    if (settings.showSecond != settings_.showSecond) store_.setValue(kShowSecondKey, settings.showSecond);
    settings_ = settings;
    syncControls();
    if (compute) {
        dirty_ = true;
        if (isVisible() && !later) recompute();
    } else if (display && resultFits()) {   // else it is still to come
        updateDisplay();
        if (result_.twoD && result_.error.isEmpty()) updateTargets(formChanged);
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
    if (isSpectral(settings_.form)) r.spec = spectralSpec();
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
            // Copies only (a document's pixels do not change): it can run on a worker thread.
            const auto transform = [frame = host_.frame(), plane = host_.plane(), area,
                                    options = fv::FftOptions{settings_.subtractMean, settings_.window}](Result& out) {
                try {
                    if (out.spec) {
                        out.estimate = fv::frameSpectral(frame, plane, area, *out.spec);
                        out.x0 = out.estimate.x0;
                        out.y0 = out.estimate.y0;
                        out.valid = out.estimate.valid;
                        return;
                    }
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
            // Large ones too: averages take seconds over a whole detector.
            const fv::PixelRect box = fv::rasterPixels(host_.frame(), area);
            if (!wait && (fv::frameServer(host_.frame()) || (r.spec && box.width() * box.height() > kInWindow))) {
                info_->setText(r.spec ? tr("Computing…") : tr("Fetching the pixels…"));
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
            if (r.spec) r.spectral = fv::seriesSpectral(s->y, r.spacing, *r.spec);
            else r.series = fv::fft1D(s->y, r.spacing, {settings_.subtractMean, settings_.window});
            if (r.series.frequency.empty() && r.spectral.values.empty())
                throw std::invalid_argument(tr("%1 has no valid samples").arg(s->title).toStdString());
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
    if (r.twoD) showImages();
    else showCurves();
}

namespace {

/// "; Welch's method: the median of 15 segments of 256 × 256 px overlapping by 50 %, hann window"
QString methodText(const fv::SpectralSpec& spec, std::size_t segments, const QString& size) {
    QString text;
    if (spec.method != fv::SpectralMethod::Periodogram) {
        text = Panel::tr("; %1: the %2 of %3 segments of %4")
                   .arg(spec.method == fv::SpectralMethod::Welch ? Panel::tr("Welch's method") : Panel::tr("Bartlett's method"),
                        spec.average == fv::SpectralAverage::Median ? Panel::tr("median") : Panel::tr("mean"))
                   .arg(segments)
                   .arg(size);
        if (spec.method == fv::SpectralMethod::Welch)
            text += Panel::tr(" overlapping by %1 %").arg(100.0 * spec.overlap, 0, 'g', 3);
    }
    if (spec.usedWindow() != fv::FftWindow::None)
        text += Panel::tr(", %1 window").arg(QString::fromUtf8(fv::fftWindowName(spec.usedWindow())));
    return text;
}

/// What the integral of the PSD is.
QString varianceText(const fv::SpectralSpec& spec) {
    if (spec.method != fv::SpectralMethod::Periodogram && spec.average == fv::SpectralAverage::Median)
        return Panel::tr("an estimate of the variance without outliers");
    return spec.subtractMean ? Panel::tr("the variance") : Panel::tr("the mean square");
}

} // namespace

void Panel::showImages() {
    const Result& r = result_;
    const Form form = settings_.form;
    const std::vector<dip::Image> shown = parts(r, form, settings_.normalise);
    const dip::UnsignedArray sizes = shown[0].Sizes();
    const bool sameSize = shownSizes_ == sizes;
    for (std::size_t i = 0; i < shown.size(); ++i) {
        fv::ui::ImageView* view = images_[i];
        view->setDocument(std::make_shared<fv::ImageDocument>(shown[i]), /*resetView=*/!sameSize);
        // Magnitudes and power span decades: log stretch; phase: its full range.
        if (i == 0)
            view->setStretch(form == Form::Polar || form == Form::Psd ? fv::Stretch::Log : fv::Stretch::Linear);
        if (i == 1 && form == Form::Polar) view->setLevels({-std::numbers::pi, std::numbers::pi});
        if (form == Form::Autocorrelation) view->setLevels(lagLevels(shown[i]));
    }
    shownSizes_ = sizes;
    const auto w = sizes[0], h = sizes[1];
    if (r.spec) {
        const fv::SpectralEstimate& e = r.estimate;
        const QString area = tr("%1 of %2: %3 × %4 px from (%5, %6), %7 with data")
                                 .arg(r.spec->quantity == fv::SpectralQuantity::Psd ? tr("PSD") : tr("Autocorrelation"), r.title)
                                 .arg(e.width)
                                 .arg(e.height)
                                 .arg(e.x0)
                                 .arg(e.y0)
                                 .arg(e.valid);
        const QString axes = r.spec->quantity == fv::SpectralQuantity::Psd
                                 ? tr(". Zero frequency at pixel (%1, %2); one pixel = 1/%3 by 1/%4 cycles per image pixel. "
                                      "Data units² per (cycle/pixel)²; the mean over the image, %5, is %6.")
                                       .arg(w / 2)
                                       .arg(h / 2)
                                       .arg(w)
                                       .arg(h)
                                       .arg(dip::Mean(e.values).As<double>(), 0, 'g', 5)
                                       .arg(varianceText(*r.spec))
                                 : tr(". Lag 0 at pixel (%1, %2), where the autocovariance is %3 (%4).")
                                       .arg(w / 2)
                                       .arg(h / 2)
                                       .arg(e.values.At(w / 2, h / 2).As<double>(), 0, 'g', 5)
                                       .arg(varianceText(*r.spec));
        info_->setText(area + methodText(*r.spec, e.segments, tr("%1 × %2 px").arg(w).arg(h)) + axes);
        return;
    }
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
}

void Panel::showCurves() {
    const Result& r = result_;
    const Form form = settings_.form;
    // The non-negative frequencies or lags: a real input's are symmetric.
    const std::vector<double>& axis = r.spec ? r.spectral.axis : r.series.frequency;
    const std::size_t n = axis.size();
    const double scale = form == Form::Autocorrelation && settings_.normalise && r.spectral.values[n / 2] > 0.0
                             ? 1.0 / r.spectral.values[n / 2]
                             : 1.0;
    std::array<QVector<QPointF>, 2> points;
    double largest = 0.0;
    for (std::size_t k = n / 2; k < n; ++k) {
        double a = 0.0;
        if (r.spec) {
            a = r.spectral.values[k] * scale;
            if (std::isnan(a)) continue;   // no pair of samples that far apart
        } else {
            const double re = r.series.real[k], im = r.series.imag[k];
            a = form == Form::Polar ? std::hypot(re, im) : re;
            points[1].append({axis[k], form == Form::Polar ? std::atan2(im, re) : im});
        }
        points[0].append({axis[k], a});
        largest = std::max(largest, std::abs(a));
    }
    // The smallest value worth a log axis: round-off (e.g. at zero
    // frequency after subtracting the mean) would stretch it over decades.
    // Power is the magnitude's square, so twice as many decades are real.
    const double least = largest * (form == Form::Psd ? 1e-18 : 1e-9);
    double minPositive = std::numeric_limits<double>::infinity();
    for (const QPointF& p : points[0])
        if (p.y() > least) minPositive = std::min(minPositive, p.y());
    const bool logAxis =
        (form == Form::Polar || form == Form::Psd) && settings_.logMagnitude && std::isfinite(minPositive);
    if (logAxis)   // zeros (e.g. the removed mean) sit at the bottom
        for (QPointF& p : points[0]) p.setY(std::max(p.y(), minPositive / 2.0));
    // "distance along line [px]" -> "frequency [cycles / px]", "lag [px]"
    const bool lags = form == Form::Autocorrelation;
    QString axisTitle = (lags ? tr("lag [units of %1]") : tr("frequency [cycles per unit of %1]")).arg(r.xLabel);
    if (const qsizetype open = r.xLabel.lastIndexOf('['); open >= 0 && r.xLabel.endsWith(']'))
        axisTitle = (lags ? tr("lag [%1]") : tr("frequency [cycles / %1]"))
                        .arg(r.xLabel.mid(open + 1, r.xLabel.size() - open - 2));
    for (std::size_t i = 0; i < 2; ++i) {
        curves_[i]->setSamples(points[i]);
        plots_[i]->setAxisTitle(QwtAxis::XBottom, axisTitle);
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
    if (r.spec) {
        double variance = 0.0;
        for (double v : r.spectral.values) variance += v / (double(n) * r.spacing);
        info_->setText((lags ? tr("Autocorrelation of %1: samples %2 apart%3. The autocovariance at lag 0 is %4, %5.")
                             : tr("PSD of %1: samples %2 apart%3. Two-sided, per cycle per unit; over all frequencies it "
                                  "sums to %4, %5."))
                           .arg(r.title)
                           .arg(r.spacing, 0, 'g', 6)
                           .arg(methodText(*r.spec, r.spectral.segments, tr("%1 samples").arg(n)))
                           .arg(lags ? r.spectral.values[n / 2] : variance, 0, 'g', 5)
                           .arg(varianceText(*r.spec)));
        return;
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
    const std::vector<dip::Image> images = parts(result_, settings_.form, settings_.normalise);
    const Form form = settings_.form;
    try {
        for (qsizetype i = 0; i < names.size(); ++i) {
            const dip::Image& image = images[static_cast<std::size_t>(i)];
            const bool isNew = !host_.hasTarget(names[i]);
            fv::remote::ShowCommand c;
            c.target = names[i].toStdString();
            c.layers.push_back({comps[i].toStdString(), image, axesHeader(result_, comps[i]), {}, {}});
            c.display = false;   // only the Show buttons put them on screen
            host_.showTarget(std::move(c));
            if (isNew || formChanged) {   // sensible first display; the user's later choices stay
                fv::remote::DisplayCommand d;
                d.target = names[i].toStdString();
                if ((form == Form::Polar && i == 0) || form == Form::Psd) d.stretch = fv::stretchName(fv::Stretch::Log);
                if (form == Form::Polar && i == 1) {
                    d.low = -std::numbers::pi;
                    d.high = std::numbers::pi;
                }
                if (form == Form::Autocorrelation) {
                    const fv::Levels levels = lagLevels(image);
                    d.low = levels.low;
                    d.high = levels.high;
                }
                host_.setTargetDisplay(d);
            }
        }
        targetsShown_ = true;
    } catch (const std::exception& e) {
        info_->setText(info_->text() + tr(" (viewer targets: %1)").arg(QString::fromStdString(e.what())));
    }
}

void Panel::applyJson(const QJsonObject& p, std::initializer_list<Form> forms) {
    Settings s = settings_;
    if (std::find(forms.begin(), forms.end(), s.form) == forms.end()) s.form = *forms.begin();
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
        } else if (key == "method") {
            const auto m = fv::spectralMethodFromName(v.toString().toStdString());
            if (!m) bad("'method' must be periodogram, bartlett or welch");
            s.method = *m;
            // As in the panel: Welch's method starts with a Hann window.
            if (*m == fv::SpectralMethod::Welch && settings_.method != *m && !p.contains("window") &&
                s.window == fv::FftWindow::None)
                s.window = fv::FftWindow::Hann;
        } else if (key == "average") {
            const auto a = fv::spectralAverageFromName(v.toString().toStdString());
            if (!a) bad("'average' must be mean or median");
            s.average = *a;
        } else if (key == "segment") {
            const double n = v.toDouble(0.0);
            if (n != std::floor(n) || n < segment_->minimum() || n > segment_->maximum())
                bad("'segment' must be a whole number from 2 to 65536");
            s.segment = static_cast<int>(n);
        } else if (key == "overlap") {
            const double f = v.toDouble(-1.0);
            if (!(f >= 0.0 && f <= fv::SpectralSpec::kMaxOverlap)) bad("'overlap' must be from 0 to 0.95");
            s.overlap = f;
        } else {
            bad("unknown setting '" + key.toStdString() + "'");
        }
    }
    setSettings(s, /*later=*/true);
}

QJsonObject Panel::resultJson() {
    const Result& r = result();
    QJsonObject o{{"source", r.source},
                  {"title", r.title},
                  {"kind", r.twoD ? "2d" : "1d"},
                  {"form", formName(settings_.form)},
                  {"window", fv::fftWindowName(settings_.window)},
                  {"subtract_mean", settings_.subtractMean},
                  {"error", r.error}};
    if (r.spec) {
        o["window"] = fv::fftWindowName(r.spec->usedWindow());
        o["method"] = fv::spectralMethodName(r.spec->method);
        o["average"] = fv::spectralAverageName(r.spec->average);
        o["overlap"] = r.spec->method == fv::SpectralMethod::Welch ? r.spec->overlap : 0.0;
        o["segments"] = qint64(r.twoD ? r.estimate.segments : r.spectral.segments);
        if (r.twoD && r.error.isEmpty())   // rows, columns used
            o["area"] = QJsonArray{qint64(r.estimate.height), qint64(r.estimate.width)};
    }
    if (r.twoD && r.error.isEmpty()) {
        const dip::Image& image = r.spec ? r.estimate.values : r.spectrum;
        o["shape"] = QJsonArray{qint64(image.Size(1)), qint64(image.Size(0))};   // rows, columns
        o["x0"] = qint64(r.x0);
        o["y0"] = qint64(r.y0);
        o["valid"] = qint64(r.valid);
        o["targets"] = QJsonArray::fromStringList(targetNames());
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
    action->setToolTip(tr("Fourier transform, power spectrum or autocorrelation of the image, an ROI, a cut line or the histogram (F)"));
    host.addToolAction(action);

    // Cut lines and the histogram ask for their FFT here.
    connect(&host, &fv::ui::PluginHost::seriesRequested, this, [this, dock](const QString& id) {
        panel_->showSeries(id);
        dock->show();
        dock->raise();
    });

    // Python: viewer.fft(**settings) -> the complex spectrum and its frequencies.
    host.addRemoteMethod("fft", "get", [this](const QJsonObject& params) {
        panel_->applyJson(params, {Form::Polar, Form::Cartesian});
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
    // viewer.psd(**settings), viewer.autocorrelation(**settings): the panel
    // changes to that form. The latter sends the autocovariance.
    for (const Form form : {Form::Psd, Form::Autocorrelation})
        host.addRemoteMethod("fft", QString::fromUtf8(formName(form)), [this, form](const QJsonObject& params) {
            if (params.contains("form"))
                throw RemoteError(RemoteError::Code::BadRequest, std::string("fft: ") + formName(form) + " has no 'form'");
            panel_->applyJson(params, {form});
            fv::remote::PluginResult out;
            const QJsonObject json = panel_->resultJson();   // computes if needed
            const Result& r = panel_->result();
            out.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
            if (!r.error.isEmpty()) return out;
            const bool psd = form == Form::Psd;
            if (!r.twoD) {
                out.arrays.push_back(vectorArray("values", r.spectral.values));
                out.arrays.push_back(vectorArray(psd ? "frequency" : "lag", r.spectral.axis));
                return out;
            }
            const dip::Image& v = r.estimate.values;
            out.arrays.push_back({"values", v, {}, {}, {}});
            out.arrays.push_back(vectorArray(psd ? "fx" : "lag_x", psd ? fv::fftFrequencies(v.Size(0)) : fv::spectralLags(v.Size(0))));
            out.arrays.push_back(vectorArray(psd ? "fy" : "lag_y", psd ? fv::fftFrequencies(v.Size(1)) : fv::spectralLags(v.Size(1))));
            return out;
        });
}

} // namespace fv::plugins::fft
