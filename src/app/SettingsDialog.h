#pragma once

#include "fv/ui/ImageView.h"

#include <QDialog>

#include <cstddef>

class QCheckBox;
class QComboBox;
class QSpinBox;
class QRadioButton;
class QToolButton;

namespace fv::app {

/// User preferences, stored with QSettings (per user, per platform: e.g.
/// ~/.config/FVoyager/FVoyager.conf on Linux, the registry on Windows).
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
    /// Kept by ImageView (it applies to plugin views too); save() sets it.
    fv::ui::CanvasBackground background;

    static AppSettings load();
    void save() const;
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
};

} // namespace fv::app
