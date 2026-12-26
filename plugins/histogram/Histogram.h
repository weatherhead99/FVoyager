#pragma once
// Histogram plugin: detailed value histograms of the whole image, the
// visible area and each ROI, of what the view shows or of chosen targets, with bin, range, log, cumulative and density control,
// CSV export, model fits (FitDialog), and the plotted data available to
// Python (viewer.histogram()).

#include "FitRange.h"

#include "fv/core/Analysis.h"
#include "fv/core/Fit.h"
#include "fv/core/Series.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QByteArray>
#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTimer;
class QToolButton;
class QTreeWidgetItem;
class QwtPlotMarker;

namespace fv::ui {
class CurveList;
class PluginHost;
class SeriesPlot;
class TargetPicker;
}

namespace fv::plugins::histogram {

class FitDialog;

enum class RangeMode { Data, Levels, Manual };

struct Settings {
    /// The main histogram: "image", "view" or "roi:<name>", or the key of one
    /// kept to a target (Kept).
    QString source = QStringLiteral("image");
    fv::BinRule binRule = fv::BinRule::FreedmanDiaconis;
    int bins = 64;                               ///< for BinRule::Count
    double binWidth = 1.0;                       ///< for BinRule::Width
    double entropyM = fv::kDefaultEntropyM;      ///< for BinRule::Entropy (fv::BinChoice::entropyM)
    RangeMode range = RangeMode::Data;
    double low = 0.0;                            ///< for RangeMode::Manual
    double high = 1.0;
    bool log = true;                             ///< logarithmic count axis
    bool cumulative = false;
    bool density = false;                        ///< plotted per pixel counted and unit of value
};

/// What is plotted.
struct Result {
    QString key;      ///< of the list's entry: `source`, or that of a kept one
    QString source;
    QString target;
    std::size_t plane = 0;
    double low = 0.0;
    double high = 0.0;
    fv::ValueHistogram histogram;
    bool widened = false;   ///< integer/width bins merged to stay within kMaxHistogramBins
    QString error;   ///< why it is empty, e.g. "no ROI named ..."
};

/// A histogram kept to a target, whatever the view shows.
struct Kept {
    QString source;   ///< "image", "view" or "roi:<name>"
    QString owner;    ///< the target whose ROI it is; empty: no ROI
    QString target;   ///< whose pixels are counted, at the same coordinates
    std::optional<fv::Region> area;   ///< the ROI as last seen, should it or its target go
    QString key() const;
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
    /// The counts of one listed histogram, computed if out of date.
    fv::Series series(const QString& source);
    fv::Series series() { return series(settings_.source); }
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

public slots:
    /// Whether it can be seen: not closed, nor behind another tab. While it
    /// can, Grey Others greys the ROIs on the image too.
    void setOnScreen(bool on);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void setSettings(const Settings& settings);   ///< updates the controls, recomputes
    void readControls();
    void syncControls();
    void refreshSources();   ///< the list: the image, the view and the ROIs
    QString sourceName(const QString& source) const;   ///< for the user, with the target of a kept one
    QString areaName(const QString& source) const;     ///< without
    const Kept* kept(const QString& key) const;        ///< null: it follows the view
    bool closed(const QString& key) const;             ///< kept to a target that is
    /// The source a list entry is of, and the target whose ROI that is.
    std::pair<QString, QString> sourceOf(const QString& key) const;
    std::vector<QString> keptTo(const QString& source, const QString& owner) const;
    void setKeptTo(const std::vector<QString>& targets);   ///< those selected
    void targetsChanged();
    void renameTarget(const QString& from, const QString& to);
    bool listed(const QString& source) const;
    void listPicked();
    void itemChanged(QTreeWidgetItem* item, int column);
    void setPlotted(const QString& source, bool on);
    std::vector<QString> picked() const;   ///< those selected in the list
    void chooseColor();
    void greyRois();   ///< on the image, those not selected
    void deleteSelected();   ///< takes ROIs' histograms off the list
    void showListMenu(const QPoint& pos);
    void requestFft();       ///< of the main one
    /// Marks these out of date (all of them: empty `source`), and has those
    /// needed recomputed.
    void invalidate(int delayMs = 0, const QString& source = {});
    void invalidate(int delayMs, const std::function<bool(const QString& key)>& which);
    bool stale(const QString& source) const;
    /// Those to keep up to date: the main one, and while visible those plotted.
    std::vector<QString> needed() const;
    /// Recomputes what is needed and out of date.
    void recompute();
    /// Computes these; for a server's target in the background (shown when
    /// they arrive) unless `wait`.
    void compute(std::vector<QString> sources, bool wait);
    void apply(std::vector<Result> results);
    /// Offers every histogram made as a data series ("histogram:<source>").
    void publishSeries();
    void mainChanged();   ///< another histogram, or another result, is the main one
    std::vector<const Result*> plottedResults() const;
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
    Result result_;   ///< the main one's (settings_.source)
    struct Computed {
        Result result;
        bool stale = true;
    };
    std::map<QString, Computed> results_;   ///< by source, once made
    std::set<QString> computing_;           ///< on the worker thread
    std::set<QString> plotted_{QStringLiteral("image")};
    std::set<QString> deleted_;             ///< ROIs left off the list
    std::vector<Kept> kept_;
    std::map<QString, QByteArray> stamps_;  ///< of the targets they are kept to, when last counted
    std::map<QString, QColor> colors_;   ///< by source; an ROI's is the ROI's own
    bool onScreen_ = false;
    QPointer<fv::ui::CanvasView> greyedOn_;   ///< the canvas with ROIs greyed
    std::map<QString, fv::Region> rois_;   ///< by source, as last told of
    std::set<QString> offered_;             ///< to other plugins
    QTimer* timer_ = nullptr;
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: computed off the GUI thread

    fv::ui::CurveList* list_ = nullptr;
    QToolButton* delete_ = nullptr;
    QComboBox* binRule_ = nullptr;
    QSpinBox* bins_ = nullptr;
    QLineEdit* binWidth_ = nullptr;
    QDoubleSpinBox* entropyM_ = nullptr;
    QComboBox* range_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QCheckBox* log_ = nullptr;
    QCheckBox* cumulative_ = nullptr;
    QCheckBox* density_ = nullptr;
    fv::ui::TargetPicker* targets_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* fitInfo_ = nullptr;
    fv::ui::SeriesPlot* plot_ = nullptr;
    RangeOverlay* rangeOverlay_ = nullptr;
    QwtPlotMarker* lowMarker_ = nullptr;
    QwtPlotMarker* highMarker_ = nullptr;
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
