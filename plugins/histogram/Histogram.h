#pragma once
// Histogram plugin: a detailed value histogram of the whole image, the
// visible area or an ROI, with bin, range, log and cumulative control,
// CSV export, model fits (FitDialog), and the plotted data available to
// Python (viewer.histogram()).

#include "FitRange.h"

#include "fv/core/Analysis.h"
#include "fv/core/Fit.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <map>
#include <optional>
#include <string>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTimer;
class QwtPlot;
class QwtPlotCurve;
class QwtPlotMarker;

namespace fv::ui {
class PlotNavigator;
class PluginHost;
}

namespace fv::plugins::histogram {

class FitDialog;

enum class RangeMode { Data, Levels, Manual };

struct Settings {
    QString source = QStringLiteral("image");   ///< "image", "view" or "roi:<name>"
    fv::BinRule binRule = fv::BinRule::FreedmanDiaconis;
    int bins = 64;                               ///< for BinRule::Count
    double binWidth = 1.0;                       ///< for BinRule::Width
    double entropyM = fv::kDefaultEntropyM;      ///< for BinRule::Entropy (fv::BinChoice::entropyM)
    RangeMode range = RangeMode::Data;
    double low = 0.0;                            ///< for RangeMode::Manual
    double high = 1.0;
    bool log = true;                             ///< logarithmic count axis
    bool cumulative = false;
};

/// What is plotted.
struct Result {
    QString source;
    QString target;
    std::size_t plane = 0;
    double low = 0.0;
    double high = 0.0;
    fv::ValueHistogram histogram;
    bool widened = false;   ///< integer/width bins merged to stay within kMaxHistogramBins
    QString error;   ///< why it is empty, e.g. "no ROI named ..."
};

/// How the histogram is fitted (the Fit dialog): kept in the plugin's
/// settings (model, statistic, options) and with each file (all of it).
struct FitSettings {
    std::string model = "gauss";
    fv::FitStatistic statistic = fv::FitStatistic::Poisson;
    bool integrate = false;   ///< integrate the model over each bin
    bool autoRefit = true;    ///< refit a shown fit when the histogram changes
    std::optional<FitRangeValue> range;   ///< none: every bin
    /// What the user set for each parameter, by model then parameter name.
    std::map<std::string, std::map<std::string, fv::FitParameterSpec>> parameters;

    /// The specs of the model in use.
    const std::map<std::string, fv::FitParameterSpec>& specs() const;
    QJsonObject toJson() const;
    static FitSettings fromJson(const QJsonObject& json, FitSettings defaults);
};

class Panel : public QWidget {
    Q_OBJECT

public:
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, fv::ui::PluginMemory memory,
          QWidget* parent = nullptr);

    const Settings& settings() const { return settings_; }
    /// Applies settings given as JSON (remote API), fit settings included,
    /// and fits or clears the fit if asked; throws RemoteError.
    void applyJson(const QJsonObject& params);
    /// The histogram for the current settings, recomputed if out of date.
    const Result& result();
    QJsonObject resultJson();   ///< with "fit" or "fit_error" while a fit is shown
    /// The histogram shown, as it is (not recomputed): for the Fit dialog.
    const Result& shownResult() const { return result_; }
    bool logAxis() const { return settings_.log; }

    // Fitting (the Fit dialog drives these).
    const FitSettings& fitSettings() const { return fit_; }
    /// Stores them (settings and file memory) and redraws the range.
    void setFitSettings(const FitSettings& fit);
    /// Fits the histogram shown with the fit settings; the result (or the
    /// error) is shown on the plot and below it until clearFit().
    void runFit();
    void clearFit();
    const std::optional<fv::FitResult>& fitResult() const { return fitResult_; }
    const QString& fitError() const { return fitError_; }
    bool fitShown() const { return fitShown_; }
    /// The histogram changed since the fit (and it was not refitted).
    bool fitStale() const { return fitStale_; }
    /// Start values guessed from the histogram shown, in the fit range.
    /// Throws std::invalid_argument.
    std::vector<double> guessFit() const;
    /// The display levels, low ≤ high: a fit range to start from.
    FitRangeValue displayLevels() const;
    void openFitDialog();

public slots:
    /// Pick Range on every plot showing the fit range.
    void setPicking(bool picking);

signals:
    void histogramChanged();
    void fitSettingsChanged();
    void fitChanged();
    void pickingChanged(bool picking);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void setSettings(const Settings& settings);   ///< updates the controls, recomputes
    void readControls();
    void syncControls();
    void refreshSources();
    void invalidate(int delayMs = 0);
    /// Recomputes now; for a server's target in the background (shown when
    /// it arrives) unless `wait`.
    void recompute(bool wait = false);
    void apply(Result result);
    void updatePlot();
    void updateLevelMarkers();
    QString csv(QChar separator) const;
    void exportCsv();
    void copy();
    void recallFit();      ///< from the file's memory, if it has some
    void updateFitPlot();  ///< the fitted curve and the line below the plot

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;
    fv::ui::PluginMemory memory_;
    FitSettings fit_;
    std::optional<fv::FitResult> fitResult_;
    QString fitError_;
    bool fitShown_ = false;
    bool fitStale_ = false;
    QPointer<FitDialog> fitDialog_;
    Settings settings_;
    Result result_;
    bool dirty_ = true;
    QTimer* timer_ = nullptr;
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: computed off the GUI thread

    QComboBox* source_ = nullptr;
    QComboBox* binRule_ = nullptr;
    QSpinBox* bins_ = nullptr;
    QLineEdit* binWidth_ = nullptr;
    QDoubleSpinBox* entropyM_ = nullptr;
    QComboBox* range_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QCheckBox* log_ = nullptr;
    QCheckBox* cumulative_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* fitInfo_ = nullptr;
    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* curve_ = nullptr;
    QwtPlotCurve* fitCurve_ = nullptr;
    RangeOverlay* rangeOverlay_ = nullptr;
    QwtPlotMarker* lowMarker_ = nullptr;
    QwtPlotMarker* highMarker_ = nullptr;
    fv::ui::PlotNavigator* navigator_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "histogram.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::histogram
