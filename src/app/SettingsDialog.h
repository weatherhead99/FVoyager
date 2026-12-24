#pragma once

#include "fv/ui/ImageView.h"

#include <QDialog>

#include <cstddef>
#include <initializer_list>

class QCheckBox;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QRadioButton;
class QToolButton;

namespace fv::app {

/// User preferences: the keys of fvoyager.toml (AppConfig.h; docs/DESIGN.md
/// §10, Configuration), read from appConfig() and saved to the user's file.
struct AppSettings {
    bool livePanning = true;   ///< redraw while left-dragging (CanvasView::setLivePanning)
    bool remoteApi = true;     ///< accept connections from Python (remote API, local only)
    bool pyramid = true;          ///< zoomed-out views and histograms from the pyramid (ImageView::setPyramidEnabled)
    int pyramidMemoryMB = 512;    ///< computed pyramid tiles, all images (fv::Pyramid::setCacheBudget)
    int colouredTilesMB = 256;    ///< coloured tiles, all layers (ImageLayerItem::setTileCacheBudget)
    bool rememberFiles = true;    ///< remember how each file was shown, between runs (fv::ViewMemory)
    bool coloredHistogram = true; ///< stretched histograms in the colour map's colours (GradientEditor)
    bool foldPanels = true;       ///< panels start folded to their tabs (DockAreas::foldAll)
    /// Dropped files become targets instead of replacing the file shown
    /// (Ctrl on a drop does the other); stored as "targets" or "open".
    bool dropAddsTargets = false;
    int openFiles = 16;            ///< files kept open for the next read (io::FileCache::setLimits)
    int openFilesMemoryMB = 1024;  ///< what they may hold decompressed (gzipped FITS)
    double readInPartsPercent = 20.0;   ///< images larger than this share of memory: read in parts
    double wholeReadPercent = 50.0;     ///< whole reads of those refused above this share
    fv::ui::CanvasBackground background;   ///< applied with ImageView::setCanvasBackground

    static AppSettings load();
    /// Writes the user's file; an error message, empty on success.
    QString save() const;
};

/// File ▸ Settings… Edits a copy of the settings; the caller applies and
/// saves them when the dialog is accepted. Forget All acts at once (after
/// asking), not on OK.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    /// `rememberedFiles`: how many files the store remembers now.
    SettingsDialog(const AppSettings& settings, std::size_t rememberedFiles, QWidget* parent = nullptr);

    AppSettings settings() const;

signals:
    /// Forget All was confirmed: empty the store of how files were shown.
    void forgetAllRequested();

private:
    AppSettings settings_;
    QCheckBox* livePanning_ = nullptr;
    QCheckBox* coloredHistogram_ = nullptr;
    QCheckBox* foldPanels_ = nullptr;
    QComboBox* dropAction_ = nullptr;
    QSpinBox* openFiles_ = nullptr;
    QSpinBox* openFilesMemory_ = nullptr;
    QDoubleSpinBox* readInParts_ = nullptr;
    QDoubleSpinBox* wholeRead_ = nullptr;
    QCheckBox* remoteApi_ = nullptr;
    QCheckBox* rememberFiles_ = nullptr;
    QCheckBox* pyramid_ = nullptr;
    QSpinBox* pyramidMemory_ = nullptr;
    QSpinBox* colouredTiles_ = nullptr;
    QRadioButton* backgroundColor_ = nullptr;
    QRadioButton* backgroundColorMap_ = nullptr;
    QToolButton* colorButton_ = nullptr;
    QColor color_;

    void updateColorButton();
    /// Greys out the widgets of a key set elsewhere for this run (a
    /// variable, --config or the command line), saying where.
    void markOverridden(const char* key, std::initializer_list<QWidget*> widgets);
};

} // namespace fv::app
