#pragma once
// CCD Regions plugin: regions for the readout layout of each amplifier
// image (layer) shown — serial and parallel prescan and overscan, the image
// area, and DATASEC/BIASSEC equivalents — from the prescan and image sizes,
// binning and the readout corner the user gives. The regions join the
// window's region list like header sections (Show Only, Trim Off, the
// Overscan plugin's region choice). Python: viewer.ccd_regions(...).

#include "CcdLayout.h"

#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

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
    bool enabled = false;     ///< regions from the settings below; those a profile gives need no enabling
    bool useProfile = true;   ///< layers placed by a profile take its readout, not the settings below
    Geometry geometry;
    Corner corner = Corner::BottomLeft;   ///< for layers without their own
    QMap<QString, Corner> corners;        ///< per layer name (mosaics)
};

struct LayerLayout {
    QString name;
    long long width = 0, height = 0;
    Corner corner = Corner::BottomLeft;   ///< in the layer's own pixels
    Corner shown = Corner::BottomLeft;    ///< the same corner on the canvas
    bool fromProfile = false;             ///< corner and sizes from the layer's profile readout
    bool listed = false;                  ///< its regions join the region list: from a profile, or enabled
    fv::Affine2D toFrame;
    Layout layout;
};

class Panel : public QWidget {
    Q_OBJECT

public:
    /// `settings` and `memory`: the plugin's (PluginHost::settings, memory).
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory,
          QWidget* parent = nullptr);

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
    /// Greys out (and fills in) what the profile sets, when every layer takes its readout from it.
    void updateProfileControls();
    /// Saves the settings as the last used (preferences) and, when there is
    /// memory, for the open file.
    void save() const;
    /// The last used settings (preferences).
    Settings saved() const;
    /// The settings remembered for the open file, else the last used; called
    /// when the entry on screen changes (PluginHost::shownEntryChanged).
    void recall();
    /// `params` (JSON as for the remote API) applied to `base`; throws RemoteError.
    Settings parse(const QJsonObject& params, Settings base) const;
    static QJsonObject settingsJson(const Settings& settings);
    /// Where the shown file's settings are kept: the File scope, but the
    /// Entry scope on a target made from an entry (an Archon split: its
    /// taps are other images than the frame).
    fv::ui::PluginMemory::Scope memoryScope() const;

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;   // preferences, QSettings plugins/<id>/
    fv::ui::PluginMemory memory_;    // per file: {"settings": settingsJson} (memoryScope)
    Settings settings_;
    std::vector<LayerLayout> layers_;
    QString sentKey_;   // what was last handed to the window (avoids refresh loops)

    QCheckBox* enabled_ = nullptr;
    QCheckBox* useProfile_ = nullptr;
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
