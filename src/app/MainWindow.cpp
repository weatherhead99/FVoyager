#include "MainWindow.h"

#include "fv/core/BuildInfo.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/FitsSections.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/HduList.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/MetadataTable.h"
#include "fv/ui/RegionList.h"

#include <QAction>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QApplication>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QScopeGuard>
#include <QStatusBar>


namespace fv::app {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FVoyager"));
    setAcceptDrops(true);

    imageView_ = new ui::ImageView(this);
    setCentralWidget(imageView_);

    header_ = new ui::MetadataTable(this);
    headerDock_ = new QDockWidget(tr("Header"), this);
    headerDock_->setObjectName(QStringLiteral("headerDock"));
    headerDock_->setWidget(header_);
    addDockWidget(Qt::BottomDockWidgetArea, headerDock_);
    headerDock_->hide();

    hduList_ = new ui::HduList(this);
    hduDock_ = new QDockWidget(tr("HDUs"), this);
    hduDock_->setObjectName(QStringLiteral("hduDock"));
    hduDock_->setWidget(hduList_);
    addDockWidget(Qt::LeftDockWidgetArea, hduDock_);
    hduDock_->hide();
    connect(hduList_, &ui::HduList::hduSelected, this, &MainWindow::selectHdu);

    regionList_ = new ui::RegionList(this);
    regionDock_ = new QDockWidget(tr("Regions"), this);
    regionDock_->setObjectName(QStringLiteral("regionDock"));
    regionDock_->setWidget(regionList_);
    addDockWidget(Qt::LeftDockWidgetArea, regionDock_);
    regionDock_->hide();
    connect(regionList_, &ui::RegionList::regionsChanged, imageView_->canvas(), &ui::CanvasView::setRegions);

    statusBar()->addPermanentWidget(createNavigationSelector());
    pixelInfo_ = new QLabel(this);
    statusBar()->addPermanentWidget(pixelInfo_);
    connect(imageView_, &ui::ImageView::pixelInfoChanged, pixelInfo_, &QLabel::setText);

    settings_ = AppSettings::load();
    applySettings();
    createMenus();
    statusBar()->showMessage(tr("Ready"));
    resize(1280, 860);
}

MainWindow::~MainWindow() = default;

QWidget* MainWindow::createNavigationSelector() {
    auto* box = new QWidget(this);
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 12, 0);
    layout->addWidget(new QLabel(tr("Navigation:"), box));

    struct Choice {
        ui::NavigationMode mode;
        QString label;
        QString tip;
    };
    const Choice choices[] = {
        {ui::NavigationMode::WheelZoom, tr("Wheel zoom"),
         tr("Left-drag pans, the wheel zooms, double-click fits")},
        {ui::NavigationMode::RightDragZoom, tr("Right-drag zoom"),
         tr("Left-drag pans; right-drag zooms (right/up = in, left/down = out); the wheel also zooms")},
    };
    auto* group = new QButtonGroup(box);
    ui::CanvasView* canvas = imageView_->canvas();
    for (const Choice& c : choices) {
        auto* button = new QRadioButton(c.label, box);
        button->setToolTip(c.tip);
        button->setChecked(c.mode == canvas->navigationMode());
        group->addButton(button, static_cast<int>(c.mode));
        layout->addWidget(button);
    }
    connect(group, &QButtonGroup::idClicked, canvas,
            [canvas](int id) { canvas->setNavigationMode(static_cast<ui::NavigationMode>(id)); });
    return box;
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    QAction* open = file->addAction(tr("&Open…"), this, &MainWindow::showOpenDialog);
    open->setShortcut(QKeySequence::Open);
    file->addSeparator();
    QAction* settings = file->addAction(tr("&Settings…"), this, &MainWindow::showSettings);
    settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    settings->setMenuRole(QAction::PreferencesRole);
    file->addSeparator();
    QAction* quit = file->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    QAction* fit = view->addAction(tr("Zoom to &Fit"), imageView_->canvas(), &ui::CanvasView::zoomToFit);
    fit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    view->addSeparator();
    QAction* next = view->addAction(tr("&Next Image HDU"), this, [this] { stepHdu(+1); });
    next->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageDown));
    QAction* previous = view->addAction(tr("&Previous Image HDU"), this, [this] { stepHdu(-1); });
    previous->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageUp));
    QAction* showHdus = hduDock_->toggleViewAction();
    showHdus->setText(tr("HDU &List"));
    showHdus->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    view->addAction(showHdus);
    QAction* showRegions = regionDock_->toggleViewAction();
    showRegions->setText(tr("&Regions"));
    showRegions->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    view->addAction(showRegions);
    QAction* showHeader = headerDock_->toggleViewAction();
    showHeader->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    view->addAction(showHeader);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About FVoyager"), this, &MainWindow::showAbout);
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
}

void MainWindow::showOpenDialog() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open FITS file"), lastDirectory_,
        tr("FITS files (*.fits *.fit *.fts *.fits.gz *.fit.gz *.fz *.fits.fz);;All files (*)"));
    if (!path.isEmpty()) openFile(path);
}

bool MainWindow::openFile(const QString& path) {
    const QString name = QFileInfo(path).fileName();
    try {
        // CFITSIO takes a narrow path: UTF-8 on Linux, the ANSI code page on Windows.
        auto file = std::make_unique<io::FitsFile>(io::FitsFile::open(QFile::encodeName(path).toStdString()));
        const int hdu = file->defaultImageHdu();
        if (hdu < 0) {
            QMessageBox::warning(this, tr("No image"), tr("%1 contains no image data.").arg(name));
            return false;
        }

        QApplication::setOverrideCursor(Qt::WaitCursor);
        const auto restoreCursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
        auto document = file->readImage(hdu);   // read before replacing the current file

        file_ = std::move(file);
        hduList_->setHdus(file_->hdus());
        if (file_->hdus().size() > 1) hduDock_->show();
        imageView_->setDocument(document);
        header_->setMetadata(document->metadata());
        showHeaderRegions(document->metadata());
        if (!regionList_->regions().empty()) regionDock_->show();
        displayedHdu_ = hdu;
        hduList_->setDisplayedHdu(hdu);

        const QString title = QString::fromStdString(document->displayName());
        setWindowTitle(tr("%1 — FVoyager").arg(title));
        statusBar()->showMessage(tr("Opened %1  (%2 x %3, %4 plane(s))")
                                     .arg(title)
                                     .arg(document->width())
                                     .arg(document->height())
                                     .arg(document->planeCount()),
                                 10000);
        lastDirectory_ = QFileInfo(path).absolutePath();
        return true;
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Could not open %1").arg(name), QString::fromLocal8Bit(e.what()));
        return false;
    }
}

bool MainWindow::showHdu(int hdu) {
    if (!file_) return false;
    try {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const auto restoreCursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
        auto document = file_->readImage(hdu);

        // Same-sized HDUs (e.g. detector amplifiers) keep the zoom and pan.
        const auto& previous = imageView_->document();
        const bool sameSize = previous && previous->width() == document->width() &&
                              previous->height() == document->height();
        imageView_->setDocument(document, /*resetView=*/!sameSize);
        header_->setMetadata(document->metadata());
        showHeaderRegions(document->metadata());
        displayedHdu_ = hdu;
        hduList_->setDisplayedHdu(hdu);

        const QString title = QString::fromStdString(document->displayName());
        setWindowTitle(tr("%1 — FVoyager").arg(title));
        statusBar()->showMessage(tr("Showing %1").arg(title), 5000);
        return true;
    } catch (const std::exception& e) {
        hduList_->setDisplayedHdu(displayedHdu_);   // put the selection back
        QMessageBox::critical(this, tr("Could not read HDU %1").arg(hdu), QString::fromLocal8Bit(e.what()));
        return false;
    }
}

void MainWindow::selectHdu(int hdu) {
    if (!file_ || hdu < 0 || hdu >= static_cast<int>(file_->hdus().size())) return;
    if (hdu == displayedHdu_) {   // back from a header-only HDU: restore the image's header
        if (imageView_->document()) header_->setMetadata(imageView_->document()->metadata());
        return;
    }
    if (file_->hdus()[static_cast<std::size_t>(hdu)].hasImageData()) {
        showHdu(hdu);
        return;
    }
    // No pixels to show: display its header instead and say so.
    try {
        header_->setMetadata(file_->readHeader(hdu));
        headerDock_->show();
        statusBar()->showMessage(tr("HDU %1 has no image data; showing its header").arg(hdu), 5000);
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Could not read HDU %1").arg(hdu), QString::fromLocal8Bit(e.what()));
    }
}

void MainWindow::showHeaderRegions(const fv::Metadata& header) {
    // Later, user ROIs and remotely added regions join these.
    regionList_->setRegions(io::headerSectionRegions(header));
}

void MainWindow::stepHdu(int step) {
    if (!file_) return;
    const int hdu = hduList_->nextImageHdu(displayedHdu_, step);
    if (hdu >= 0 && hdu != displayedHdu_) showHdu(hdu);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            openFile(url.toLocalFile());
            break;   // one image per window until frames arrive (milestone 3)
        }
    }
}

void MainWindow::showSettings() {
    SettingsDialog dialog(settings_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    settings_ = dialog.settings();
    settings_.save();
    applySettings();
}

void MainWindow::applySettings() {
    imageView_->canvas()->setLivePanning(settings_.livePanning);
}

void MainWindow::showAbout() {
    QString text = tr("<h3>FVoyager %1</h3><p>Image viewer for FITS, HDF5 and live data.</p><table>")
                       .arg(QString::fromStdString(fv::version()));
    for (const auto& [name, version] : ui::allComponentVersions()) {
        text += QStringLiteral("<tr><td>%1</td><td>&nbsp;%2</td></tr>")
                    .arg(QString::fromStdString(name).toHtmlEscaped(),
                         QString::fromStdString(version).toHtmlEscaped());
    }
    text += QStringLiteral("</table>");
    QMessageBox::about(this, tr("About FVoyager"), text);
}

} // namespace fv::app
