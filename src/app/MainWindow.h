#pragma once

#include "SettingsDialog.h"

#include <QMainWindow>

#include <memory>

class QAction;
class QDockWidget;
class QLabel;
class QListWidget;

namespace fv {
class Metadata;
} // namespace fv

namespace fv::io {
class FitsFile;
} // namespace fv::io

namespace fv::ui {
class HduList;
class ImageView;
class LayerPanel;
class MetadataTable;
class RegionList;
} // namespace fv::ui

namespace fv::remote {
struct TargetDisplay;
} // namespace fv::remote

namespace fv::app {

class RemoteController;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Opens a FITS file in simple mode: its default image HDU, with the
    /// HDU list to switch between HDUs. With asMosaic, all its image HDUs
    /// are shown as one mosaic frame instead. Errors are reported in a
    /// message box and leave the current file shown. Returns true on success.
    bool openFile(const QString& path, bool asMosaic = false);

    /// Starts the remote API (Python client) unless disabled in the
    /// settings or by `disabled`. `name` picks the viewer name (empty: the
    /// first free default, "fvoyager", "fvoyager-2", ...).
    void startRemote(const QString& name, bool disabled);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void createMenus();
    QWidget* createNavigationSelector();
    void showOpenDialog(bool asMosaic);
    void showAbout();
    void showSettings();
    void applySettings();

    /// Reads and displays an image HDU of the open file. Returns false (after
    /// reporting the error) if it cannot be read.
    bool showHdu(int hdu);
    /// Reaction to a selection in the HDU list: images are displayed, other
    /// HDUs only have their header shown.
    void selectHdu(int hdu);
    /// Displays the next (step +1) or previous (-1) image HDU, wrapping.
    void stepHdu(int step);
    /// Regions defined by the displayed image's header (DATASEC, …).
    void showHeaderRegions(const fv::Metadata& header);

    /// Mosaic mode: all image HDUs of the open file as one frame.
    bool showMosaic();
    /// Switches between simple mode (displayed HDU) and mosaic mode.
    void toggleMosaic(bool mosaic);
    /// Header panel shows the given mosaic layer's header.
    void showLayerHeader(std::size_t layer);
    void updateModeActions();

    // Remote API targets (docs/DESIGN.md §8).
    void applyRemoteEnabled();
    void showRemoteTarget(bool newTarget, bool resetView, bool resetLevels);
    void applyRemoteDisplay(const remote::TargetDisplay& display);
    void showRemoteRegions();
    void closeRemoteTarget();
    void updateTargetList();
    void updateRemoteStatus();
    /// Leaves file mode (simple or mosaic): forgets the open file.
    void closeFile();
    bool multiLayer() const;

    ui::ImageView* imageView_ = nullptr;
    ui::MetadataTable* header_ = nullptr;
    QDockWidget* headerDock_ = nullptr;
    QLabel* pixelInfo_ = nullptr;
    ui::HduList* hduList_ = nullptr;
    QDockWidget* hduDock_ = nullptr;
    ui::RegionList* regionList_ = nullptr;
    QDockWidget* regionDock_ = nullptr;
    ui::LayerPanel* layerPanel_ = nullptr;
    QDockWidget* layerDock_ = nullptr;
    QAction* mosaicAction_ = nullptr;
    QAction* nextHduAction_ = nullptr;
    QAction* previousHduAction_ = nullptr;
    QListWidget* targetList_ = nullptr;
    QDockWidget* targetDock_ = nullptr;
    QLabel* remoteStatus_ = nullptr;
    RemoteController* remote_ = nullptr;
    QString viewerName_;          // requested with --name
    bool remoteDisabled_ = false;   // --no-remote
    bool remoteConfigured_ = false; // startRemote() was called

    std::unique_ptr<io::FitsFile> file_;   // kept open while shown
    int displayedHdu_ = -1;       // simple mode
    bool mosaicMode_ = false;
    QString lastDirectory_;
    AppSettings settings_;
};

} // namespace fv::app
