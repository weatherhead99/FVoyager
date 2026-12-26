#pragma once
// FFT plugin: the Fourier transform of the image, the visible area or an
// ROI (2-D), or of a data series other plugins offer (cut-line profiles,
// the histogram; 1-D). Shown as magnitude and phase (default), real and
// imaginary parts, the power spectral density or the autocorrelation, in the
// panel and, for 2-D, as targets in the main viewer ("fft.magnitude" and
// "fft.phase", "fft.real" and "fft.imag", "fft.psd", "fft.autocorrelation").

#include "fv/core/Fourier.h"
#include "fv/core/Series.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <array>
#include <initializer_list>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QwtPlot;
class QwtPlotCurve;

namespace fv::ui {
class ImageView;
class PlotNavigator;
class PluginHost;
}

namespace fv::plugins::fft {

enum class Form { Polar, Cartesian, Psd, Autocorrelation };

/// The form shows fv::frameSpectral / seriesSpectral, not the complex transform.
inline bool isSpectral(Form form) { return form == Form::Psd || form == Form::Autocorrelation; }

struct Settings {
    QString source = QStringLiteral("image");   ///< "image", "view", "roi:<name>" or a series id
    Form form = Form::Polar;
    fv::FftWindow window = fv::FftWindow::None;
    bool subtractMean = true;
    // PSD and autocorrelation
    fv::SpectralMethod method = fv::SpectralMethod::Periodogram;
    fv::SpectralAverage average = fv::SpectralAverage::Mean;
    int segment = 256;
    double overlap = 0.5;
    bool normalise = true;      ///< show the autocovariance over its value at lag 0
    bool logMagnitude = true;   ///< log axis for the 1-D magnitude and PSD plots
    bool autoUpdate = true;
    bool showSecond = true;     ///< show the phase / imaginary part in the panel (saved in the plugin's settings)
};

struct Result {
    QString source;
    QString title;      ///< e.g. "ROI roi1", "Cut line cut1"
    QString error;
    bool twoD = false;
    std::optional<fv::SpectralSpec> spec;   ///< of a PSD or autocovariance; unset: a complex transform
    // 2-D
    dip::Image spectrum;   ///< DCOMPLEX, zero frequency at (w/2, h/2)
    fv::SpectralEstimate estimate;   ///< with `spec`, instead of `spectrum`
    long long x0 = 0;      ///< frame pixel of the input's (0, 0)
    long long y0 = 0;
    std::size_t valid = 0;
    // 1-D
    fv::Spectrum1D series;
    fv::SpectralSeries spectral;
    fv::Quantity x;   ///< what the samples are spaced along
    double spacing = 1.0;
};

class Panel : public QWidget {
    Q_OBJECT

public:
    /// `settings`: the plugin's (PluginHost::settings).
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, QWidget* parent = nullptr);

    /// Applies settings given as JSON (remote API); throws RemoteError. The
    /// panel keeps its form if it is one of `forms`, else changes to the first.
    void applyJson(const QJsonObject& params, std::initializer_list<Form> forms);
    /// The transform for the current settings, recomputed if out of date.
    const Result& result();
    QJsonObject resultJson();
    /// Shows the series `id` (another plugin's FFT request).
    void showSeries(const QString& id);
    /// Names of the targets for the current form.
    QStringList targetNames() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    /// `later`: the caller asks for result() next, so no run is started here.
    void setSettings(const Settings& settings, bool later = false);
    void readControls();
    void syncControls();
    void refreshSources();
    bool sourceIsImage() const;
    /// The window shows one of this plugin's targets (an image source would
    /// then be the FFT itself).
    bool windowShowsOwnTarget() const;
    void invalidate(int delayMs = 0);
    /// For a server's target the raster is fetched and transformed in the
    /// background (shown when done) unless `wait`.
    void recompute(bool wait = false);
    void apply(Result result);
    void updateDisplay();
    void showImages();
    void showCurves();
    /// The result is what the settings' form shows (not one still to come).
    bool resultFits() const;
    fv::SpectralSpec spectralSpec() const;
    void updateTargets(bool formChanged);

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;   // preferences, QSettings plugins/<id>/
    Settings settings_;
    Result result_;
    bool dirty_ = true;
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: off the GUI thread
    bool targetsShown_ = false;   // targets exist for the current result's form
    QTimer* timer_ = nullptr;

    QComboBox* source_ = nullptr;
    QComboBox* form_ = nullptr;
    QComboBox* window_ = nullptr;
    QCheckBox* subtractMean_ = nullptr;
    QWidget* spectralRow_ = nullptr;   ///< the PSD's and autocorrelation's controls
    QComboBox* method_ = nullptr;
    QComboBox* average_ = nullptr;
    QLabel* segmentLabel_ = nullptr;
    QSpinBox* segment_ = nullptr;
    QLabel* overlapLabel_ = nullptr;
    QSpinBox* overlap_ = nullptr;      ///< percent
    QCheckBox* normalise_ = nullptr;
    QCheckBox* logMagnitude_ = nullptr;
    QCheckBox* autoUpdate_ = nullptr;
    QCheckBox* showSecond_ = nullptr;
    QPushButton* update_ = nullptr;
    std::array<QPushButton*, 2> showButtons_{};
    QStackedWidget* stack_ = nullptr;
    std::array<QWidget*, 2> imageBoxes_{};
    std::array<QLabel*, 2> imageTitles_{};
    std::array<fv::ui::ImageView*, 2> images_{};
    std::array<QwtPlot*, 2> plots_{};
    std::array<QwtPlotCurve*, 2> curves_{};
    std::array<fv::ui::PlotNavigator*, 2> navigators_{};
    QLabel* info_ = nullptr;
    dip::UnsignedArray shownSizes_;   // of the 2-D images shown, to keep their view
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "fft.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::fft
