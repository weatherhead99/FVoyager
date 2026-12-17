#pragma once

#include "fv/ui/ImageView.h"

#include <QDialog>

class QCheckBox;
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
    /// Kept by ImageView (it applies to plugin views too); save() sets it.
    fv::ui::CanvasBackground background;

    static AppSettings load();
    void save() const;
};

/// File ▸ Settings… Edits a copy of the settings; the caller applies and
/// saves them when the dialog is accepted.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const AppSettings& settings, QWidget* parent = nullptr);

    AppSettings settings() const;

private:
    AppSettings settings_;
    QCheckBox* livePanning_ = nullptr;
    QCheckBox* remoteApi_ = nullptr;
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
