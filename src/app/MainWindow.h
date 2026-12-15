#pragma once

#include "SettingsDialog.h"

#include <QMainWindow>

#include <memory>

class QDockWidget;
class QLabel;

namespace fv {
class Metadata;
} // namespace fv

namespace fv::io {
class FitsFile;
} // namespace fv::io

namespace fv::ui {
class HduList;
class ImageView;
class MetadataTable;
class RegionList;
} // namespace fv::ui

namespace fv::app {

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Opens a FITS file and shows its default image HDU; the HDU list
    /// switches between HDUs afterwards. Errors are reported in a message
    /// box and leave the current file shown. Returns true on success.
    bool openFile(const QString& path);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void createMenus();
    QWidget* createNavigationSelector();
    void showOpenDialog();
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

    ui::ImageView* imageView_ = nullptr;
    ui::MetadataTable* header_ = nullptr;
    QDockWidget* headerDock_ = nullptr;
    QLabel* pixelInfo_ = nullptr;
    ui::HduList* hduList_ = nullptr;
    QDockWidget* hduDock_ = nullptr;
    ui::RegionList* regionList_ = nullptr;
    QDockWidget* regionDock_ = nullptr;

    std::unique_ptr<io::FitsFile> file_;   // kept open while shown
    int displayedHdu_ = -1;
    QString lastDirectory_;
    AppSettings settings_;
};

} // namespace fv::app
