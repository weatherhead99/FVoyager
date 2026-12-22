#pragma once
// Archon plugin: splits a frame saved by the Archon GUI (one FITS image of
// all CCD outputs, with no header saying where they are) into one layer per
// tap, using the controller's configuration (.acf; ArchonConfig.h). Each
// tap becomes its own image in readout order, so the CCD Regions and
// Overscan plugins can treat it like any amplifier image; the layers are
// placed where the taps were in the frame, or unflipped in readout order.
// HDR frames (SAMPLEMODE = 1) can be rescaled to 16-bit units as float32.
// Optionally each tap is outlined as a region: on the split target, each
// layer; on a frame the configuration fits, each tap's block.
// The result is the target "archon". Python: viewer.archon(...).

#include "ArchonConfig.h"

#include "fv/core/ImageDocument.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QSet>

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <memory>
#include <optional>

class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::archon {

inline const QString kOwner = QStringLiteral("archon");
inline const QString kTarget = QStringLiteral("archon");

class Panel : public QWidget {
    Q_OBJECT

public:
    /// `settings` and `memory`: the plugin's (PluginHost::settings, memory).
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory,
          QWidget* parent = nullptr);

    /// Reads an .acf file; throws std::runtime_error (unreadable) or
    /// std::invalid_argument (not a usable configuration). Nothing changes
    /// on failure.
    void loadFile(const QString& path);
    /// Uses configuration text (an .acf, or its [CONFIG] lines); throws
    /// std::invalid_argument. `origin` describes it ("pasted", a path).
    void setConfigText(const QString& text, const QString& origin);
    /// Splits the image shown (or the one split last, while the result is
    /// shown) into the target; throws std::runtime_error saying why not.
    void split(bool resetView = true);

    /// Applies settings given as JSON (remote API); throws RemoteError.
    void applyJson(const QJsonObject& params);
    QJsonObject stateJson() const;

private:
    void chooseFile();
    void pasteConfig();
    void splitClicked();
    void optionsChanged();
    /// Sends the tap regions for what is shown (or none) to the host.
    void updateRegions();
    void updateControls();
    void save() const;
    void load();
    /// The configuration and options of the last split, as remembered per
    /// frame in the file's memory: {"splits": {"<entry>": splitJson()}}.
    QJsonObject splitJson() const;
    /// When an entry of a file is first shown after the file opened: splits
    /// it again if it was split before (and autoSplit_).
    void recall();

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;   // preferences, QSettings plugins/<id>/
    fv::ui::PluginMemory memory_;    // per file: the splits of its frames
    QSet<QString> recalled_;         // entries of the open file already looked at by recall()
    bool autoSplit_ = true;          ///< split a frame again when it was split before
    QString configText_;
    QString origin_;
    std::optional<ArchonConfig> config_;
    bool readoutOrder_ = false;
    bool archonOrientation_ = false;   ///< the split result upside down, as the Archon GUI shows frames
    bool hdr_ = true;
    bool regions_ = false;
    QString sentRegions_;   // what was sent last, to skip repeats
    // The frame split last (kept while its result is shown) and the outcome.
    std::shared_ptr<fv::ImageDocument> source_;
    std::size_t sourcePlane_ = 0;
    QString sourceName_;
    QString status_;

    QLabel* originLabel_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* table_ = nullptr;
    QCheckBox* readoutOrderBox_ = nullptr;
    QCheckBox* archonOrientationBox_ = nullptr;
    QCheckBox* hdrBox_ = nullptr;
    QCheckBox* regionsBox_ = nullptr;
    QCheckBox* autoSplitBox_ = nullptr;
    QPushButton* splitButton_ = nullptr;
    QLabel* info_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "archon.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::archon
