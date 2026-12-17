#pragma once
// Histogram plugin: a detailed value histogram of the whole image, the
// visible area or an ROI, with bin, range, log and cumulative control,
// CSV export, and the plotted data available to Python
// (viewer.histogram()).

#include "fv/core/Analysis.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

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

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    const Settings& settings() const { return settings_; }
    /// Applies settings given as JSON (remote API); throws RemoteError.
    void applyJson(const QJsonObject& params);
    /// The histogram for the current settings, recomputed if out of date.
    const Result& result();
    QJsonObject resultJson();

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

    fv::ui::PluginHost& host_;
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
    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* curve_ = nullptr;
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
