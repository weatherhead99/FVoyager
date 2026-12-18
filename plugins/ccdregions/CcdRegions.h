#pragma once
// CCD Regions plugin: regions for the readout layout of each amplifier
// image (layer) shown — serial and parallel prescan and overscan, the image
// area, and DATASEC/BIASSEC equivalents — from the prescan and image sizes,
// binning and the readout corner the user gives. The regions join the
// window's region list like header sections (Show Only, Trim Off, the
// Overscan plugin's region choice). Python: viewer.ccd_regions(...).

#include "CcdLayout.h"

#include "fv/ui/plugin/Plugin.h"

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QSpinBox;
class QTableWidget;

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::ccdregions {

inline const QString kOwner = QStringLiteral("ccdregions");

struct Settings {
    bool enabled = false;
    Geometry geometry;
    Corner corner = Corner::BottomLeft;   ///< for layers without their own
    QMap<QString, Corner> corners;        ///< per layer name (mosaics)
};

struct LayerLayout {
    QString name;
    long long width = 0, height = 0;
    Corner corner = Corner::BottomLeft;   ///< in the layer's own pixels
    Corner shown = Corner::BottomLeft;    ///< the same corner on the canvas
    fv::Affine2D toFrame;
    Layout layout;
};

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    /// Applies settings given as JSON (remote API); throws RemoteError.
    void applyJson(const QJsonObject& params);
    QJsonObject stateJson() const;

private:
    void setSettings(const Settings& settings);
    void readControls();
    void syncControls();
    /// Recomputes the layouts of what is shown and hands the regions to the
    /// window when they changed.
    void recompute();
    void updateTable();
    Corner cornerFor(const QString& layer) const;
    void save() const;
    void load();

    fv::ui::PluginHost& host_;
    Settings settings_;
    std::vector<LayerLayout> layers_;
    QString sentKey_;   // what was last handed to the window (avoids refresh loops)

    QCheckBox* enabled_ = nullptr;
    QSpinBox* serialPrescan_ = nullptr;
    QSpinBox* parallelPrescan_ = nullptr;
    QSpinBox* columns_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QSpinBox* binX_ = nullptr;
    QSpinBox* binY_ = nullptr;
    QComboBox* corner_ = nullptr;
    QComboBox* serialAxis_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* info_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "ccdregions.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::ccdregions
