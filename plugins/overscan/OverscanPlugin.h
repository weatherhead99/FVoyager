#pragma once
// Overscan plugin: subtracts the bias level measured in an overscan region
// (the header's BIASSEC or another section, or an ROI) from each layer of
// the image shown, as one value, per row/column, or as a Chebyshev
// polynomial along the readout direction. The panel plots the overscan
// profile and the model; the corrected image is the viewer target
// "overscan.corrected".

#include "fv/core/Frame.h"
#include "fv/core/Overscan.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/Plugin.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;
class QwtPlot;
class QwtPlotCurve;

namespace fv::ui {
class PlotNavigator;
class PluginHost;
}

namespace fv::plugins::overscan {

inline const QString kTarget = QStringLiteral("overscan.corrected");

struct Settings {
    /// "auto" (the header's BIASSEC, else CCD Regions' "serial overscan", else
    /// another overscan-like header section), "header:<KEYWORD>",
    /// "region:<name>" (a region a plugin added) or "roi:<name>".
    QString region = QStringLiteral("auto");
    fv::OverscanOptions options;
    bool autoUpdate = true;
};

struct LayerResult {
    QString name;
    QString region;          ///< e.g. "BIASSEC [1025:1056,1:4096]", "ROI roi1"
    QString error;           ///< why this layer was left as it is
    bool corrected = false;
    fv::OverscanModel model;
};

struct Result {
    QString error;           ///< nothing could be done
    QString title;           ///< what was corrected, e.g. "ccd.fits[1]"
    QString regionUsed;      ///< "header:BIASSEC", "roi:roi1"
    std::size_t plane = 0;
    std::vector<LayerResult> layers;
    std::vector<fv::remote::LayerData> output;   ///< the corrected layers (all layers, placed as shown)
};

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    /// Applies settings given as JSON (remote API); throws RemoteError.
    void applyJson(const QJsonObject& params);
    /// The correction for the current settings, recomputed if out of date.
    const Result& result();
    QJsonObject resultJson();
    /// Puts the corrected image on screen (computing it first if needed).
    void showCorrected();
    /// Computes if needed, unless updates are only made by hand.
    void bringUpToDate();
    /// The overscan profile of the layer shown in the plot (for FFT, Plot).
    std::vector<double> profileLines() const;
    std::vector<double> profileValues() const;
    QString profileTitle() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void setSettings(const Settings& settings);
    void readControls();
    void syncControls();
    void refreshRegions();
    /// Takes what the window shows as the input, unless it is our own output.
    void refreshSource();
    bool windowShowsOwnTarget() const;
    void invalidate(int delayMs = 0);
    void recompute();
    void updateDisplay();
    void updateTarget();
    /// The region to use: settings_.region with "auto" resolved; empty if none.
    QString resolvedRegion() const;

    fv::ui::PluginHost& host_;
    Settings settings_;
    Result result_;
    bool dirty_ = true;
    bool targetShown_ = false;   // the target exists and follows the result
    QTimer* timer_ = nullptr;

    fv::Frame source_;            // the input: what the window showed last, not our output
    QString sourceTitle_;
    std::size_t sourcePlane_ = 0;
    std::vector<fv::Region> sourceRois_;   // ROIs belong to what is shown
    std::vector<fv::Region> sourceRegions_;   // regions plugins added (CCD Regions)

    QComboBox* region_ = nullptr;
    QComboBox* method_ = nullptr;
    QComboBox* statistic_ = nullptr;
    QComboBox* axis_ = nullptr;
    QSpinBox* skip_ = nullptr;
    QSpinBox* order_ = nullptr;
    QDoubleSpinBox* clip_ = nullptr;
    QLabel* orderLabel_ = nullptr;
    QLabel* clipLabel_ = nullptr;
    QCheckBox* autoUpdate_ = nullptr;
    QPushButton* update_ = nullptr;
    QPushButton* show_ = nullptr;
    QComboBox* layer_ = nullptr;
    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* measured_ = nullptr;
    QwtPlotCurve* rejected_ = nullptr;
    QwtPlotCurve* model_ = nullptr;
    fv::ui::PlotNavigator* navigator_ = nullptr;
    QLabel* info_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "overscan.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::overscan
