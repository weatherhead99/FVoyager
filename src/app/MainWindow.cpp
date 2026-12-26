#include "MainWindow.h"

#include "ImageMathPanel.h"

#include "DockAreas.h"
#include "RemoteController.h"
#include "ServerConnection.h"
#include "ExportImageDialog.h"
#include "SaveProfileDialog.h"
#include "ServerPanel.h"
#include "WorldDialog.h"
#include "ViewArea.h"

#include "fv/core/BuildInfo.h"
#include "fv/core/ColorMap.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/Ds9Regions.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/io/Mosaic.h"
#include "fv/core/FrameServer.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/core/Roi.h"
#include "fv/ui/BuildInfo.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/GradientEditor.h"
#include "fv/ui/HduList.h"
#include "fv/ui/ImageLayerItem.h"
#include "fv/ui/HistogramLUTWidget.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/LayerPanel.h"
#include "fv/ui/MetadataTable.h"
#include "fv/ui/RegionList.h"
#include "fv/ui/RoiPanel.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginManager.h"

// Shipped instrument profiles, relative to the executable (FVPlugins.cmake).
#ifndef FV_PROFILE_RELATIVE_DIRS
#define FV_PROFILE_RELATIVE_DIRS "profiles"
#endif

#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDesktopServices>
#include <QDockWidget>
#include <QTabWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <filesystem>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFont>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QMenu>
#include <QLoggingCategory>
#include <QMimeData>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QStatusBar>
#include <QStringList>
#include <QToolBar>
#include <QStyle>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fv::app {

// Syncing a server target's mirror with its settings there:
// QT_LOGGING_RULES="fv.mirror.debug=true" shows each step.
Q_LOGGING_CATEGORY(lcMirror, "fv.mirror", QtWarningMsg)

namespace {
/// What identifies a layer's pixels: its document, or its remote pixels.
const void* pixelsOf(const fv::Layer& layer) {
    return layer.document ? static_cast<const void*>(layer.document.get()) : layer.remote.get();
}
} // namespace

namespace {
QString keepPartMenuText(fv::KeepPart part) {
    switch (part) {
    case fv::KeepPart::View: return MainWindow::tr("&View (Centre and Zoom)");
    case fv::KeepPart::Plane: return MainWindow::tr("&Plane");
    case fv::KeepPart::Levels: return MainWindow::tr("&Levels");
    case fv::KeepPart::StretchColor: return MainWindow::tr("&Stretch and Colour Map");
    case fv::KeepPart::Layers: return MainWindow::tr("La&yers Shown");
    case fv::KeepPart::Trims: return MainWindow::tr("&Trims");
    case fv::KeepPart::Orientation: return MainWindow::tr("&Orientation");
    case fv::KeepPart::World: return MainWindow::tr("&World Coordinates");
    }
    return {};
}

QString keepPartWord(fv::KeepPart part) {
    switch (part) {
    case fv::KeepPart::View: return MainWindow::tr("view");
    case fv::KeepPart::Plane: return MainWindow::tr("plane");
    case fv::KeepPart::Levels: return MainWindow::tr("levels");
    case fv::KeepPart::StretchColor: return MainWindow::tr("stretch and colour map");
    case fv::KeepPart::Layers: return MainWindow::tr("layers shown");
    case fv::KeepPart::Trims: return MainWindow::tr("trims");
    case fv::KeepPart::Orientation: return MainWindow::tr("orientation");
    case fv::KeepPart::World: return MainWindow::tr("world coordinates");
    }
    return {};
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FVoyager"));
    setAcceptDrops(true);

    // The views in the centre (docs/DESIGN.md §5, "Several views in one
    // window"); imageView_ is the current one's, and the panels follow it.
    viewArea_ = new ViewArea(this);
    setCentralWidget(viewArea_);
    imageView_ = new ui::ImageView;
    viewArea_->addView(imageView_, viewArea_->freeName());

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
    connect(hduList_, &ui::HduList::showInNewViewRequested, this, &MainWindow::showHduInNewView);

    regionList_ = new ui::RegionList(this);
    regionDock_ = new QDockWidget(tr("Regions"), this);
    regionDock_->setObjectName(QStringLiteral("regionDock"));
    regionDock_->setWidget(regionList_);
    addDockWidget(Qt::LeftDockWidgetArea, regionDock_);
    regionDock_->hide();
    connect(regionList_, &ui::RegionList::regionsChanged, this,
            [this](const std::vector<fv::Region>& regions) { imageView_->canvas()->setRegions(regions); });
    connect(regionList_, &ui::RegionList::convertToRoisRequested, this, &MainWindow::convertToRois);
    connect(regionList_, &ui::RegionList::trimRequested, this, &MainWindow::toggleTrim);
    connect(regionList_, &ui::RegionList::trimsResetRequested, this, [this] {
        trims_.clear();
        applyTrims(true);
        notifyShownSettings();
    });
    connect(regionList_, &ui::RegionList::roiColorRequested, this, &MainWindow::setRoiColor);
    connect(regionList_, &ui::RegionList::roiStyleRequested, this, &MainWindow::setRoiStyle);

    layerPanel_ = new ui::LayerPanel(this);
    layerDock_ = new QDockWidget(tr("Layers"), this);
    layerDock_->setObjectName(QStringLiteral("layerDock"));
    layerDock_->setWidget(layerPanel_);
    addDockWidget(Qt::LeftDockWidgetArea, layerDock_);
    layerDock_->hide();
    connect(layerPanel_, &ui::LayerPanel::layerVisibilityChanged, this, [this](std::size_t layer, bool visible) {
        imageView_->setLayerVisible(layer, visible);
        updateModeActions();
        refreshRegions();
    });
    connect(layerPanel_, &ui::LayerPanel::showOnlyRequested, this, &MainWindow::showOnlyLayers);
    connect(layerPanel_, &ui::LayerPanel::addToTargetsRequested, this, &MainWindow::addLayersToTargets);
    connect(layerPanel_, &ui::LayerPanel::showAllRequested, this, &MainWindow::showAllLayers);
    connect(layerPanel_, &ui::LayerPanel::perLayerLevelsToggled, this,
            [this](bool on) { imageView_->setPerLayerLevels(on); });
    connect(layerPanel_, &ui::LayerPanel::layerSelected, this, &MainWindow::showLayerHeader);
    connect(layerPanel_, &ui::LayerPanel::orientRequested, this, &MainWindow::orientLayers);
    connect(layerPanel_, &ui::LayerPanel::resetOrientationRequested, this,
            [this](const std::vector<std::size_t>& layers) {
                imageView_->resetOrientation(layers);
                refreshRegions();
                notifyShownSettings();
            });
    connect(layerPanel_, &ui::LayerPanel::layerActivated, this, [this](std::size_t layer) {
        // A file target's layer: that entry on its own (as Ctrl+M would).
        // Any other mosaic: that layer alone.
        const auto& layers = imageView_->frame().layers();
        if (layer >= layers.size()) return;
        const fv::Layer& l = layers[layer];
        if (const remote::Target* t = shownFileTarget(); t && !t->fileHdu && !l.source.path.empty() && l.source.hdu >= 0)
            reloadFileTarget(QString::fromStdString(t->name), mosaicPaths(*t), l.source.hdu,
                             QFile::decodeName(QByteArray::fromStdString(l.source.path)));
        else if (multiLayer()) showOnlyLayers({layer});
    });

    // Targets: opened files and arrays shown from Python (docs/DESIGN.md §8).
    targetList_ = new QListWidget(this);
    targetList_->setToolTip(tr("Opened files and images sent from Python; click one to show it, "
                               "right-click to close it"));
    targetList_->setContextMenuPolicy(Qt::CustomContextMenu);
    targetDock_ = new QDockWidget(tr("Targets"), this);
    targetDock_->setObjectName(QStringLiteral("targetDock"));
    targetDock_->setWidget(targetList_);
    addDockWidget(Qt::LeftDockWidgetArea, targetDock_);
    targetDock_->hide();
    remote_ = new RemoteController(this);
    remote_->setCurrentViewSource([this] {
        ViewPane* pane = viewArea_ ? viewArea_->current() : nullptr;
        return pane ? pane->name() : QString();
    });
    remote_->setWindowView([this] { return currentView(); },
                           [this](const remote::ViewCommand& command) { applyView(command); });
    remote_->setFileOpener([this](const remote::OpenFileCommand& command) { return openFileForClient(command); });
    remote_->setViewsHandler([this](const remote::ViewsCommand& command) { return viewsRequest(command); });
    remote_->setWindowSettings([this](const std::string& target) { return windowSettingsState(target); },
                               [this](const std::string& target, const remote::FrameSettings& settings) {
                                   applyClientSettings(target, settings);
                               });
    // A mirrored server target's settings go back to its server.
    connect(remote_, &RemoteController::targetSettingsChanged, this,
            [this](const QString& name) {
                if (mirrors_.count(name)) qCDebug(lcMirror) << "settings of" << name << "changed in this viewer";
                pushMirrorSettings(name);
            },
            Qt::QueuedConnection);
    // A client's levels, stretch or colour map for a target not on screen
    // win over how the window last showed it.
    connect(remote_, &RemoteController::targetDisplaySet, this, [this](const QString& name) {
        const auto it = records_.find(targetKey(name.toStdString()));
        if (it == records_.end()) return;
        it->second.levels.reset();
        it->second.perLayerLevels.reset();
        it->second.stretch.reset();
        it->second.colorMap.reset();
        it->second.contrastBias.reset();
    });
    connect(targetList_, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { remote_->displayTarget(item->data(Qt::UserRole).toString()); });
    connect(targetList_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = targetList_->itemAt(pos);
        if (!item) return;
        QMenu menu(this);
        {
            const QString name = item->data(Qt::UserRole).toString();
            if (const remote::Target* t = remote_->store().find(name.toStdString()); t && !t->expression.empty()) {
                QAction* follow = menu.addAction(tr("Recompute When Inputs Change"));
                follow->setCheckable(true);
                follow->setChecked(t->recompute);
                connect(follow, &QAction::toggled, this, [this, name](bool on) {
                    try {
                        remote_->setRecompute(name, on);
                    } catch (const std::exception& e) {
                        statusBar()->showMessage(QString::fromUtf8(e.what()), 6000);
                    }
                });
                menu.addAction(tr("Recompute Now"), this, [this, name] {
                    try {
                        remote_->recomputeNow(name);
                    } catch (const std::exception& e) {
                        statusBar()->showMessage(QString::fromUtf8(e.what()), 6000);
                    }
                });
                menu.addAction(tr("Edit in Image Math"), this, [this, name] {
                    const remote::Target* r = remote_->store().find(name.toStdString());
                    if (!r) return;
                    std::map<QString, QString> bindings;
                    for (const auto& [label, bound] : r->bindings)
                        bindings[QString::fromStdString(label)] = QString::fromStdString(bound);
                    imageMathDock_->show();
                    imageMathDock_->raise();
                    imageMathPanel_->load(QString::fromStdString(r->expression), bindings, name, r->float64,
                                          r->recompute);
                });
                menu.addSeparator();
            }
            menu.addAction(tr("Show in New View"), this, [this, name] { showInNewView(name); });
            menu.addAction(tr("Rename…"), this, [this, name] { renameTargetInteractive(name); });
            menu.addAction(tr("Close Target"), this, [this, name] { remote_->closeTarget(name); });
        }
        menu.exec(targetList_->viewport()->mapToGlobal(pos));
    });
    connect(remote_, &RemoteController::displayedTargetChanged, this, &MainWindow::showRemoteTarget);
    connect(remote_, &RemoteController::displayedSettingsChanged, this, [this] {
        if (const remote::Target* t = remote_->displayedTarget()) applyRemoteDisplay(t->display);
    });
    connect(remote_, &RemoteController::displayedRegionsChanged, this, &MainWindow::showRemoteRegions);
    connect(remote_, &RemoteController::displayedTargetClosed, this, &MainWindow::closeRemoteTarget);
    connect(remote_, &RemoteController::targetsChanged, this, &MainWindow::updateTargetList);
    connect(remote_, &RemoteController::targetRenamed, this, &MainWindow::targetRenamed);
    connect(remote_, &RemoteController::targetDataChanged, this, &MainWindow::updateOtherViews);

    // Servers whose data is pulled as it is viewed.
    serverPanel_ = new ServerPanel(this);
    serverDock_ = new QDockWidget(tr("Servers"), this);
    serverDock_->setObjectName(QStringLiteral("serverDock"));
    serverDock_->setWidget(serverPanel_);
    addDockWidget(Qt::LeftDockWidgetArea, serverDock_);
    serverDock_->hide();
    connect(serverPanel_, &ServerPanel::targetActivated, this, &MainWindow::openServerTarget);
    connect(serverPanel_, &ServerPanel::serverTargetChanged, this, &MainWindow::serverTargetChanged);
    connect(serverPanel_, &ServerPanel::disconnecting, this, &MainWindow::closeMirrors);
    connect(serverPanel_, &ServerPanel::serverReconnected, this, &MainWindow::serverReconnected);

    // ROIs: drawn on the canvas, stored with the shown target or file, listed
    // with statistics in the ROIs dock.
    roiPanel_ = new ui::RoiPanel(this);
    roiStatsTask_ = new ui::LatestTask(this);
    roiDock_ = new QDockWidget(tr("ROIs"), this);
    roiDock_->setObjectName(QStringLiteral("roiDock"));
    roiDock_->setWidget(roiPanel_);
    addDockWidget(Qt::BottomDockWidgetArea, roiDock_);
    roiDock_->hide();

    // Image Math: expressions over targets, run into new targets.
    ImageMathPanel::Host mathHost;
    mathHost.resolver = [this] { return remote_->mathResolver(); };
    mathHost.images = [this] {
        std::vector<ui::ExpressionEdit::Name> names;
        for (const remote::Target& t : remote_->store().all()) {
            const auto& layers = t.frame.layers();
            QString detail = tr("target");
            if (!layers.empty()) {
                const Layer& l = layers.front();
                detail = layers.size() > 1 ? tr("target, %1 layers").arg(layers.size())
                                           : tr("target, %1 × %2").arg(l.width()).arg(l.height());
            }
            names.push_back({QString::fromStdString(t.name), detail});
        }
        return names;
    };
    mathHost.freeName = [this](const QString& base) { return remote_->freeName(base); };
    mathHost.start = [this](const remote::MathCommand& cmd, ImageMathPanel::Host::Done done) {
        remote_->startMath(cmd, std::move(done));
    };
    imageMathPanel_ = new ImageMathPanel(std::move(mathHost), this);
    imageMathDock_ = new QDockWidget(tr("Image Math"), this);
    imageMathDock_->setObjectName(QStringLiteral("imageMathDock"));
    imageMathDock_->setWidget(imageMathPanel_);
    addDockWidget(Qt::BottomDockWidgetArea, imageMathDock_);
    imageMathDock_->hide();
    connect(imageMathDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) imageMathPanel_->focusExpression();
    });
    connect(roiPanel_, &ui::RoiPanel::roiSelected, this,
            [this](const QString& name) { imageView_->canvas()->selectRoi(name); });
    connect(roiPanel_, &ui::RoiPanel::deleteRequested, this, &MainWindow::removeRois);
    connect(roiPanel_, &ui::RoiPanel::deleteAllRequested, this, [this] { removeRois(QString()); });
    connect(roiPanel_, &ui::RoiPanel::copyToAllRequested, this, &MainWindow::copyRoisToAll);
    connect(roiPanel_, &ui::RoiPanel::renameRequested, this, &MainWindow::renameRoi);
    connect(roiPanel_, &ui::RoiPanel::levelsRequested, this,
            [this](const QString& name) { setLevelsFromRoi(name, ui::HistogramLUTWidget::autoMethod()); });
    connect(roiPanel_, &ui::RoiPanel::colorRequested, this, &MainWindow::setRoiColor);
    connect(roiPanel_, &ui::RoiPanel::styleRequested, this, &MainWindow::setRoiStyle);

    statusBar()->addPermanentWidget(createNavigationSelector());
    remoteStatus_ = new QLabel(this);
    statusBar()->addPermanentWidget(remoteStatus_);
    pixelInfo_ = new QLabel(this);
    statusBar()->addPermanentWidget(pixelInfo_);
    connectView(imageView_);
    connect(viewArea_, &ViewArea::currentChanged, this, &MainWindow::viewSwitched);
    connect(viewArea_, &ViewArea::closeRequested, this, &MainWindow::closeView);
    connect(viewArea_, &ViewArea::viewsChanged, this, [this] {
        if (remote_) updateTargetList();   // view names in the list
    });
    // The current view's caption says what it shows, as the title does.
    connect(this, &QWidget::windowTitleChanged, this, [this](const QString& title) {
        static const QString suffix = QStringLiteral(" — FVoyager");
        if (ViewPane* pane = viewArea_->current())
            pane->setTitle(title.endsWith(suffix) ? title.chopped(suffix.size()) : QString());
    });
    viewArea_->setWindowActions([this] {
        QList<QAction*> all;
        const std::function<void(QMenu*)> collect = [&](QMenu* menu) {
            for (QAction* a : menu->actions()) {
                if (a->menu()) collect(a->menu());
                else if (!a->isSeparator()) all.append(a);
            }
        };
        for (QAction* a : menuBar()->actions())
            if (a->menu()) collect(a->menu());
        return all;
    });

    settings_ = AppSettings::load();
    viewMemory_.emplace(fv::ViewMemory::defaultDirectory());
    // One's own colour maps: read now, and again when their folder changes
    // (a map saved, or files added, edited or removed by hand).
    {
        std::error_code ec;
        std::filesystem::create_directories(fv::ColorMapLibrary::defaultDirectory(), ec);
        colorMapWatcher_ = new QFileSystemWatcher(this);
        colorMapReload_ = new QTimer(this);
        colorMapReload_->setSingleShot(true);
        colorMapReload_->setInterval(300);
        connect(colorMapWatcher_, &QFileSystemWatcher::directoryChanged, colorMapReload_, qOverload<>(&QTimer::start));
        connect(colorMapWatcher_, &QFileSystemWatcher::fileChanged, colorMapReload_, qOverload<>(&QTimer::start));
        connect(colorMapReload_, &QTimer::timeout, this, &MainWindow::reloadColorMaps);
        reloadColorMaps();
    }
    // Instrument profiles: read now, and again when the user's change.
    {
        std::error_code ec;
        std::filesystem::create_directories(fv::ProfileLibrary::userDirectory(), ec);
        profileWatcher_ = new QFileSystemWatcher(this);
        profileReload_ = new QTimer(this);
        profileReload_->setSingleShot(true);
        profileReload_->setInterval(300);
        connect(profileWatcher_, &QFileSystemWatcher::directoryChanged, profileReload_, qOverload<>(&QTimer::start));
        connect(profileWatcher_, &QFileSystemWatcher::fileChanged, profileReload_, qOverload<>(&QTimer::start));
        connect(profileReload_, &QTimer::timeout, this, [this] { reloadProfiles(/*relayout=*/true); });
        reloadProfiles(/*relayout=*/false);
    }
    QTimer::singleShot(0, this, [this] { viewMemory_->prune(); });
    applySettings();
    setupDocks();
    createMenus();
    loadPlugins();
    statusBar()->showMessage(tr("Ready"));
    resize(1280, 860);
    if (const QByteArray geometry = QSettings().value(QStringLiteral("window/geometry")).toByteArray();
        !geometry.isEmpty())
        restoreGeometry(geometry);   // before show(), so the window opens where it was
    // The layout to reset to: as laid out once the window is up; then the
    // one saved last time.
    QTimer::singleShot(0, this, [this] {
        defaultLayout_ = saveState();
        restoreWindowLayout();
    });
}

namespace {
// Bumped when the docks change so much that an old saved layout would be
// wrong; restoreState() then refuses it and the default stays.
constexpr int kLayoutVersion = 1;
}

void MainWindow::restoreWindowLayout() {
    const QByteArray state = QSettings().value(QStringLiteral("window/state")).toByteArray();
    if (!state.isEmpty()) restoreState(state, kLayoutVersion);
    layoutReady_ = true;
    if (settings_.foldPanels) dockAreas_->foldAll();   // the image gets the room; a tab click unfolds
}

void MainWindow::saveWindowLayout() {
    if (!layoutReady_) return;
    dockAreas_->expandAll();   // folded areas would come back as thin strips
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("window/state"), saveState(kLayoutVersion));
}

void MainWindow::setupDocks() {
    // Left: one group of tabs along the edge; bottom: header and ROIs
    // (plugins join them, loadPlugins). Hidden docks keep their place in
    // the group and come back to it when shown.
    setTabPosition(Qt::LeftDockWidgetArea, QTabWidget::West);
    setTabPosition(Qt::RightDockWidgetArea, QTabWidget::East);
    for (QDockWidget* d : {layerDock_, regionDock_, targetDock_, serverDock_}) tabifyDockWidget(hduDock_, d);
    tabifyDockWidget(headerDock_, roiDock_);
    tabifyDockWidget(roiDock_, imageMathDock_);
    dockAreas_ = new DockAreas(this);
    for (QDockWidget* d :
         {headerDock_, hduDock_, regionDock_, layerDock_, targetDock_, serverDock_, roiDock_, imageMathDock_})
        dockAreas_->watch(d);
}

void MainWindow::addPanelsMenu(QMenu* view) {
    QMenu* panels = panelsMenu_ = view->addMenu(tr("Pa&nels"));
    panels->setToolTipsVisible(true);
    // A titled section per group, shown once a panel joins it; entries go
    // in before the next section (addPanelEntry).
    for (const QString& title : {tr("Image"), tr("Regions"), tr("Data"), tr("Analysis"), tr("Devices")}) {
        QAction* section = panels->addSection(title);
        section->setVisible(false);
        panelSections_.push_back(section);
    }
    panelSections_.push_back(panels->addSeparator());   // the end of the last group
    const std::pair<Qt::DockWidgetArea, QString> areas[] = {{Qt::LeftDockWidgetArea, tr("Collapse &Left Panels")},
                                                             {Qt::BottomDockWidgetArea, tr("Collapse &Bottom Panels")},
                                                             {Qt::RightDockWidgetArea, tr("Collapse &Right Panels")}};
    QAction* all = panels->addAction(tr("&Collapse All Panels"));
    all->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    all->setToolTip(tr("Fold every dock area down to its tabs for a large image; again to unfold.\n"
                       "Clicking the current tab of a dock area folds or unfolds that area alone."));
    connect(all, &QAction::triggered, this, [this] {
        const Qt::DockWidgetArea every[] = {Qt::LeftDockWidgetArea, Qt::RightDockWidgetArea, Qt::TopDockWidgetArea,
                                            Qt::BottomDockWidgetArea};
        bool anyOpen = false;
        for (Qt::DockWidgetArea a : every) {
            if (dockAreas_->collapsed(a)) continue;
            dockAreas_->setCollapsed(a, true);
            anyOpen = anyOpen || dockAreas_->collapsed(a);
        }
        if (!anyOpen) dockAreas_->expandAll();   // all were folded: unfold
    });
    panels->addSeparator();
    for (const auto& entry : areas) {
        const Qt::DockWidgetArea area = entry.first;
        QAction* action = panels->addAction(entry.second);
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, area](bool on) {
            dockAreas_->setCollapsed(area, on);
            if (on && !dockAreas_->collapsed(area))
                statusBar()->showMessage(tr("No panel is open there."), 4000);
        });
        connect(dockAreas_, &DockAreas::collapsedChanged, action, [action, area](Qt::DockWidgetArea changed, bool on) {
            if (changed == area) action->setChecked(on);
        });
        connect(panels, &QMenu::aboutToShow, action, [this, action, area] { action->setChecked(dockAreas_->collapsed(area)); });
    }
    panels->addSeparator();
    QAction* reset = panels->addAction(tr("&Reset Panel Layout"), this, &MainWindow::resetPanelLayout);
    reset->setToolTip(tr("Put every panel back where it starts (docked, tabbed by side); open panels stay open"));
}

void MainWindow::addPanelEntry(QAction* toggle, ui::PanelGroup group) {
    const auto index = static_cast<std::size_t>(group);
    panelSections_[index]->setVisible(true);
    panelsMenu_->insertAction(panelSections_[index + 1], toggle);
}

void MainWindow::resetPanelLayout() {
    if (defaultLayout_.isEmpty()) return;
    dockAreas_->expandAll();
    std::vector<QDockWidget*> open;
    for (QDockWidget* d : findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly))
        if (d->toggleViewAction()->isChecked()) open.push_back(d);
    restoreState(defaultLayout_);   // all docks hidden, as at start-up
    for (QDockWidget* d : open) d->show();
    if (settings_.foldPanels) QTimer::singleShot(0, this, [this] { dockAreas_->foldAll(); });
    statusBar()->showMessage(tr("Panels reset to their default places."), 4000);
}

MainWindow::~MainWindow() {
    for (auto& [id, cancelled] : runningCancels_) *cancelled = true;   // the load pool waits for them
    rememberAll();   // while the view is still there to record
    saveWindowLayout();   // plugin docks still exist, so they keep their places
    // Before the widgets plugins added go away.
    if (pluginManager_) pluginManager_->shutdown();
}

const std::vector<ui::PluginInfo>& MainWindow::plugins() const {
    static const std::vector<ui::PluginInfo> none;
    return pluginManager_ ? pluginManager_->plugins() : none;
}

std::optional<ui::PluginHost::TargetView> MainWindow::targetView(const std::string& name) const {
    const remote::Target* t = remote_->store().find(name);
    if (!t || t->frame.empty()) return std::nullopt;
    ui::PluginHost::TargetView out;
    out.rois = t->rois;
    out.revision = t->revision;
    const ui::ImageView* view = nullptr;   // one that shows it: the current one before others
    if (t == remote_->displayedTarget()) view = imageView_;
    else
        for (const auto& [pane, state] : viewStates_)
            if (state.target == name) {
                view = pane->imageView();
                break;
            }
    if (view && !view->frame().empty()) {
        out.frame = view->frame();
        out.plane = view->plane();
        return out;
    }
    out.frame = remote::TargetStore::frameAsShown(*t);
    const auto record = records_.find(targetKey(name));
    if (record == records_.end()) return out;
    if (record->second.visible)
        for (std::size_t i = 0; i < out.frame.layers().size(); ++i) {
            fv::Layer& layer = out.frame.layers()[i];
            const auto it = record->second.visible->find(fv::turnKey(layer, i));
            if (it != record->second.visible->end()) layer.visible = it->second;
        }
    const std::size_t planes = std::max<std::size_t>(out.frame.planeCount(), 1);
    out.plane = std::min(record->second.plane.value_or(0), planes - 1);
    return out;
}

void MainWindow::loadPlugins() {
    ui::PluginHost::Backend backend;
    backend.addDock = [this](QDockWidget* dock, Qt::DockWidgetArea area, ui::PanelGroup group) {
        addDockWidget(area, dock);
        if (area == Qt::BottomDockWidgetArea) tabifyDockWidget(roiDock_, dock);
        else if (area == Qt::LeftDockWidgetArea) tabifyDockWidget(hduDock_, dock);
        dockAreas_->watch(dock);
        addPanelEntry(dock->toggleViewAction(), group);
    };
    backend.addToolAction = [this](QAction* action) {
        toolsMenu_->addAction(action);
        toolsBar_->addAction(action);
    };
    backend.rois = [this] { return remote_->currentRois(); };
    backend.setRoiColor = [this](const QString& name, const QColor& color) { setRoiColor(name, color); };
    backend.otherViews = [this] {
        std::vector<std::pair<ui::ImageView*, QString>> out;
        for (const auto& [pane, state] : viewStates_)
            out.emplace_back(pane->imageView(), QString::fromStdString(state.target));
        return out;
    };
    backend.shownTarget = [this] {
        const remote::Target* t = remote_->displayedTarget();
        return t ? QString::fromStdString(t->name) : QString();
    };
    backend.targets = [this] {
        std::vector<QString> out;
        for (const remote::Target& t : remote_->store().all())
            if (!t.frame.empty()) out.push_back(QString::fromStdString(t.name));
        return out;
    };
    backend.target = [this](const QString& name) { return targetView(name.toStdString()); };
    backend.setPluginRegions = [this](const QString& owner, std::vector<fv::Region> regions) {
        if (regions.empty()) pluginRegions_.erase(owner);
        else pluginRegions_[owner] = std::move(regions);
        refreshRegions();
    };
    backend.pluginRegions = [this] {
        std::vector<fv::Region> all;
        for (const auto& [owner, regions] : pluginRegions_) all.insert(all.end(), regions.begin(), regions.end());
        return all;
    };
    backend.displayName = [this] { return shownName(); };
    backend.showTarget = [this](remote::ShowCommand command) { remote_->showTarget(std::move(command)); };
    backend.setTargetDisplay = [this](const remote::DisplayCommand& command) { remote_->setTargetDisplay(command); };
    backend.displayTarget = [this](const QString& name) { remote_->displayTarget(name); };
    backend.closeTarget = [this](const QString& name) { remote_->closeTarget(name); };
    backend.hasTarget = [this](const QString& name) { return remote_->store().find(name.toStdString()) != nullptr; };
    backend.file = [this] { return pluginFile(); };
    backend.selectedEntry = [this] { return shownFileTarget() ? selectedHdu_ : -1; };
    backend.memoryEntry = [this] {
        if (!settings_.rememberFiles) return QString();
        const auto slot = shownMemory(/*suffixed=*/true);   // a plugin's target made from an entry: "<entry>/<target>"
        return slot ? QString::fromStdString(slot->entry) : QString();
    };
    backend.setTargetMemory = [this](const QString& target, bool ofShown) {
        const auto slot = ofShown ? shownMemory(/*suffixed=*/false) : std::nullopt;
        if (!slot) targetMemory_.erase(target.toStdString());
        else targetMemory_[target.toStdString()] = *slot;
    };
    backend.pluginMemory = [this](const QString& id) {
        const auto slot = shownMemory(/*suffixed=*/false);
        if (!slot) return QJsonObject();
        const auto& plugins = fileState(slot->path).plugins;
        const auto it = plugins.find(id.toStdString());
        return it != plugins.end() ? it->second : QJsonObject();
    };
    backend.setPluginMemory = [this](const QString& id, const QJsonObject& values) {
        const auto slot = shownMemory(/*suffixed=*/false);
        if (!slot) return;
        auto& plugins = fileState(slot->path).plugins;
        if (values.isEmpty()) plugins.erase(id.toStdString());
        else plugins[id.toStdString()] = values;
    };
    backend.memoryFileChanged = [this] {
        const auto slot = shownMemory(/*suffixed=*/false);
        return slot && fileState(slot->path).changed;
    };
    pluginHost_ = new ui::PluginHost(imageView_, std::move(backend), this);
    // After the window's own connections: the views are up to date then.
    connect(remote_, &RemoteController::targetsChanged, pluginHost_, &ui::PluginHost::notifyTargetsChanged);
    connect(remote_, &RemoteController::targetSettingsChanged, pluginHost_, &ui::PluginHost::notifyTargetsChanged);
    connect(remote_, &RemoteController::targetRenamed, pluginHost_, &ui::PluginHost::notifyTargetRenamed);
    pluginManager_ = std::make_unique<ui::PluginManager>(*pluginHost_);
    pluginManager_->loadAll(ui::PluginManager::defaultSearchPaths());
    // Python: viewer.call_plugin(...), viewer.histogram(...).
    remote_->setPluginHandler([this](const std::string& plugin, const std::string& method, const std::string& params) {
        return pluginHost_->callRemote(plugin, method, params);
    });
    // Python: viewer.export_image(...).
    pluginHost_->addRemoteMethod(QStringLiteral("canvas"), QStringLiteral("export"), [this](const QJsonObject& params) {
        return remoteExport(*imageView_, params, remoteExporting_);
    });
    // Python: viewer.load_regions(...), viewer.save_regions(...).
    pluginHost_->addRemoteMethod(QStringLiteral("regions"), QStringLiteral("import_ds9"),
                                 [this](const QJsonObject& params) { return remoteImportRegions(params); });
    pluginHost_->addRemoteMethod(QStringLiteral("regions"), QStringLiteral("export_ds9"),
                                 [this](const QJsonObject& params) { return remoteExportRegions(params); });
}

void MainWindow::showPlugins() {
    QString text;
    if (plugins().empty()) text = tr("<p>No plugins were found.</p>");
    for (const ui::PluginInfo& p : plugins()) {
        text += QStringLiteral("<p><b>%1</b> %2<br>%3<br><small>%4</small>")
                    .arg(p.name.toHtmlEscaped(), p.version.toHtmlEscaped(), p.description.toHtmlEscaped(),
                         QDir::toNativeSeparators(p.path).toHtmlEscaped());
        if (!p.loaded) text += tr("<br><font color=\"#c00\">Not loaded: %1</font>").arg(p.error.toHtmlEscaped());
        text += QStringLiteral("</p>");
    }
    QStringList dirs;
    for (const QString& d : ui::PluginManager::defaultSearchPaths()) dirs << QDir::toNativeSeparators(d).toHtmlEscaped();
    text += tr("<p><small>Searched: %1. Set FV_PLUGIN_PATH to add directories.</small></p>")
                .arg(dirs.isEmpty() ? tr("(no plugin directory found)") : dirs.join(QStringLiteral(", ")));
    QMessageBox box(QMessageBox::Information, tr("Plugins"), text, QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.exec();
}

QString MainWindow::shownName() const {
    if (const remote::Target* t = remote_->displayedTarget()) return QString::fromStdString(t->name);
    return {};
}

QWidget* MainWindow::createNavigationSelector() {
    auto* box = new QWidget(this);
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 12, 0);
    layout->addWidget(new QLabel(tr("Right drag:"), box));

    // What the right button does; left-drag pans and the wheel zooms in every mode.
    struct Choice {
        ui::NavigationMode mode;
        const char* key;   // saved in canvas/rightDrag
        QString label;
        QString tip;
    };
    const Choice choices[] = {
        {ui::NavigationMode::WheelZoom, "none", tr("Nothing"),
         tr("The right button does nothing on the image. Left-drag pans, the wheel zooms, double-click fits.")},
        {ui::NavigationMode::RightDragZoom, "zoom", tr("Zoom"),
         tr("Right-drag zooms about the press point: right or up zooms in, left or down out.")},
        {ui::NavigationMode::RightDragContrast, "contrast", tr("Contrast/bias"),
         tr("Right-drag changes the colour map's contrast and bias, as in ds9: left/right moves the colours along "
            "the values, up/down squeezes or widens them; the levels stay. Shift: finer. Esc puts them back; a "
            "right double-click resets them.")},
        {ui::NavigationMode::RightDragLevels, "levels", tr("Window/level"),
         tr("Right-drag changes the levels with the same gesture: left/right moves them, up/down narrows or "
            "widens them, evenly in the stretch. Shift: finer. Esc puts them back; a right double-click sets auto "
            "levels. With per-layer levels, the layer pressed on changes (all of them, pressed outside every "
            "layer).")},
    };
    // One mode for every view: the combo sets them all, and a view whose
    // mode changes (a plugin, a key) sets the others (connectView).
    auto* combo = navigationCombo_ = new QComboBox(box);
    combo->setToolTip(tr("What dragging the image with the right mouse button does"));
    const QString saved = QSettings().value(QStringLiteral("canvas/rightDrag"), QStringLiteral("none")).toString();
    for (const Choice& c : choices) {
        combo->addItem(c.label, static_cast<int>(c.mode));
        combo->setItemData(combo->count() - 1, c.tip, Qt::ToolTipRole);
        if (saved == QLatin1String(c.key)) combo->setCurrentIndex(combo->count() - 1);
    }
    connect(combo, &QComboBox::activated, this, [this, combo](int index) {
        const auto mode = static_cast<ui::NavigationMode>(combo->itemData(index).toInt());
        for (ViewPane* pane : viewArea_->views()) pane->imageView()->canvas()->setNavigationMode(mode);
    });
    layout->addWidget(combo);

    // Box zoom: a one-shot tool beside the modes, so panning stays as it was.
    boxZoomAction_ = new QAction(tr("&Box Zoom"), this);
    boxZoomAction_->setCheckable(true);
    boxZoomAction_->setShortcut(QKeySequence(Qt::Key_Z));
    boxZoomAction_->setToolTip(tr("Box zoom (Z): drag a box on the image to zoom into it, or click to zoom in "
                                  "2×; then dragging pans again. Esc cancels."));
    connect(boxZoomAction_, &QAction::toggled, this, [this](bool on) { imageView_->canvas()->setBoxZoomTool(on); });
    auto* boxButton = new QToolButton(box);
    boxButton->setDefaultAction(boxZoomAction_);
    boxButton->setText(tr("Box zoom"));
    boxButton->setAutoRaise(true);
    layout->addSpacing(8);
    layout->addWidget(boxButton);
    return box;
}

void MainWindow::reportBoxLevels(bool applied, bool coarse) {
    const QString method = ui::HistogramLUTWidget::describe(ui::HistogramLUTWidget::autoMethod());
    if (!applied)
        statusBar()->showMessage(tr("The box covers no valid pixels."), 4000);
    else if (coarse)
        statusBar()->showMessage(tr("Levels from the box (%1), from the overview: zoom in and set them again "
                                    "for full resolution.").arg(method), 6000);
    else
        statusBar()->showMessage(tr("Levels from the box (%1).").arg(method), 6000);
}

void MainWindow::createMenus() {
    // File: opening and saving; Image: what is shown; Region: ROIs and
    // region files; Tools: canvas tools, Image Math and plugins' tools;
    // View: zoom, axes, Keep View and the panels (docs/DESIGN.md §5, Menus).
    QMenu* file = menuBar()->addMenu(tr("&File"));
    QAction* open = file->addAction(tr("&Open…"), this, [this] { showOpenDialog(false); });
    open->setShortcut(QKeySequence::Open);
    QAction* openMosaic = file->addAction(tr("Open &Mosaic…"), this, [this] { showOpenDialog(true); });
    openMosaic->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    openMosaic->setToolTip(tr("Open one or more files with all their image HDUs placed as one mosaic"));
    addFilesAction_ = file->addAction(tr("&Add Files as Layers…"), this, &MainWindow::addFilesAsLayers);
    addFilesAction_->setToolTip(tr("Add other files' image HDUs to the mosaic of the file shown"));
    exposureAction_ = file->addAction(tr("Open Whole &Exposure"), this, &MainWindow::openWholeExposure);
    exposureAction_->setToolTip(tr("Show the file shown with the other files of its exposure, as its profile's "
                                   "[group] finds them in the same folder"));
    QAction* openTargets = file->addAction(tr("Open as Ta&rgets…"), this, &MainWindow::openAsTargets);
    openTargets->setToolTip(tr("Open one or more files, each as its own target (all of a file's images as a mosaic), "
                                 "keeping what is open"));
    file->addSeparator();
    QAction* connectServer = file->addAction(tr("Connect to &Server…"), this, [this] {
        serverDock_->show();
        serverPanel_->connectToServer();
    });
    connectServer->setToolTip(tr("Browse images held by fvoyager-server or a viewer on this or another computer "
                                 "(over SSH); tiles are fetched as you view them"));
    file->addSeparator();
    QMenu* exportMenu = file->addMenu(tr("E&xport"));
    exportMenu->setToolTipsVisible(true);
    QAction* exportImage = exportMenu->addAction(tr("&Image…"), this, [this] {
        ExportImageDialog dialog(*imageView_, lastDirectory_, this);
        if (dialog.exec() == QDialog::Accepted) lastDirectory_ = dialog.directory();
    });
    exportImage->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    exportImage->setToolTip(tr("Save the image as shown (PNG, JPEG, TIFF, PDF…), drawn again at any size"));
    QAction* copyImage = exportMenu->addAction(tr("&Copy Image"), this, [this] {
        if (auto image = ExportImageDialog::renderVisible(*imageView_->canvas(), this))
            QApplication::clipboard()->setImage(*image);
    });
    copyImage->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    copyImage->setToolTip(tr("Copy the visible area, as shown, to the clipboard"));
    file->addSeparator();
    QAction* settings = file->addAction(tr("&Settings…"), this, &MainWindow::showSettings);
    settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    settings->setMenuRole(QAction::PreferencesRole);
    file->addSeparator();
    QAction* quit = file->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);


    QMenu* view = viewMenu_ = menuBar()->addMenu(tr("&View"));
    view->setToolTipsVisible(true);
    QAction* fit = view->addAction(tr("Zoom to &Fit"), this, [this] { imageView_->canvas()->zoomToFit(); });
    fit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    view->addSeparator();
    QMenu* axes = view->addMenu(tr("&Axes"));
    axes->setToolTipsVisible(true);
    auto* axesGroup = new QActionGroup(axes);
    QAction* worldAxes = axes->addAction(tr("&World Coordinates"));
    worldAxes->setToolTip(tr("Label the axes in world units (e.g. mm) when the world coordinates run along them;\n"
                             "otherwise, and for sky coordinates, they stay in pixels"));
    QAction* pixelAxes = axes->addAction(tr("&Pixels"));
    for (QAction* a : {worldAxes, pixelAxes}) {
        a->setCheckable(true);
        axesGroup->addAction(a);
    }
    const bool world = QSettings().value(QStringLiteral("view/worldAxes"), true).toBool();
    (world ? worldAxes : pixelAxes)->setChecked(true);
    imageView_->setWorldAxes(world);   // new views read the setting (initView)
    connect(worldAxes, &QAction::toggled, this, [this](bool on) {
        for (ViewPane* pane : viewArea_->views()) pane->imageView()->setWorldAxes(on);
        QSettings().setValue(QStringLiteral("view/worldAxes"), on);
    });
    view->addSeparator();
    keepViewAction_ = view->addAction(tr("&Keep View"));
    keepViewAction_->setCheckable(true);
    keepViewAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    keepViewAction_->setToolTip(tr("Keep the view, levels, trims and the other parts chosen in Keep View Parts "
                                   "when moving to another HDU or target (Ctrl+K)"));
    connect(keepViewAction_, &QAction::toggled, this, &MainWindow::setKeepView);
    QMenu* keepMenu = view->addMenu(tr("Keep View &Parts"));
    keepMenu->setToolTipsVisible(true);
    for (fv::KeepPart part : fv::keepParts()) {
        QAction* a = keepMenu->addAction(keepPartMenuText(part));
        a->setCheckable(true);
        connect(a, &QAction::toggled, this, [this, part](bool on) {
            const unsigned bit = static_cast<unsigned>(part);
            setKeepParts(on ? keepParts_ | bit : keepParts_ & ~bit);
        });
        keepPartActions_.emplace_back(part, a);
    }
    keepMenu->addSeparator();
    keepMenu->addAction(tr("&All"), this, [this] { setKeepParts(fv::kAllKeepParts); });
    keepMenu->addAction(tr("&None"), this, [this] { setKeepParts(0); });
    {
        const QSettings saved;
        setKeepParts(saved.value(QStringLiteral("view/keepParts"), fv::kAllKeepParts).toUInt() & fv::kAllKeepParts);
        keepViewAction_->setChecked(saved.value(QStringLiteral("view/keep"), false).toBool());
    }
    view->addSeparator();
    addPanelsMenu(view);
    QAction* showHdus = hduDock_->toggleViewAction();
    showHdus->setText(tr("HDU &List"));
    showHdus->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    addPanelEntry(showHdus, ui::PanelGroup::Image);
    QAction* showLayers = layerDock_->toggleViewAction();
    showLayers->setText(tr("&Layers"));
    showLayers->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
    addPanelEntry(showLayers, ui::PanelGroup::Image);
    QAction* showRegions = regionDock_->toggleViewAction();
    showRegions->setText(tr("&Regions"));
    showRegions->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    addPanelEntry(showRegions, ui::PanelGroup::Regions);
    QAction* showRois = roiDock_->toggleViewAction();
    showRois->setText(tr("R&OIs"));
    showRois->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    addPanelEntry(showRois, ui::PanelGroup::Regions);
    addPanelEntry(imageMathDock_->toggleViewAction(), ui::PanelGroup::Data);
    QAction* showServers = serverDock_->toggleViewAction();
    showServers->setText(tr("&Servers"));
    addPanelEntry(showServers, ui::PanelGroup::Data);
    QAction* showTargets = targetDock_->toggleViewAction();
    showTargets->setText(tr("&Targets"));
    showTargets->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    addPanelEntry(showTargets, ui::PanelGroup::Data);
    QAction* showHeader = headerDock_->toggleViewAction();
    showHeader->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    addPanelEntry(showHeader, ui::PanelGroup::Image);
    QMenu* diagnostics = view->addMenu(tr("&Diagnostics"));
    diagnostics->setToolTipsVisible(true);
    QAction* showTiles = diagnostics->addAction(tr("Show Pyramid &Tiles"));
    showTiles->setCheckable(true);
    showTiles->setToolTip(tr("Outline the tiles drawn, labelled with their pyramid level (L0 = full resolution)"));
    connect(showTiles, &QAction::toggled, this, [this](bool on) {
        ui::ImageLayerItem::setShowTiles(on);
        for (ViewPane* pane : viewArea_->views()) pane->imageView()->canvas()->replot();
    });

    QMenu* image = menuBar()->addMenu(tr("&Image"));
    image->setToolTipsVisible(true);
    mosaicAction_ = image->addAction(tr("Show All HDUs as &Mosaic"));
    mosaicAction_->setCheckable(true);
    mosaicAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    connect(mosaicAction_, &QAction::triggered, this, &MainWindow::toggleMosaic);
    nextHduAction_ = image->addAction(tr("&Next Image HDU"), this, [this] { stepHdu(+1); });
    nextHduAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageDown));
    previousHduAction_ = image->addAction(tr("&Previous Image HDU"), this, [this] { stepHdu(-1); });
    previousHduAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageUp));
    QAction* swap = image->addAction(tr("S&wap with Previous"), this, &MainWindow::swapWithPrevious);
    swap->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    swap->setToolTip(tr("Show the HDU or target shown before; press again to blink between the two (Ctrl+B)"));
    image->addSeparator();
    QMenu* orientation = image->addMenu(tr("&Orientation"));
    orientation->setToolTipsVisible(true);
    orientation->setToolTip(tr("Flip or turn the image, or the layers selected in the Layers dock"));
    const auto addTurn = [this, orientation](const QString& text, fv::Orientation step) {
        orientation->addAction(text, this, [this, step] { orientLayers(orientationTargets(), step); });
    };
    addTurn(tr("Flip &Horizontally"), fv::Orientation::FlipHorizontal);
    addTurn(tr("Flip &Vertically"), fv::Orientation::FlipVertical);
    addTurn(tr("Rotate 90° &Left"), fv::Orientation::RotateLeft);
    addTurn(tr("Rotate 90° &Right"), fv::Orientation::RotateRight);
    orientation->addSeparator();
    orientation->addAction(tr("Re&set Orientation"), this, [this] {
        imageView_->resetOrientation(orientationTargets());
        refreshRegions();
        notifyShownSettings();
    });
    QAction* worldAction = image->addAction(tr("World &Coordinates…"), this, &MainWindow::editWorld);
    worldAction->setToolTip(tr("Choose the world coordinates (e.g. mm on the focal plane): from the header WCS or set by hand"));
    profileMenu_ = image->addMenu(tr("&Profile"));
    profileMenu_->setToolTipsVisible(true);
    connect(profileMenu_, &QMenu::aboutToShow, this, &MainWindow::fillProfileMenu);
    fillProfileMenu();
    image->addSeparator();
    addToTargetsAction_ = image->addAction(tr("&Duplicate Target"), this, &MainWindow::addShownToTargets);
    addToTargetsAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
    addToTargetsAction_->setToolTip(tr("A copy of what the target shows (this HDU of a file, say) as a new target, "
                                       "so it stays at hand while the original moves on"));

    QMenu* region = menuBar()->addMenu(tr("&Region"));
    region->setToolTipsVisible(true);
    roiToolAction_ = region->addAction(tr("Draw &ROI"));
    roiToolAction_->setCheckable(true);
    roiToolAction_->setShortcut(QKeySequence(Qt::Key_R));
    roiToolAction_->setToolTip(tr("Draw an ROI of the shape chosen in ROI Shape: drag on the image (R; or "
                                  "Shift+drag at any time). A circle is drawn from its centre, an ellipse by its "
                                  "bounding box. Drag edges, corners or handles to resize, the selected ROI to "
                                  "move it, Delete to remove it."));
    connect(roiToolAction_, &QAction::toggled, this, [this](bool on) { imageView_->canvas()->setRoiTool(on); });
    // The shape new ROIs are drawn as, remembered between runs. Choosing one
    // also turns the ROI tool on, ready to draw.
    QMenu* roiShapeMenu = region->addMenu(tr("ROI &Shape"));
    auto* roiShapeGroup = new QActionGroup(roiShapeMenu);
    const QString savedShape =
        QSettings().value(QStringLiteral("roi/shape"), QStringLiteral("rectangle")).toString();
    for (const fv::RegionShape shape : {fv::RegionShape::Rectangle, fv::RegionShape::Circle, fv::RegionShape::Ellipse}) {
        const QString key = QString::fromLatin1(fv::regionShapeName(shape));
        const QString label = shape == fv::RegionShape::Rectangle ? tr("&Rectangle")
                              : shape == fv::RegionShape::Circle  ? tr("&Circle")
                                                                  : tr("&Ellipse");
        QAction* action = roiShapeMenu->addAction(label);
        action->setCheckable(true);
        roiShapeGroup->addAction(action);
        if (key == savedShape) {
            action->setChecked(true);
            imageView_->canvas()->setRoiShape(shape);   // new views read the setting (initView)
        }
        connect(action, &QAction::triggered, this, [this, shape, key] {
            for (ViewPane* pane : viewArea_->views()) pane->imageView()->canvas()->setRoiShape(shape);
            QSettings().setValue(QStringLiteral("roi/shape"), key);
            roiToolAction_->setChecked(true);
        });
    }
    if (!roiShapeGroup->checkedAction()) roiShapeGroup->actions().front()->setChecked(true);
    region->addSeparator();
    QAction* importRegions = region->addAction(tr("&Import Regions…"), this, &MainWindow::importRegions);
    importRegions->setToolTip(tr("Add the regions of a ds9 region file (.reg) to the image shown"));
    QAction* exportRegions = region->addAction(tr("&Export Regions…"), this, &MainWindow::exportRegions);
    exportRegions->setToolTip(tr("Save the regions shown as a ds9 region file (.reg), in image pixels or in the "
                                 "header's sky coordinates"));
    QAction* removeAdded = region->addAction(tr("Remove Added Re&gions"), this, &MainWindow::removeAddedRegions);
    removeAdded->setToolTip(tr("Remove the regions imported from region files or added from Python"));

    QMenu* tools = toolsMenu_ = menuBar()->addMenu(tr("&Tools"));
    tools->setToolTipsVisible(true);
    tools->addAction(boxZoomAction_);
    boxLevelsAction_ = tools->addAction(tr("&Levels from Box"));
    boxLevelsAction_->setCheckable(true);
    boxLevelsAction_->setShortcut(QKeySequence(Qt::Key_B));
    boxLevelsAction_->setToolTip(tr("Levels from a box (B): drag a box on the image to set the levels from the "
                                    "pixels inside it, with the Auto method. Esc cancels."));
    connect(boxLevelsAction_, &QAction::toggled, this, [this](bool on) { imageView_->canvas()->setBoxLevelsTool(on); });
    QAction* showMath = imageMathDock_->toggleViewAction();
    showMath->setText(tr("Image &Math"));
    showMath->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    showMath->setToolTip(tr("Compute an expression over targets into a new target (Ctrl+Shift+M)"));
    tools->addAction(showMath);
    tools->addSeparator();   // plugins' tools follow
    QToolBar* toolsBar = toolsBar_ = addToolBar(tr("Tools"));
    toolsBar->setObjectName(QStringLiteral("toolsToolBar"));
    auto* roiButton = new QToolButton(toolsBar);   // click: draw; arrow: the shape
    roiButton->setDefaultAction(roiToolAction_);
    roiButton->setMenu(roiShapeMenu);
    roiButton->setPopupMode(QToolButton::MenuButtonPopup);
    toolsBar->addWidget(roiButton);
    toolsBar->addAction(keepViewAction_);


    createWindowMenu();
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&Plugins…"), this, &MainWindow::showPlugins);
    help->addAction(tr("&About FVoyager"), this, &MainWindow::showAbout);
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
    updateModeActions();
}

namespace {
/// `chosen` as the entry in `folder` that leads to it. Symlinks must stay as
/// chosen (e.g. git-annex): their names and folder are what profiles' [group]
/// globs and layer names go by, not their targets'. KDE's file dialog hands
/// back the target of a link, so when the path is not in the folder the user
/// was browsing, the link there that points to the same file is used.
QString linkInFolder(const QString& chosen, const QString& folder) {
    namespace fs = std::filesystem;
    if (folder.isEmpty() || QFileInfo(chosen).absolutePath() == QDir(folder).absolutePath()) return chosen;
    const fs::path target(QFile::encodeName(chosen).toStdString());
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(fs::path(QFile::encodeName(folder).toStdString()), error)) {
        std::error_code e;
        if (entry.is_symlink(e) && fs::equivalent(entry.path(), target, e))
            return QFile::decodeName(QByteArray::fromStdString(entry.path().string()));
    }
    return chosen;   // not found: as the dialog gave it
}
} // namespace

QStringList MainWindow::chooseImageFiles(const QString& caption, const QString& filters, bool several,
                                         bool* asTarget) {
    QFileDialog dialog(this, caption, lastDirectory_, filters);
    dialog.setAcceptMode(QFileDialog::AcceptOpen);
    dialog.setFileMode(several ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
    dialog.setOption(QFileDialog::DontResolveSymlinks);
    QCheckBox* targetBox = nullptr;
    if (asTarget) {
        // A choice in the dialog: the desktop's own dialogs take no extra
        // widgets, so this is Qt's.
        dialog.setOption(QFileDialog::DontUseNativeDialog);
        targetBox = new QCheckBox(tr("Open as a new target, keeping what is open"), &dialog);
        targetBox->setToolTip(tr("Checked: the file joins the Targets panel and is shown in the current view; "
                                 "the file shown there and other targets stay.\nUnchecked: it replaces the "
                                 "file shown in the current view."));
        targetBox->setChecked(QSettings().value(QStringLiteral("open/asTarget"), false).toBool());
        if (auto* grid = qobject_cast<QGridLayout*>(dialog.layout()))
            grid->addWidget(targetBox, grid->rowCount(), 0, 1, grid->columnCount());
        else if (dialog.layout())
            dialog.layout()->addWidget(targetBox);
    }
    if (dialog.exec() != QDialog::Accepted) return {};
    if (targetBox) {
        *asTarget = targetBox->isChecked();
        QSettings().setValue(QStringLiteral("open/asTarget"), *asTarget);
    }
    const QString folder = dialog.directory().absolutePath();
    QStringList paths;
    for (const QString& chosen : dialog.selectedFiles()) paths << linkInFolder(chosen, folder);
    return paths;
}

QString MainWindow::imageFileFilters() const {
    return tr("Images (*.fits *.fit *.fts *.fits.gz *.fit.gz *.fz *.fits.fz *.npy *.h5 *.hdf5 *.he5 *.nxs *.mat *.raw);;"
              "FITS files (*.fits *.fit *.fts *.fits.gz *.fit.gz *.fz *.fits.fz);;"
              "HDF5 files (*.h5 *.hdf5 *.he5 *.nxs);;"
              "MATLAB v7.3 files (*.mat);;"
              "NumPy arrays (*.npy);;"
              "Archon GUI frames (*.raw);;All files (*)");
}

void MainWindow::showOpenDialog(bool asMosaic) {
    const QString filters = imageFileFilters();
    bool asTarget = false;
    if (asMosaic) {
        const QStringList paths =
            chooseImageFiles(tr("Open files as one mosaic"), filters, /*several=*/true, &asTarget);
        if (!paths.isEmpty()) openFiles(paths, /*asMosaic=*/true, /*replace=*/!asTarget);
        return;
    }
    const QStringList paths = chooseImageFiles(tr("Open file"), filters, /*several=*/false, &asTarget);
    if (!paths.isEmpty()) openFiles(paths, /*asMosaic=*/false, /*replace=*/!asTarget);
}

void MainWindow::selectHdu(int hdu) {
    if (shownFileTarget()) selectFileTargetHdu(hdu);   // a file's entries
    else selectMirrorHdu(hdu);                          // a server file's entries
}

void MainWindow::toggleMosaic(bool mosaic) {
    if (const remote::Target* t = shownFileTarget()) {
        const QString name = QString::fromStdString(t->name);
        if (mosaic && t->fileHdu) {
            reloadFileTarget(name, mosaicPaths(*t), std::nullopt);
        } else if (!mosaic && !t->fileHdu && !imageView_->frame().empty()) {
            // One entry: the one shown before, else the layer shown alone, else the first.
            const auto& layers = imageView_->frame().layers();
            const fv::Layer& layer = layers[soleVisibleLayer().value_or(0)];
            QString file = QFile::decodeName(QByteArray::fromStdString(layer.source.path));
            int hdu = layer.source.hdu;
            if (!soleVisibleLayer() && previousEntry_ && previousEntry_->target == t->name && previousEntry_->hdu) {
                file = QFile::decodeName(QByteArray::fromStdString(previousEntry_->file));
                hdu = *previousEntry_->hdu;
            }
            if (file.isEmpty() || hdu < 0) {
                file = QFile::decodeName(QByteArray::fromStdString(t->file));
                const auto listing = fileListing(t->file);
                hdu = listing->mosaic.empty() ? -1 : listing->mosaic.front();
            }
            if (hdu >= 0) reloadFileTarget(name, mosaicPaths(*t), hdu, file);
        }
        updateModeActions();
        return;
    }
    const Mirror* m = displayedMirror();
    if (m && m->hdus && mosaic == m->hdu.has_value()) {
        const QString name = QString::fromStdString(remote_->displayedTarget()->name);
        // Back to one entry: the first of the mosaic.
        reopenMirror(name, mosaic ? std::nullopt : std::optional<int>(m->hdus->mosaic.front()));
    }
    updateModeActions();
}

void MainWindow::showLayerHeader(std::size_t layer) {
    const auto& layers = imageView_->frame().layers();
    if (!multiLayer() || layer >= layers.size() || !layers[layer].hasPixels()) return;
    header_->setMetadata(layers[layer].metadata());
    const fv::Layer& l = layers[layer];
    statusBar()->showMessage(tr("Header of %1 (%2)")
                                 .arg(QString::fromStdString(l.name),
                                      QString::fromStdString(l.remote && !l.document ? l.remote->displayName()
                                                                                       : l.source.displayName())),
                             5000);
}

void MainWindow::updateModeActions() {
    if (!mosaicAction_) return;   // menus not created yet
    if (const remote::Target* t = shownFileTarget()) {
        const auto listing = fileListing(t->file);
        const bool canMosaic = listing->mosaic.size() >= 2 || t->mosaicFiles.size() >= 2;
        mosaicAction_->setEnabled(canMosaic);
        mosaicAction_->setChecked(canMosaic && !t->fileHdu);
        const bool step = t->fileHdu.has_value() || stepsLayers();
        nextHduAction_->setEnabled(step);
        previousHduAction_->setEnabled(step);
        addFilesAction_->setEnabled(true);
        exposureAction_->setEnabled(true);
        addToTargetsAction_->setEnabled(!imageView_->frame().empty());   // a copy of what it shows
        return;
    }
    const Mirror* m = displayedMirror();
    const bool entries = m && m->hdus && !m->reopening;
    mosaicAction_->setEnabled(entries && m->hdus->mosaic.size() >= 2);
    mosaicAction_->setChecked(entries && m->hdus->mosaic.size() >= 2 && !m->hdu);
    const bool step = (entries && m->hdu.has_value()) || stepsLayers();
    nextHduAction_->setEnabled(step);
    previousHduAction_->setEnabled(step);
    addFilesAction_->setEnabled(false);
    exposureAction_->setEnabled(false);
    addToTargetsAction_->setEnabled(!m && remote_->displayedTarget() && !imageView_->frame().empty());
}

void MainWindow::stepHdu(int step) {
    if (stepsLayers()) {
        // One layer of a mosaic on its own: show the next or previous one.
        const std::size_t count = imageView_->frame().layers().size();
        const std::size_t layer = *soleVisibleLayer();
        if ((step < 0 && layer == 0) || (step > 0 && layer + 1 >= count)) return;
        const std::size_t next = step < 0 ? layer - 1 : layer + 1;
        const fv::Bounds from = imageView_->frame().layers()[layer].frameBounds();
        const fv::Bounds to = imageView_->frame().layers()[next].frameBounds();
        const QRectF view = imageView_->canvas()->viewRect();
        showOnlyLayers({next});   // fits the view to it
        layerPanel_->selectLayer(next);
        showLayerHeader(next);
        // Keep View: the same part of a same-sized layer, at the same zoom.
        if (keepView_ && fv::keeps(keepParts_, fv::KeepPart::View)) {
            const bool sameSize = from.valid && to.valid && from.xMax - from.xMin == to.xMax - to.xMin &&
                                  from.yMax - from.yMin == to.yMax - to.yMin;
            if (sameSize) imageView_->canvas()->setViewRect(view.translated(to.xMin - from.xMin, to.yMin - from.yMin));
            const QString name = QString::fromStdString(imageView_->frame().layers()[next].name);
            statusBar()->showMessage(sameSize ? tr("Showing layer %1 — kept view").arg(name)
                                              : tr("Showing layer %1 — view not kept (another size)").arg(name),
                                     5000);
        }
        return;
    }
    if (const remote::Target* t = shownFileTarget()) {
        // From the entry still loading, if any (keys pressed quickly).
        const auto pending = pendingEntry_.find(QString::fromStdString(t->name));
        const std::optional<int> from = pending != pendingEntry_.end() ? pending->second : t->fileHdu;
        if (!from) return;
        const int hdu = hduList_->nextImageHdu(*from, step);
        if (hdu >= 0 && hdu != *from) selectFileTargetHdu(hdu);
        return;
    }
    const Mirror* m = displayedMirror();
    if (!m || !m->hdus || !m->hdu || m->reopening) return;
    const int hdu = hduList_->nextImageHdu(*m->hdu, step);
    if (hdu >= 0 && hdu != *m->hdu) selectMirrorHdu(hdu);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    // KDE (Dolphin) puts symlinks' targets in text/uri-list and the URLs as
    // chosen in its own list: take those, so a link into a git-annex store
    // keeps its own name and folder ([group] globs and layer names go by them).
    const QMimeData* mime = event->mimeData();
    QList<QUrl> urls;
    const QString kdeList = QStringLiteral("application/x-kde4-urilist");
    if (mime->hasFormat(kdeList)) {
        for (const QByteArray& line : mime->data(kdeList).split('\n')) {
            const QByteArray l = line.trimmed();
            if (!l.isEmpty() && !l.startsWith('#')) urls << QUrl::fromEncoded(l);
        }
    }
    if (urls.isEmpty()) urls = mime->urls();
    QStringList paths;
    for (const QUrl& url : urls)
        if (url.isLocalFile()) paths << url.toLocalFile();
    if (paths.isEmpty()) return;
    // The setting says what a drop does; Ctrl does the other one.
    const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);
    if (settings_.dropAddsTargets != ctrl) {
        addFilesAsTargets(paths, /*showLast=*/true, ctrl ? tr("Ctrl: added instead of opened") : QString());
        return;
    }
    openFiles(paths, /*asMosaic=*/paths.size() > 1, /*replace=*/true);   // several files: one mosaic
    if (ctrl) statusBar()->showMessage(tr("Ctrl: opened instead of added to targets"), 8000);
}

void MainWindow::showWorldStatus() {
    const fv::FrameWorld& world = imageView_->world();
    QStringList notes;
    for (const std::string& n : world.notes()) notes << QString::fromStdString(n);
    QString tip;
    if (!world.empty()) tip = tr("World coordinates: %1").arg(QString::fromStdString(world.description()));
    if (!notes.isEmpty()) tip += (tip.isEmpty() ? QString() : QStringLiteral("\n")) + notes.join(QStringLiteral("\n"));
    pixelInfo_->setToolTip(tip);
    // Say so only when there is something to say: plain images stay quiet.
    if (!notes.isEmpty())
        statusBar()->showMessage(world.empty() ? tr("No world coordinates: %1").arg(notes.join(QStringLiteral("; ")))
                                               : tr("World coordinates from %1 (%2)")
                                                     .arg(QString::fromStdString(world.description()),
                                                          notes.join(QStringLiteral("; "))),
                                 15000);
    else if (!world.empty())
        statusBar()->showMessage(tr("World coordinates from %1").arg(QString::fromStdString(world.description())), 8000);
}

void MainWindow::editWorld() {
    if (imageView_->frame().empty()) {
        statusBar()->showMessage(tr("Nothing is shown"), 5000);
        return;
    }
    const fv::WorldSettings before = imageView_->worldSettings();
    WorldDialog dialog(imageView_->frame(), before, this);
    connect(&dialog, &WorldDialog::applied, this,
            [this](const fv::WorldSettings& settings) { imageView_->setWorldSettings(settings); });
    if (dialog.exec() != QDialog::Accepted) imageView_->setWorldSettings(before);   // undo Apply
    if (!(imageView_->worldSettings() == before)) notifyShownSettings();
}

void MainWindow::showSettings() {
    SettingsDialog dialog(settings_, viewMemory_ ? viewMemory_->size() : 0, this);
    connect(&dialog, &SettingsDialog::forgetAllRequested, this, &MainWindow::forgetAllFileMemory);
    if (dialog.exec() != QDialog::Accepted) return;
    const bool remembered = settings_.rememberFiles;
    settings_ = dialog.settings();
    if (const QString error = settings_.save(); !error.isEmpty())
        QMessageBox::warning(this, tr("Settings Not Saved"),
                             tr("The settings apply to this run but were not saved: %1").arg(error));
    applySettings();
    if (pluginHost_ && settings_.rememberFiles != remembered) pluginHost_->notifyShownEntryChanged();
}

void MainWindow::applySettings() {
    ui::ImageView::setCanvasBackground(settings_.background);
    imageView_->canvas()->setLivePanning(settings_.livePanning);
    ui::GradientEditor::setColoredHistogram(settings_.coloredHistogram);
    ui::ImageView::setPyramidEnabled(settings_.pyramid);
    fv::Pyramid::setCacheBudget(static_cast<std::size_t>(settings_.pyramidMemoryMB) << 20);
    ui::ImageLayerItem::setTileCacheBudget(static_cast<std::size_t>(settings_.colouredTilesMB) << 20);
    io::ReadLimits::set({settings_.readInPartsPercent, settings_.wholeReadPercent});
    io::FileCache::shared().setLimits(static_cast<std::size_t>(settings_.openFiles),
                                      static_cast<std::size_t>(settings_.openFilesMemoryMB) << 20);
    applyRemoteEnabled();
}

bool MainWindow::multiLayer() const {
    return imageView_->frame().layers().size() > 1;
}

// --- remote API ---------------------------------------------------------------

void MainWindow::startRemote(const QString& name, bool disabled) {
    viewerName_ = name;
    remoteDisabled_ = disabled;
    remoteConfigured_ = true;
    applyRemoteEnabled();
}

void MainWindow::applyRemoteEnabled() {
    if (!remoteConfigured_) return;
    const bool wanted = settings_.remoteApi && !remoteDisabled_;
    if (wanted && !remote_->running()) {
        remote::ServerOptions options;
        options.name = viewerName_.toStdString();
        // Files from a later `fvoyager FILE...`, opened as main() opens its own.
        options.openInWindow = [this](const std::vector<std::string>& files) {
            for (const std::string& f : files) openFile(QString::fromStdString(f), /*asMosaic=*/false, /*replace=*/false);
        };
        const QString error = remote_->start(options);
        if (!error.isEmpty()) statusBar()->showMessage(tr("Remote API not started: %1").arg(error), 15000);
    } else if (!wanted && remote_->running()) {
        remote_->stop();
    }
    updateRemoteStatus();
}

void MainWindow::updateRemoteStatus() {
    if (!remote_->running()) {
        remoteStatus_->setText(tr("Python: off"));
        remoteStatus_->setToolTip(tr("The remote API is off (File ▸ Settings, or started with --no-remote)"));
        return;
    }
    const remote::ConnectionInfo& c = remote_->connection();
    const QString name = QString::fromStdString(c.name);
    remoteStatus_->setText(tr("Python: %1").arg(name));
    remoteStatus_->setToolTip(
        tr("Remote API listening on %1 (ports %2, %3, %4).\nIn Python: import fvoyager; v = fvoyager.connect(%5)")
            .arg(QString::fromStdString(c.host))
            .arg(c.commandPort)
            .arg(c.dataPort)
            .arg(c.eventPort)
            .arg(name == QLatin1String("fvoyager") ? QString() : QStringLiteral("\"%1\"").arg(name)));
}

remote::ViewState MainWindow::currentView() const {
    remote::ViewState s;
    const ui::CanvasView* canvas = imageView_->canvas();
    const QRectF r = canvas->viewRect();
    const QSize size = canvas->canvas()->size();
    s.xMin = r.left();
    s.xMax = r.right();
    s.yMin = r.top();
    s.yMax = r.bottom();
    s.centerX = r.center().x();
    s.centerY = r.center().y();
    if (size.width() >= 2 && r.width() > 0) s.zoom = size.width() / r.width();
    s.plane = imageView_->plane();
    return s;
}

void MainWindow::applyView(const remote::ViewCommand& command) {
    ui::CanvasView* canvas = imageView_->canvas();
    if (command.plane) imageView_->setPlane(*command.plane);
    if (command.fit) canvas->zoomToFit();
    if (!command.centerX && !command.centerY && !command.zoom) return;
    const QRectF r = canvas->viewRect();
    const QSize size = canvas->canvas()->size();
    if (size.width() < 2 || size.height() < 2 || !(r.width() > 0)) return;   // not laid out yet
    const double zoom = command.zoom.value_or(size.width() / r.width());
    const double cx = command.centerX.value_or(r.center().x());
    const double cy = command.centerY.value_or(r.center().y());
    const double halfW = size.width() / zoom / 2.0;
    const double halfH = size.height() / zoom / 2.0;
    canvas->setViewRect(QRectF(QPointF(cx - halfW, cy - halfH), QPointF(cx + halfW, cy + halfH)));
}

// --- records of what was shown, and Keep View -------------------------------------

QString MainWindow::targetKey(const std::string& name) {
    return QStringLiteral("target:") + QString::fromStdString(name);
}

fv::ViewRecord MainWindow::captureRecord() const {
    fv::ViewRecord r;
    const fv::Frame& frame = imageView_->frame();
    if (frame.empty()) return r;
    const QRectF v = imageView_->canvas()->viewRect();
    if (v.width() > 0 && v.height() > 0) r.view = fv::ViewRect{v.left(), v.right(), v.top(), v.bottom()};
    r.plane = imageView_->plane();
    const fv::DisplaySettings& d = imageView_->displaySettings();
    // Auto levels of a mosaic still being read are no one's choice: made
    // afresh when it is shown again.
    if (!imageView_->autoLevelsPending()) r.levels = d.levels;
    r.perLayerLevels = imageView_->perLayerLevels();
    r.stretch = d.stretch;
    r.colorMap = d.colorMap;
    r.contrastBias = fv::ContrastBias{d.colorContrast, d.colorBias};
    std::map<std::string, bool> visible;
    for (std::size_t i = 0; i < frame.layers().size(); ++i)
        visible[fv::turnKey(frame.layers()[i], i)] = frame.layers()[i].visible;
    r.visible = std::move(visible);
    r.settings = shownFrameSettings();
    return r;
}

fv::KeepFrame MainWindow::keepFrame(const fv::Frame& frame) {
    fv::KeepFrame k;
    k.bounds = frame.bounds();
    k.planes = std::max<std::size_t>(frame.planeCount(), 1);
    for (std::size_t i = 0; i < frame.layers().size(); ++i) k.layerNames.push_back(fv::turnKey(frame.layers()[i], i));
    return k;
}

remote::FrameSettings MainWindow::shownFrameSettings() const {
    remote::FrameSettings s;
    s.trims = trims_;
    s.turns = imageView_->turns();
    s.world = imageView_->worldSettings();
    return s;
}

void MainWindow::leaveShown() {
    const QString key = std::exchange(shownKey_, QString());
    if (key.isEmpty()) return;   // nothing shown, or left already: what Keep View keeps stays
    leaving_.reset();
    leftKey_.clear();
    if (imageView_->frame().empty()) return;
    fv::ViewRecord record = captureRecord();
    leaving_ = Leaving{record, keepFrame(imageView_->frame())};
    leftKey_ = key;
    if (key.startsWith(QLatin1String("target:"))) {
        const std::string name = key.mid(7).toStdString();
        rememberEntry(name, &record);   // a file's entry: for the file, between runs too
        // A target's trims, turns and world settings live in the store, where clients see them.
        remote_->storeTargetSettings(name, record.settings);
        record.settings = {};
    }
    records_[key] = std::move(record);
}

fv::ViewRecord MainWindow::recordFor(const QString& key) const {
    fv::ViewRecord r;
    if (const auto it = records_.find(key); it != records_.end()) r = it->second;
    if (key.startsWith(QLatin1String("target:")))
        if (const remote::Target* t = remote_->store().find(key.mid(7).toStdString())) r.settings = t->settings;
    return r;
}

QString MainWindow::enterShown(const QString& key, bool allowKeep) {
    if (!leftKey_.isEmpty() && leftKey_ != key) {
        previousKey_ = leftKey_;
        previousEntry_.reset();   // another target: Swap goes back to it
    }
    leftKey_.clear();
    shownKey_ = key;

    fv::ViewRecord record = recordFor(key);
    QString note;
    if (keepView_ && allowKeep && leaving_) {
        const fv::KeepResult kept =
            fv::keepView(record, leaving_->record, leaving_->frame, keepParts_, keepFrame(imageView_->frame()));
        record = kept.record;
        QStringList keptWords, notKeptWords;
        for (fv::KeepPart part : kept.kept) keptWords << keepPartWord(part);
        for (fv::KeepPart part : kept.notKept) notKeptWords << keepPartWord(part);
        if (!keptWords.isEmpty()) note = tr("kept %1").arg(keptWords.join(QStringLiteral(", ")));
        if (!notKeptWords.isEmpty())
            note += (note.isEmpty() ? QString() : QStringLiteral("; ")) +
                    tr("not kept (they do not apply here): %1").arg(notKeptWords.join(QStringLiteral(", ")));
        if (kept.replaced && key.startsWith(QLatin1String("target:")))
            note += tr(", replacing this target's own settings");
    }
    leaving_.reset();
    applyRecord(record);
    if (pluginHost_) pluginHost_->notifyShownEntryChanged();   // PluginMemory's Entry scope
    // A target's store follows what is shown (unset parts took the window's).
    if (key.startsWith(QLatin1String("target:")))
        remote_->storeTargetSettings(key.mid(7).toStdString(), shownFrameSettings());
    return note;
}

void MainWindow::applyRecord(const fv::ViewRecord& record) {
    if (imageView_->frame().empty()) return;
    if (record.settings.turns) imageView_->setTurns(*record.settings.turns);
    if (record.settings.world) imageView_->setWorldSettings(*record.settings.world);
    if (record.visible && multiLayer()) {
        const auto& layers = imageView_->frame().layers();
        std::vector<bool> visible(layers.size());
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const auto it = record.visible->find(fv::turnKey(layers[i], i));
            visible[i] = it != record.visible->end() ? it->second : layers[i].visible;
        }
        if (std::find(visible.begin(), visible.end(), true) != visible.end()) {
            imageView_->setLayersVisible(visible, /*fit=*/false);
            layerPanel_->setVisibilities(visible);
        }
    }
    if (record.settings.trims) trims_ = *record.settings.trims;
    refreshRegions();   // regions follow the turns; trims are applied again
    if (record.stretch) imageView_->setStretch(*record.stretch);
    if (record.colorMap) imageView_->setColorMap(*record.colorMap);
    if (record.contrastBias) imageView_->setContrastBias(record.contrastBias->contrast, record.contrastBias->bias);
    if (record.plane) {
        const std::size_t planes = std::max<std::size_t>(imageView_->frame().planeCount(), 1);
        imageView_->setPlane(std::min(*record.plane, planes - 1));
    }
    if (record.perLayerLevels && *record.perLayerLevels) imageView_->setPerLayerLevels(true);
    else if (record.levels) imageView_->setLevels(*record.levels);
    layerPanel_->setPerLayerLevels(imageView_->perLayerLevels());
    if (record.view)
        imageView_->canvas()->setViewRect(
            QRectF(QPointF(record.view->xMin, record.view->yMin), QPointF(record.view->xMax, record.view->yMax)));
    updateModeActions();
}

namespace {
std::filesystem::path fsPath(const QString& path) {
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(path).toStdString());
#endif
}
} // namespace

remote::FrameSettingsState MainWindow::windowSettingsState(const std::string& target) const {
    const remote::Target* shown = remote_->displayedTarget();
    if (!shown || shown->name != target) return {};   // not on screen: the store has its settings
    remote::FrameSettingsState s;
    s.settings = shownFrameSettings();
    const fv::FrameWorld& world = imageView_->world();
    s.worldSource = world.source();
    s.worldDescription = world.description();
    s.worldNotes = world.notes();
    s.worldAxes = world.axes();
    s.trimNotes = trimNotes_;
    return s;
}

void MainWindow::applyClientSettings(const std::string& target, const remote::FrameSettings& settings) {
    const remote::Target* shown = remote_->displayedTarget();
    if (!shown || shown->name != target) return;
    if (settings.turns) imageView_->setTurns(*settings.turns);
    if (settings.world) imageView_->setWorldSettings(*settings.world);
    if (settings.trims) trims_ = *settings.trims;
    refreshRegions();
    statusBar()->showMessage(tr("Trims, orientation or world coordinates set by a client"), 5000);
}

void MainWindow::notifyShownSettings() {
    if (const remote::Target* t = remote_->displayedTarget()) remote_->notifySettings(t->name);
}

void MainWindow::setKeepView(bool on) {
    keepView_ = on;
    if (keepViewAction_ && keepViewAction_->isChecked() != on) {
        const QSignalBlocker blocker(keepViewAction_);
        keepViewAction_->setChecked(on);
    }
    QSettings().setValue(QStringLiteral("view/keep"), on);
    if (remote_) remote_->setKeepView(keepView_, fv::keepPartIds(keepParts_));
}

void MainWindow::setKeepParts(unsigned parts) {
    keepParts_ = parts & fv::kAllKeepParts;
    for (const auto& [part, action] : keepPartActions_) {
        const QSignalBlocker blocker(action);
        action->setChecked(fv::keeps(keepParts_, part));
    }
    QSettings().setValue(QStringLiteral("view/keepParts"), keepParts_);
    if (remote_) remote_->setKeepView(keepView_, fv::keepPartIds(keepParts_));
}

void MainWindow::swapWithPrevious() {
    // Another entry of the file target shown, shown just before.
    if (const remote::Target* t = shownFileTarget(); t && previousEntry_ && previousEntry_->target == t->name) {
        const EntryRef e = *previousEntry_;
        const QString file = QFile::decodeName(QByteArray::fromStdString(e.file));
        reloadFileTarget(QString::fromStdString(t->name), mosaicPaths(*t), e.hdu, e.hdu ? file : QString());
        return;
    }
    const QString key = previousKey_;
    if (key.isEmpty()) {
        statusBar()->showMessage(tr("Nothing was shown before this"), 5000);
        return;
    }
    const QString name = key.mid(7);   // "target:<name>"
    if (remote_->store().find(name.toStdString())) remote_->displayTarget(name);
    else statusBar()->showMessage(tr("Target %1 is closed").arg(name), 5000);
}

fv::Frame MainWindow::placedFrame() const {
    fv::Frame frame = imageView_->frame();
    // The crops before trimming, when they belong to these layers.
    bool trimmed = trimBase_.size() == frame.layers().size();
    for (std::size_t i = 0; trimmed && i < frame.layers().size(); ++i)
        trimmed = trimBase_[i].first == pixelsOf(frame.layers()[i]);
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        fv::Layer& layer = frame.layers()[i];
        // Shown = turn × given, so given = turn⁻¹ × shown.
        layer.toFrame = imageView_->layerTurn(i).inverse() * layer.toFrame;
        if (trimmed) layer.crop = trimBase_[i].second;
    }
    return frame;
}

MainWindow::ShownLook MainWindow::captureShownLook() {
    ShownLook look;
    look.settings = shownFrameSettings();
    look.rois = remote_->currentRois();
    look.record = captureRecord();
    look.record.settings = {};   // the store keeps those for a target
    return look;
}

bool MainWindow::storeAsTarget(const QString& name, fv::Frame frame, remote::FileTarget from, const ShownLook& look,
                               bool display) {
    from.settings = look.settings;
    from.rois = look.rois;
    records_[targetKey(name.toStdString())] = look.record;   // it looks as what was shown
    try {
        remote_->addFileFrame(name, std::move(frame), std::move(from), display);
    } catch (const remote::RemoteError& e) {
        records_.erase(targetKey(name.toStdString()));
        QMessageBox::warning(this, tr("Targets"), QString::fromLocal8Bit(e.what()));
        return false;
    }
    targetDock_->show();
    return true;
}

void MainWindow::addShownToTargets() {
    if (imageView_->frame().empty()) return;
    // A copy of what the target on screen shows, under a new name, so one
    // HDU of a file can sit beside its mosaic. A copy of a file target
    // keeps its file (HDU list, Ctrl+M).
    const remote::Target* t = displayedMirror() ? nullptr : remote_->displayedTarget();
    if (!t) return;
    remote::FileTarget from;
    from.file = t->file;
    from.hdu = t->fileHdu;
    from.mosaicFiles = t->mosaicFiles;
    from.regions = t->remoteRegions;
    // One entry of several says which; else the copy is named after the original.
    const bool entryOfSeveral = !t->file.empty() && t->fileHdu && fileListing(t->file)->mosaic.size() > 1;
    const QString base = entryOfSeveral ? hduTargetName(t->file, *t->fileHdu) : QString::fromStdString(t->name);
    const QString name = remote_->freeName(base);   // never replaces a target
    const QString original = QString::fromStdString(t->name);   // t moves as targets are added
    if (storeAsTarget(name, placedFrame(), std::move(from), captureShownLook(), /*display=*/true))
        nextTargetNote_ = tr("Duplicated %1 as %2").arg(original, name);
}

void MainWindow::addLayersToTargets(const std::vector<std::size_t>& layers) {
    const fv::Frame placed = placedFrame();
    const remote::Target* shownTarget = displayedMirror() ? nullptr : remote_->displayedTarget();
    if (!shownTarget) return;
    const QString owner = QString::fromStdString(shownTarget->name);   // the pointer moves as targets are added
    const ShownLook look = captureShownLook();
    std::vector<std::size_t> todo;
    for (const std::size_t i : layers)
        if (i < placed.layers().size() && placed.layers()[i].document) todo.push_back(i);
    QStringList added;
    for (const std::size_t i : todo) {
        fv::Layer layer = placed.layers()[i];
        layer.visible = true;
        fv::Frame frame;
        frame.layers() = {layer};   // placed where it was, so its ROIs still fit
        remote::FileTarget from;
        QString name;
        if (!layer.source.path.empty() && layer.source.hdu >= 0) {
            // A file's HDU: linked to it, as Duplicate Target on that HDU would be.
            from.file = layer.source.path;
            from.hdu = layer.source.hdu;
            name = remote_->freeName(hduTargetName(layer.source.path, layer.source.hdu),
                                     QString::fromStdString(layer.source.path), layer.source.hdu);
        } else {
            name = remote_->freeName(QStringLiteral("%1[%2]").arg(owner, QString::fromStdString(layer.name)));
        }
        if (name == owner) name = remote_->freeName(name + QStringLiteral(" (layer)"));
        const bool last = i == todo.back();
        if (!storeAsTarget(name, std::move(frame), std::move(from), look, /*display=*/last)) break;
        added << name;
    }
    if (!added.isEmpty())
        nextTargetNote_ = tr("Added %1 to targets").arg(added.join(QStringLiteral(", ")));
}

void MainWindow::renameTargetInteractive(const QString& name) {
    bool ok = false;
    const QString to = QInputDialog::getText(this, tr("Rename Target"),
                                             tr("New name for “%1”, as Python and Image Math will know it:").arg(name),
                                             QLineEdit::Normal, name, &ok)
                           .trimmed();
    if (!ok || to.isEmpty() || to == name) return;
    try {
        remote_->renameTarget(name, to);
    } catch (const remote::RemoteError& e) {
        QMessageBox::warning(this, tr("Rename Target"), QString::fromLocal8Bit(e.what()));
    }
}

void MainWindow::targetRenamed(const QString& from, const QString& to) {
    const QString a = targetKey(from.toStdString()), b = targetKey(to.toStdString());
    if (auto node = records_.extract(a)) {
        node.key() = b;
        records_.insert(std::move(node));
    }
    for (QString* key : {&shownKey_, &leftKey_, &previousKey_})
        if (*key == a) *key = b;
    for (auto& [pane, state] : viewStates_) {   // the other views
        if (state.target == from.toStdString()) {
            state.target = to.toStdString();
            pane->setTitle(to);
        }
        for (QString* key : {&state.shownKey, &state.previousKey})
            if (*key == a) *key = b;
    }
    if (auto node = targetMemory_.extract(from.toStdString())) {
        node.key() = to.toStdString();
        targetMemory_.insert(std::move(node));
    }
    if (shownKey_ == b) {
        const remote::Target* t = remote_->displayedTarget();
        const QString source = t ? QFileInfo(QString::fromStdString(t->file)).fileName() : QString();
        setWindowTitle(source.isEmpty() ? tr("%1 (target) — FVoyager").arg(to)
                                        : tr("%1 (target from %2) — FVoyager").arg(to, source));
    }
}

void MainWindow::clearView() {
    shownKey_.clear();
    leaving_.reset();
    imageView_->setFrame(fv::Frame{});
    header_->setMetadata(fv::Metadata{});
    baseRegions_.clear();
    baseUnreadable_.clear();
    regionList_->setUnreadableSections({});
    regionList_->setRegions({});
    roiPanel_->setRois({}, {});
    layerPanel_->clear();
    layerDock_->hide();
    hduList_->clearHdus();
    hduDock_->hide();
    setWindowTitle(QStringLiteral("FVoyager"));
}

void MainWindow::showRemoteTarget(bool newTarget, bool resetView, bool resetLevels) {
    const remote::Target* t = remote_->displayedTarget();
    if (!t) return;
    if (t->frame.empty()) {   // a file of tables only
        reenterTarget_ = false;
        if (!t->file.empty() || displayedMirror()) showFileWithoutImage();
        return;
    }
    const bool entering = newTarget || std::exchange(reenterTarget_, false) || shownKey_.isEmpty();
    if (entering) leaveShown();

    fv::Frame frame = t->frame;
    if (newTarget || resetView) {
        imageView_->setFrame(frame, /*resetView=*/true);
    } else {
        // Keep the user's layer visibility across updates.
        for (fv::Layer& layer : frame.layers())
            for (const fv::Layer& old : imageView_->frame().layers())
                if (old.name == layer.name) layer.visible = old.visible;
        imageView_->updateFrame(frame, resetLevels);
    }
    if (newTarget) applyRemoteDisplay(t->display);

    if (newTarget || resetView) {
        if (frame.layers().size() > 1) {
            layerPanel_->setFrame(frame);
            layerPanel_->setPerLayerLevels(imageView_->perLayerLevels());
            layerPanel_->selectLayer(0);
            layerDock_->show();
        } else {
            layerPanel_->clear();
            layerDock_->hide();
        }
    }
    // How the window last showed it (or Keep View), after the layer panel
    // so restored visibility shows there too.
    const QString kept = entering ? enterShown(targetKey(t->name), /*allowKeep=*/true) : QString();
    // A view a client set while this target was not on screen.
    if (const std::optional<remote::ViewCommand> view = remote_->takePendingView(t->name)) applyView(*view);
    header_->setMetadata(frame.layers().front().metadata());
    showRemoteRegions();
    showMirrorHdus();
    updateModeActions();
    checkPluginFile();
    if (entering) selectedHdu_ = t->fileHdu.value_or(-1);

    if (newTarget) updateTargetList();   // the bold mark moves
    const QString name = QString::fromStdString(t->name);
    const QString source = QFileInfo(QString::fromStdString(t->file)).fileName();
    setWindowTitle(source.isEmpty() ? tr("%1 (target) — FVoyager").arg(name)
                                    : tr("%1 (target from %2) — FVoyager").arg(name, source));
    if (!nextTargetNote_.isEmpty()) {
        statusBar()->showMessage(std::exchange(nextTargetNote_, {}) +
                                     (kept.isEmpty() ? QString() : QStringLiteral(" — ") + kept),
                                 10000);
    } else if (newTarget) {
        const fv::Bounds b = frame.bounds();
        statusBar()->showMessage(tr("Target %1: %2 layer(s), %3 x %4 pixels")
                                     .arg(name)
                                     .arg(frame.layers().size())
                                     .arg(b.xMax - b.xMin)
                                     .arg(b.yMax - b.yMin) +
                                     (kept.isEmpty() ? QString() : QStringLiteral(" — ") + kept),
                                 8000);
    }
}

void MainWindow::reloadColorMaps() {
    const std::filesystem::path dir = fv::ColorMapLibrary::defaultDirectory();
    auto library = std::make_shared<fv::ColorMapLibrary>(dir);
    for (const auto& problem : library->problems())
        qWarning("Colour map %s not taken in: %s",
                 qPrintable(QFile::decodeName(QByteArray::fromStdString(problem.file.string()))), problem.message.c_str());
    // Watch the folder (files added or removed) and each map in it (edited in place).
    if (const QStringList watched = colorMapWatcher_->files() + colorMapWatcher_->directories(); !watched.isEmpty())
        colorMapWatcher_->removePaths(watched);
    const QString folder = QFile::decodeName(QByteArray::fromStdString(dir.string()));
    if (QFileInfo(folder).isDir()) {
        colorMapWatcher_->addPath(folder);
        const QStringList maps = QDir(folder).entryList(QDir::Files);
        for (const QString& name : maps) colorMapWatcher_->addPath(QDir(folder).filePath(name));
    }
    fv::ColorMapLibrary::setShared(std::move(library));
}

void MainWindow::applyRemoteDisplay(const remote::TargetDisplay& display) {
    if (display.stretch) imageView_->setStretch(*display.stretch);
    if (!display.colormap.empty())
        if (const auto map = fv::namedColorMap(display.colormap)) imageView_->setColorMap(*map);
    if (display.colorContrast || display.colorBias) {
        const fv::DisplaySettings& d = imageView_->displaySettings();
        imageView_->setContrastBias(display.colorContrast.value_or(d.colorContrast),
                                    display.colorBias.value_or(d.colorBias));
    }
    if (display.levels) imageView_->setLevels(*display.levels);
    else if (display.autoLevels) {
        if (display.levelsRoi.empty() ||
            !setLevelsFromRoi(QString::fromStdString(display.levelsRoi), *display.autoLevels))
            imageView_->applyAutoLevels(*display.autoLevels);   // no such ROI (any more): the whole image
    }
}

void MainWindow::showRemoteRegions() {
    refreshRegions();
}

std::vector<std::size_t> MainWindow::orientationTargets() const {
    if (multiLayer()) return layerPanel_->selectedLayers();
    if (imageView_->frame().empty()) return {};
    return {0};
}

void MainWindow::showOnlyLayers(const std::vector<std::size_t>& layers) {
    const std::size_t count = imageView_->frame().layers().size();
    std::vector<bool> visible(count, false);
    for (std::size_t layer : layers)
        if (layer < count) visible[layer] = true;
    if (std::find(visible.begin(), visible.end(), true) == visible.end()) return;
    imageView_->setLayersVisible(visible, /*fit=*/true);
    layerPanel_->setVisibilities(visible);
    updateModeActions();
    refreshRegions();
}

void MainWindow::showAllLayers() {
    const std::vector<bool> visible(imageView_->frame().layers().size(), true);
    imageView_->setLayersVisible(visible, /*fit=*/true);
    layerPanel_->setVisibilities(visible);
    updateModeActions();
    refreshRegions();
}

std::optional<std::size_t> MainWindow::soleVisibleLayer() const {
    if (!multiLayer()) return std::nullopt;
    std::optional<std::size_t> sole;
    const auto& layers = imageView_->frame().layers();
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (!layers[i].visible) continue;
        if (sole) return std::nullopt;
        sole = i;
    }
    return sole;
}

bool MainWindow::stepsLayers() const {
    if (!soleVisibleLayer()) return false;
    if (const remote::Target* t = shownFileTarget()) return !t->fileHdu;
    const Mirror* m = displayedMirror();
    return !(m && m->hdu);
}

void MainWindow::orientLayers(const std::vector<std::size_t>& layers, fv::Orientation step) {
    imageView_->orientLayers(layers, step);
    refreshRegions();   // header sections follow their layers
    notifyShownSettings();
}

namespace {

/// Up to a dozen warnings, one a line, and how many more there are.
QString warningList(const std::vector<std::string>& warnings) {
    QStringList lines;
    const std::size_t shown = std::min<std::size_t>(warnings.size(), 12);
    for (std::size_t i = 0; i < shown; ++i) lines << QString::fromStdString(warnings[i]);
    if (warnings.size() > shown) lines << QObject::tr("…and %n more", "", static_cast<int>(warnings.size() - shown));
    return lines.join(QLatin1Char('\n'));
}

} // namespace

fv::Ds9Coordinates MainWindow::ds9Coordinates() const {
    fv::Ds9Coordinates c;
    const fv::Frame& frame = imageView_->frame();
    if (!imageView_->world().empty()) c.world = &imageView_->world();
    if (frame.layers().size() == 1) {   // its own pixels, as in ds9; a mosaic's are frame coordinates
        const fv::Layer& layer = frame.layers().front();
        c.imageToFrame = layer.toFrame;
        if (layer.document) c.physicalToImage = fv::ds9PhysicalToImage(layer.document->metadata());
    }
    if (const fv::Bounds b = frame.bounds(); b.valid) {
        c.referenceX = (b.xMin + b.xMax) / 2.0;
        c.referenceY = (b.yMin + b.yMax) / 2.0;
    }
    return c;
}

void MainWindow::importRegions() {
    if (!remote_->displayedTarget()) {
        statusBar()->showMessage(tr("Open an image before importing regions."), 4000);
        return;
    }
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Regions"), lastDirectory_,
                                                      tr("ds9 region files (*.reg);;All files (*)"));
    if (path.isEmpty()) return;
    lastDirectory_ = QFileInfo(path).absolutePath();
    const QString name = QFileInfo(path).fileName();
    QFile file(path);
    constexpr qint64 kMaxBytes = 64 * 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxBytes) {
        QMessageBox::warning(this, tr("Import Regions"),
                             file.isOpen() ? tr("%1 is too large for a region file.").arg(name)
                                           : tr("Cannot read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
        return;
    }
    const QByteArray bytes = file.readAll();
    fv::Ds9ReadResult read =
        fv::readDs9Regions(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), ds9Coordinates());
    if (read.regions.empty()) {
        QString message = tr("No regions could be read from %1.").arg(name);
        if (!read.warnings.empty()) message += QStringLiteral("\n\n") + warningList(read.warnings);
        QMessageBox::warning(this, tr("Import Regions"), message);
        return;
    }
    const int count = static_cast<int>(read.regions.size());
    try {
        remote_->addRegions(std::move(read.regions), false);
    } catch (const remote::RemoteError& e) {
        QMessageBox::warning(this, tr("Import Regions"), QString::fromStdString(e.what()));
        return;
    }
    regionDock_->show();
    statusBar()->showMessage(tr("%n region(s) imported from %1.", "", count).arg(name), 5000);
    if (!read.warnings.empty())
        QMessageBox::information(this, tr("Import Regions"),
                                 tr("%n region(s) imported from %1. Some were skipped:", "", count).arg(name) +
                                     QStringLiteral("\n\n") + warningList(read.warnings));
}

void MainWindow::exportRegions() {
    std::vector<fv::Region> regions;
    for (const fv::Region& r : regionList_->regions())
        if (r.visible) regions.push_back(r);
    if (regions.empty()) {
        statusBar()->showMessage(tr("No regions are shown to export."), 4000);
        return;
    }
    const fv::Ds9Coordinates coordinates = ds9Coordinates();
    fv::Ds9System system = fv::Ds9System::Image;
    if (!fv::ds9SkyUnavailable(coordinates.world)) {
        const QString sky = QString::fromStdString(coordinates.world->wcs()->celestialSystem()).toUpper();
        QMessageBox box(QMessageBox::Question, tr("Export Regions"),
                        tr("Write the regions in image pixels, or in the header's sky coordinates (%1)?").arg(sky),
                        QMessageBox::Cancel, this);
        QPushButton* pixels = box.addButton(tr("Image Pixels"), QMessageBox::AcceptRole);
        QPushButton* skyButton = box.addButton(tr("Sky (%1)").arg(sky), QMessageBox::AcceptRole);
        box.setDefaultButton(pixels);
        box.exec();
        if (box.clickedButton() == skyButton) system = fv::Ds9System::Sky;
        else if (box.clickedButton() != pixels) return;
    }
    QString path = QFileDialog::getSaveFileName(this, tr("Export Regions"), QDir(lastDirectory_).filePath(QStringLiteral("regions.reg")),
                                                tr("ds9 region files (*.reg)"));
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".reg");
    lastDirectory_ = QFileInfo(path).absolutePath();
    const fv::Ds9WriteResult written = fv::writeDs9Regions(regions, system, coordinates);
    QSaveFile out(path);
    const qint64 size = static_cast<qint64>(written.text.size());
    if (!out.open(QIODevice::WriteOnly) || out.write(written.text.data(), size) != size || !out.commit()) {
        QMessageBox::warning(this, tr("Export Regions"),
                             tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), out.errorString()));
        return;
    }
    const int count = static_cast<int>(regions.size() - written.warnings.size());
    statusBar()->showMessage(tr("%n region(s) written to %1.", "", count).arg(QFileInfo(path).fileName()), 5000);
    if (!written.warnings.empty())
        QMessageBox::information(this, tr("Export Regions"),
                                 tr("%n region(s) written. Some were left out:", "", count) + QStringLiteral("\n\n") +
                                     warningList(written.warnings));
}

namespace {

QJsonArray jsonStrings(const std::vector<std::string>& lines) {
    QJsonArray out;
    for (const std::string& line : lines) out.append(QString::fromStdString(line));
    return out;
}

/// Refuses parameters other than `known`, naming them for the error.
void checkParams(const QJsonObject& params, const QStringList& known, const std::string& method) {
    for (auto it = params.begin(); it != params.end(); ++it)
        if (!known.contains(it.key()))
            throw remote::RemoteError(remote::RemoteError::Code::BadRequest,
                                      method + ": unknown parameter '" + it.key().toStdString() + "' (" +
                                          known.join(QStringLiteral(", ")).toStdString() + ")");
}

} // namespace

remote::PluginResult MainWindow::remoteImportRegions(const QJsonObject& params) {
    using remote::RemoteError;
    checkParams(params, {QStringLiteral("text"), QStringLiteral("replace")}, "import_ds9");
    const QJsonValue text = params.value(QLatin1String("text"));
    if (!text.isString()) throw RemoteError(RemoteError::Code::BadRequest, "import_ds9: 'text' must be the file's text");
    const QJsonValue replace = params.value(QLatin1String("replace"));
    if (!replace.isUndefined() && !replace.isNull() && !replace.isBool())
        throw RemoteError(RemoteError::Code::BadRequest, "import_ds9: 'replace' must be true or false");
    if (!remote_->displayedTarget())
        throw RemoteError(RemoteError::Code::NotFound, "import_ds9: no image is shown");
    const QByteArray bytes = text.toString().toUtf8();
    fv::Ds9ReadResult read =
        fv::readDs9Regions(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), ds9Coordinates());
    const int count = static_cast<int>(read.regions.size());
    if (count > 0 || replace.toBool()) remote_->addRegions(std::move(read.regions), replace.toBool());
    const QJsonObject out{{QStringLiteral("count"), count}, {QStringLiteral("warnings"), jsonStrings(read.warnings)}};
    return {QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString(), {}};
}

remote::PluginResult MainWindow::remoteExportRegions(const QJsonObject& params) {
    using remote::RemoteError;
    checkParams(params, {QStringLiteral("system")}, "export_ds9");
    const QString systemName = params.value(QLatin1String("system")).toString(QStringLiteral("image"));
    if (systemName != QLatin1String("image") && systemName != QLatin1String("sky"))
        throw RemoteError(RemoteError::Code::BadRequest, "export_ds9: 'system' must be \"image\" or \"sky\"");
    if (!remote_->displayedTarget())
        throw RemoteError(RemoteError::Code::NotFound, "export_ds9: no image is shown");
    const fv::Ds9Coordinates coordinates = ds9Coordinates();
    const fv::Ds9System system = systemName == QLatin1String("sky") ? fv::Ds9System::Sky : fv::Ds9System::Image;
    if (system == fv::Ds9System::Sky)
        if (const auto why = fv::ds9SkyUnavailable(coordinates.world))
            throw RemoteError(RemoteError::Code::BadRequest, "export_ds9: no sky coordinates: " + *why);
    std::vector<fv::Region> regions;
    for (const fv::Region& r : regionList_->regions())
        if (r.visible) regions.push_back(r);
    const fv::Ds9WriteResult written = fv::writeDs9Regions(regions, system, coordinates);
    const QString writtenSystem = system == fv::Ds9System::Sky
                                      ? QString::fromStdString(coordinates.world->wcs()->celestialSystem())
                                      : QStringLiteral("image");
    const QJsonObject out{{QStringLiteral("text"), QString::fromStdString(written.text)},
                          {QStringLiteral("system"), writtenSystem},
                          {QStringLiteral("count"), static_cast<int>(regions.size() - written.warnings.size())},
                          {QStringLiteral("warnings"), jsonStrings(written.warnings)}};
    return {QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString(), {}};
}

void MainWindow::removeAddedRegions() {
    try {
        remote_->addRegions({}, true);
    } catch (const remote::RemoteError&) {
        // nothing shown: nothing to remove
    }
}

bool MainWindow::hasRegionsToList() const {
    const std::vector<fv::Region>& listed = regionList_->regions();
    return std::any_of(listed.begin(), listed.end(), [](const fv::Region& r) { return r.source != fv::kLayerOutlinesSource; });
}

std::vector<fv::Region> MainWindow::layerOutlines() const {
    return io::layerOutlineRegions(imageView_->frame());
}

void MainWindow::updateLayerOutlines() {
    const std::vector<fv::Region>& listed = regionList_->regions();
    if (std::none_of(listed.begin(), listed.end(), [](const fv::Region& r) { return r.source == fv::kLayerOutlinesSource; }))
        return;   // none listed: nothing to follow
    regionList_->replaceRegions(fv::kLayerOutlinesSource, layerOutlines());
}

void MainWindow::refreshRegions() {
    std::vector<fv::Region> regions;
    std::vector<io::UnreadableSection> unreadable;
    if (const remote::Target* t = remote_->displayedTarget()) {
        regions = remote_->displayedRegions();
        unreadable = io::frameUnreadableSections(t->frame);
    }
    // Header sections are placed with the layers as given; turned layers
    // take theirs along. ROIs and client regions are the frame's own, and
    // plugin regions are computed from the turned layers already.
    const fv::Frame& shown = imageView_->frame();
    for (fv::Region& r : regions) {
        if (r.source == "roi") continue;
        const int layer = r.layer >= 0 ? r.layer : shown.layers().size() == 1 && r.source == "header" ? 0 : -1;
        if (layer < 0) continue;
        const fv::Affine2D turn = imageView_->layerTurn(static_cast<std::size_t>(layer));
        if (turn != fv::Affine2D{}) r = fv::transformed(std::move(r), turn);
    }
    // Layer outlines are drawn where the layers are now: turned already.
    if (remote_->displayedTarget()) {
        const std::vector<fv::Region> outlines = layerOutlines();
        regions.insert(regions.end(), outlines.begin(), outlines.end());
    }
    if (remote_->displayedTarget())
        for (const auto& [owner, added] : pluginRegions_) regions.insert(regions.end(), added.begin(), added.end());
    // Regions of a hidden mosaic layer (its header sections, CCD regions,
    // Archon taps) go with it.
    if (shown.layers().size() > 1)
        std::erase_if(regions, [&](const fv::Region& r) {
            return r.layer >= 0 && static_cast<std::size_t>(r.layer) < shown.layers().size() &&
                   !shown.layers()[static_cast<std::size_t>(r.layer)].visible;
        });
    regionList_->setUnreadableSections(std::move(unreadable));
    regionList_->setRegions(std::move(regions));   // -> canvas
    if (hasRegionsToList()) regionDock_->show();
    applyTrims(false);
    updateRoiStats();
    if (pluginHost_) pluginHost_->notifyRoisChanged();
}

void MainWindow::toggleTrim(const QString& region, fv::TrimMode mode) {
    const fv::Trim trim{mode, region.toStdString()};
    if (const auto it = std::find(trims_.begin(), trims_.end(), trim); it != trims_.end()) {
        trims_.erase(it);   // picked again: undo that step
    } else {
        // Show Only replaces everything before it; a region is either shown only or cut off.
        if (mode == fv::TrimMode::ShowOnly) trims_.clear();
        std::erase_if(trims_, [&](const fv::Trim& t) { return t.region == trim.region; });
        trims_.push_back(trim);
    }
    applyTrims(true);
    notifyShownSettings();
}

void MainWindow::applyTrims(bool userAction) {
    regionList_->setTrims(trims_);
    fv::Frame frame = imageView_->frame();
    if (frame.empty()) return;
    // The crops before trimming: kept per document, so re-trimming starts
    // from them; a new frame or new data brings its own.
    bool same = trimBase_.size() == frame.layers().size();
    for (std::size_t i = 0; same && i < frame.layers().size(); ++i)
        same = trimBase_[i].first == pixelsOf(frame.layers()[i]);
    if (!same) {
        trimBase_.clear();
        for (const fv::Layer& l : frame.layers()) trimBase_.emplace_back(pixelsOf(l), l.crop);
    }
    std::vector<std::optional<fv::PixelRect>> base;
    for (const auto& b : trimBase_) base.push_back(b.second);
    const fv::TrimResult result = fv::applyTrims(frame, base, regionList_->regions(), trims_);
    trimNotes_ = result.notes;
    bool changed = false;
    for (std::size_t i = 0; i < frame.layers().size(); ++i) changed = changed || frame.layers()[i].crop != result.crops[i];
    if (changed) {
        // A new image seen whole (just fitted) is fitted again to what is left;
        // a zoom the user chose (e.g. kept while stepping through HDUs) stays.
        const fv::Bounds before = frame.bounds();
        const QRectF view = imageView_->canvas()->viewRect();
        const bool wasFitted = !same && before.valid && view.left() <= before.xMin + 0.5 && view.right() >= before.xMax - 0.5 &&
                               view.top() <= before.yMin + 0.5 && view.bottom() >= before.yMax - 0.5;
        for (std::size_t i = 0; i < frame.layers().size(); ++i) frame.layers()[i].crop = result.crops[i];
        imageView_->updateFrame(std::move(frame));
        updateLayerOutlines();   // they go round what is shown
        if (userAction || wasFitted) {
            remote::ViewCommand fit;
            fit.fit = true;
            applyView(fit);
        }
    }
    if (!userAction) return;
    QStringList steps;
    for (const fv::Trim& t : trims_)
        steps << (t.mode == fv::TrimMode::ShowOnly ? tr("only %1") : tr("without %1")).arg(QString::fromStdString(t.region));
    QString message = trims_.empty() ? tr("Trimming undone") : tr("Showing %1").arg(steps.join(", "));
    if (!result.notes.empty()) {
        QStringList notes;
        for (const std::string& n : result.notes) notes << QString::fromStdString(n);
        message += tr(" — not trimmed: %1").arg(notes.join("; "));
    }
    statusBar()->showMessage(message, 10000);
}

void MainWindow::updateRoiStats() {
    const std::vector<fv::Region> rois = remote_->currentRois();
    struct Computed {
        std::vector<fv::RoiStats> stats;
        QString error;
    };
    // Copies only: on a worker thread for a server's target.
    const auto compute = [rois, frame = imageView_->frame(), plane = imageView_->plane()] {
        Computed out;
        out.stats.reserve(rois.size());
        for (const fv::Region& roi : rois) {
            try {   // a target on a server: computed there, and that can fail
                out.stats.push_back(fv::roiStats(frame, roi, plane));
            } catch (const std::exception& e) {
                out.stats.emplace_back();
                if (out.error.isEmpty()) out.error = QString::fromStdString(e.what());
            }
        }
        return out;
    };
    const auto apply = [this, rois](const Computed& c) {
        if (!c.error.isEmpty()) statusBar()->showMessage(tr("ROI statistics: %1").arg(c.error), 10000);
        roiPanel_->setRois(rois, c.stats);
        roiStatsShown_.clear();
        for (std::size_t i = 0; i < rois.size(); ++i) roiStatsShown_.emplace_back(rois[i].name, c.stats[i]);
    };
    if (fv::frameServer(imageView_->frame())) {
        // List the ROIs now with the statistics shown so far; the new ones
        // follow when the server answers.
        std::vector<fv::RoiStats> known;
        for (const fv::Region& roi : rois) {
            const auto it = std::find_if(roiStatsShown_.begin(), roiStatsShown_.end(),
                                         [&](const auto& p) { return p.first == roi.name; });
            known.push_back(it != roiStatsShown_.end() ? it->second : fv::RoiStats{});
        }
        roiPanel_->setRois(rois, known);
        roiStatsTask_->run([this, compute, apply]() -> std::function<void()> {
            return [this, apply, c = compute()] {
                const QString selected = imageView_->canvas()->selectedRoi();
                apply(c);
                roiPanel_->selectRoi(selected);
            };
        });
    } else {
        roiStatsTask_->cancel();
        apply(compute());
    }
    // Keep the selection only if that ROI still exists.
    ui::CanvasView* canvas = imageView_->canvas();
    const QString selected = canvas->selectedRoi();
    const bool exists = std::any_of(rois.begin(), rois.end(),
                                    [&](const fv::Region& r) { return QString::fromStdString(r.name) == selected; });
    if (!exists) canvas->selectRoi(QString());
    roiPanel_->selectRoi(exists ? selected : QString());
}

void MainWindow::storeRoi(const fv::Region& roi) {
    try {
        const bool first = remote_->currentRois().empty();
        const fv::Region stored = remote_->setRoi(roi);
        imageView_->canvas()->selectRoi(QString::fromStdString(stored.name));
        refreshRegions();
        if (first) roiDock_->show();
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(tr("ROI not stored: %1").arg(QString::fromStdString(e.what())), 8000);
        refreshRegions();   // drop the canvas's unsaved outline
    }
}

void MainWindow::removeRois(const QString& name) {
    if (name.isEmpty() && !remote_->currentRois().empty() &&
        QMessageBox::question(this, tr("Delete ROIs"), tr("Delete all ROIs of this image?")) != QMessageBox::Yes)
        return;
    try {
        remote_->removeRoi(name);
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(QString::fromStdString(e.what()), 5000);
    }
    refreshRegions();
}

void MainWindow::copyRoisToAll(const QString& name) {
    std::vector<QString> names;
    if (!name.isEmpty()) names.push_back(name);
    else
        for (const fv::Region& r : remote_->currentRois()) names.push_back(QString::fromStdString(r.name));
    if (names.empty()) return;
    const auto where = [this](const std::string& image) {
        return QString::fromStdString(image);
    };
    try {
        // Ask before moving ROIs of the same name that other images placed elsewhere.
        std::set<QString> images;
        QStringList replaced;
        for (const QString& n : names) {
            const auto dry = remote_->copyRoiToAll(n, /*dryRun=*/true);
            for (const std::string& image : dry.copied) images.insert(where(image));
            for (const std::string& image : dry.replaced) replaced << tr("%1 in %2").arg(n, where(image));
        }
        if (images.empty()) {
            statusBar()->showMessage(tr("No other image is open to copy to."), 5000);
            return;
        }
        if (!replaced.isEmpty() &&
            QMessageBox::question(this, tr("Copy ROIs"),
                                  tr("These ROIs of the same name are elsewhere and will be moved:\n%1\n\nCopy anyway?")
                                      .arg(replaced.join(QStringLiteral("\n")))) != QMessageBox::Yes)
            return;
        for (const QString& n : names) remote_->copyRoiToAll(n, /*dryRun=*/false);
        QStringList list;
        for (const QString& image : images) list << image;
        statusBar()->showMessage(names.size() == 1 ? tr("Copied ROI %1 to %2.").arg(names.front(), list.join(QStringLiteral(", ")))
                                                   : tr("Copied %1 ROIs to %2.").arg(names.size()).arg(list.join(QStringLiteral(", "))),
                                 8000);
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(tr("ROIs not copied: %1").arg(QString::fromStdString(e.what())), 8000);
    }
}

void MainWindow::convertToRois(const std::vector<fv::Region>& regions) {
    if (regions.empty()) return;
    std::vector<std::string> used;
    for (const fv::Region& r : remote_->currentRois()) used.push_back(r.name);
    const auto unique = [&](const std::string& base) {
        std::string name = base;
        for (int n = 2; std::find(used.begin(), used.end(), name) != used.end(); ++n) name = base + "_" + std::to_string(n);
        used.push_back(name);
        return name;
    };
    std::string last;
    try {
        for (std::size_t i = 0; i < regions.size(); ++i) {
            fv::Region roi = regions[i];
            // One region keeps its name (DATASEC); a mosaic's DATASECs become DATASEC_1, DATASEC_2, …
            roi.name = unique(regions.size() == 1 ? roi.name : roi.name + "_" + std::to_string(i + 1));
            roi.source = fv::kRoiSource;
            roi.style = {};   // the store gives it the next colour
            roi.visible = true;
            last = remote_->setRoi(roi).name;
        }
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(tr("ROI not stored: %1").arg(QString::fromStdString(e.what())), 8000);
    }
    if (!last.empty()) {
        imageView_->canvas()->selectRoi(QString::fromStdString(last));
        roiDock_->show();
        statusBar()->showMessage(tr("%n ROI(s) added from %1", nullptr, static_cast<int>(regions.size()))
                                     .arg(QString::fromStdString(regions.front().name)), 5000);
    }
    refreshRegions();
}

void MainWindow::setRoiColor(const QString& name, const QColor& color) {
    for (fv::Region roi : remote_->currentRois()) {
        if (QString::fromStdString(roi.name) != name) continue;
        roi.style.color = fv::Rgba{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                                   static_cast<std::uint8_t>(color.blue()), 255};
        // The store reads the default region colour (pure green) as "keep the
        // current one"; one step off is indistinguishable on screen.
        if (roi.style.color == fv::RegionStyle{}.color) roi.style.color.r = 1;
        try {
            remote_->setRoi(roi);   // Python sees the colour too
        } catch (const remote::RemoteError& e) {
            statusBar()->showMessage(QString::fromStdString(e.what()), 5000);
        }
        refreshRegions();
        return;
    }
}

void MainWindow::setRoiStyle(const QString& name, const fv::RegionStyle& style) {
    fv::RegionStyle s = style;
    // As in setRoiColor: pure green would read as "the ROI default".
    if (s.color == fv::RegionStyle{}.color) s.color.r = 1;
    try {
        remote_->setRoiStyle(name, s);   // Python sees the style too
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(QString::fromStdString(e.what()), 5000);
    }
    refreshRegions();
}

bool MainWindow::setLevelsFromRoi(const QString& name, const fv::AutoLevels& method) {
    const std::vector<fv::Region> rois = remote_->currentRois();
    const auto it = std::find_if(rois.begin(), rois.end(),
                                 [&](const fv::Region& r) { return QString::fromStdString(r.name) == name; });
    if (it == rois.end()) return false;
    bool coarse = false;
    if (!imageView_->applyAutoLevelsInside(*it, method, &coarse)) {
        statusBar()->showMessage(tr("ROI %1 covers no valid pixels here.").arg(name), 4000);
        return false;
    }
    statusBar()->showMessage(
        coarse ? tr("Levels from ROI %1 (%2), from the overview: zoom in and set them again for full resolution.")
                     .arg(name, ui::HistogramLUTWidget::describe(method))
               : tr("Levels from ROI %1 (%2).").arg(name, ui::HistogramLUTWidget::describe(method)),
        6000);
    return true;
}

void MainWindow::renameRoi(const QString& name, const QString& newName) {
    const std::vector<fv::Region> rois = remote_->currentRois();
    const auto find = [&](const QString& n) {
        return std::find_if(rois.begin(), rois.end(), [&](const fv::Region& r) { return QString::fromStdString(r.name) == n; });
    };
    if (find(newName) != rois.end()) {
        QMessageBox::warning(this, tr("Name in use"), tr("There is already an ROI called “%1”.").arg(newName));
        return;
    }
    const auto it = find(name);
    if (it == rois.end()) return;
    fv::Region renamed = *it;
    renamed.name = newName.toStdString();
    try {
        remote_->setRoi(renamed);
        remote_->removeRoi(name);
        imageView_->canvas()->selectRoi(newName);
    } catch (const remote::RemoteError& e) {
        statusBar()->showMessage(QString::fromStdString(e.what()), 5000);
    }
    refreshRegions();
}

void MainWindow::closeRemoteTarget() {
    statusBar()->showMessage(tr("Target closed"), 5000);
    clearView();
    checkPluginFile();
    updateTargetList();
}

void MainWindow::updateTargetList() {
    std::erase_if(records_, [this](const auto& entry) {
        return entry.first.startsWith(QLatin1String("target:")) &&
               !remote_->store().find(entry.first.mid(7).toStdString());
    });
    if (previousKey_.startsWith(QLatin1String("target:")) && !remote_->store().find(previousKey_.mid(7).toStdString()))
        previousKey_.clear();
    std::erase_if(targetMemory_, [this](const auto& entry) { return !remote_->store().find(entry.first); });
    const bool hadTargets = targetList_->count() > 0;
    targetList_->clear();
    const remote::Target* shown = remote_->displayedTarget();
    for (const remote::Target& t : remote_->store().all()) {
        const QString name = QString::fromStdString(t.name);
        const std::size_t layers = t.frame.layers().size();
        const bool files = t.mosaicFiles.size() > 1 && !t.fileHdu;
        auto* item = new QListWidgetItem(files ? tr("%1  (%2 files, %3 layers)").arg(name).arg(t.mosaicFiles.size()).arg(layers)
                                         : layers > 1 ? tr("%1  (%2 layers)").arg(name).arg(layers)
                                                      : name,
                                         targetList_);
        item->setData(Qt::UserRole, name);
        if (files) {
            QStringList names;
            for (const std::string& f : t.mosaicFiles) names << QString::fromStdString(f);
            item->setToolTip(tr("From %n file(s):\n%1", "", static_cast<int>(names.size())).arg(names.join(u'\n')));
        } else if (!t.file.empty()) {
            item->setToolTip(tr("From %1%2").arg(QString::fromStdString(t.file),
                                                  t.fileHdu ? tr(", HDU %1").arg(*t.fileHdu) : QString()));
        } else if (!t.expression.empty()) {
            QString tip = tr("Image Math: %1").arg(QString::fromStdString(t.expression));
            for (const auto& [label, bound] : t.bindings)
                tip += tr("\n  %1 = %2").arg(QString::fromStdString(label), QString::fromStdString(bound));
            if (t.recompute) tip += tr("\nRecomputed when its inputs change");
            if (!t.mathNote.empty()) tip += QStringLiteral("\n") + QString::fromStdString(t.mathNote);
            item->setToolTip(tip);
            if (t.recompute) item->setText(tr("%1  ⟳").arg(item->text()));
            if (!t.mathNote.empty()) item->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
        }
        if (const QStringList views = otherViewsShowing(t.name); !views.isEmpty())
            item->setText(tr("%1  [view %2]").arg(item->text(), views.join(QStringLiteral(", "))));
        if (shown && shown->name == t.name) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
    }
    if (!hadTargets && !remote_->store().all().empty()) targetDock_->show();   // first target arrived
    if (imageMathPanel_) imageMathPanel_->imagesChanged();
    dropClosedTargetsFromViews();
}

// --- servers ------------------------------------------------------------------

void MainWindow::openServerTarget(ServerConnection* connection, const QString& target) {
    const QString name = connection->label() + QLatin1Char('/') + target;
    fv::Frame frame;
    const std::uint64_t revision = serverRevision(connection, target.toStdString());
    try {
        frame = connection->frame(target.toStdString());
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Show Server Target"),
                             tr("Could not get %1 from %2:\n%3")
                                 .arg(target, connection->label(), QString::fromLocal8Bit(e.what())));
        return;
    }
    Mirror& m = mirrors_[name];
    if (m.connection != connection || m.target != target.toStdString()) {
        m = Mirror{};
        m.connection = connection;
        m.target = target.toStdString();
    }
    m.revision = revision;
    remote_->showFrame(name, std::move(frame), /*display=*/true);
    fetchMirrorFile(name);
    fetchMirrorSettings(name);
}

void MainWindow::serverTargetChanged(ServerConnection* connection, const QString& target,
                                     remote::TargetEvent event) {
    qCDebug(lcMirror) << "event from" << (connection ? connection->label() : QString()) << "for" << target
                      << "kind" << static_cast<int>(event) << "; mirrors:" << mirrors_.size();
    for (auto it = mirrors_.begin(); it != mirrors_.end();) {
        const auto& [name, mirror] = *it;
        if (!remote_->store().find(name.toStdString())) {   // closed here
            it = mirrors_.erase(it);
            continue;
        }
        if (mirror.connection == connection && QString::fromStdString(mirror.target) == target) {
            if (event == remote::TargetEvent::Removed) {
                const QString gone = name;
                it = mirrors_.erase(it);
                remote_->closeTarget(gone);
                statusBar()->showMessage(tr("%1 was closed on its server").arg(gone), 8000);
                continue;
            }
            if (event == remote::TargetEvent::Settings) {
                qCDebug(lcMirror) << "settings event from the server for" << name;
                fetchMirrorSettings(name);
            }
            if (event == remote::TargetEvent::Updated || event == remote::TargetEvent::Added) {
                // Coalesced: a stream of updates refetches the geometry once per pass.
                if (staleMirrors_.isEmpty()) QTimer::singleShot(100, this, &MainWindow::refreshMirrors);
                staleMirrors_.insert(name);
            }
        }
        ++it;
    }
}

void MainWindow::refreshMirrors() {
    const QSet<QString> stale = std::exchange(staleMirrors_, {});
    for (const QString& name : stale) {
        const auto it = mirrors_.find(name);
        if (it == mirrors_.end() || !it->second.connection || !remote_->store().find(name.toStdString())) continue;
        try {
            const std::uint64_t revision = serverRevision(it->second.connection, it->second.target);
            fv::Frame frame = it->second.connection->frame(it->second.target);
            it->second.revision = revision;
            remote_->showFrame(name, std::move(frame), /*display=*/false);
            fetchMirrorFile(name);   // which entry it shows now
        } catch (const remote::RemoteError& e) {
            if (e.code() != remote::RemoteError::Code::NotFound) {
                statusBar()->showMessage(tr("Could not update %1: %2").arg(name, QString::fromLocal8Bit(e.what())), 8000);
                continue;
            }
            // Gone on its server (closed while the tunnel was down, or the server restarted).
            mirrors_.erase(it);
            remote_->closeTarget(name);
            statusBar()->showMessage(tr("%1 is no longer on its server").arg(name), 8000);
        } catch (const std::exception& e) {
            statusBar()->showMessage(tr("Could not update %1: %2").arg(name, QString::fromLocal8Bit(e.what())), 8000);
        }
    }
}

std::uint64_t MainWindow::serverRevision(ServerConnection* connection, const std::string& target) {
    try {
        for (const remote::TargetSummary& t : connection->targets())
            if (t.name == target) return t.revision;
    } catch (const std::exception&) {
    }
    return 0;
}

void MainWindow::serverReconnected(ServerConnection* connection, bool restarted) {
    // Which targets changed while the tunnel was down: only those are fetched
    // again, so the others keep the tiles they have (a new frame starts empty).
    std::optional<std::vector<remote::TargetSummary>> listed;
    if (!restarted) {
        try {
            listed = connection->targets();
        } catch (const std::exception&) {   // fetch them all
        }
    }
    bool any = false;
    QStringList gone;
    for (auto& [name, mirror] : mirrors_) {
        if (mirror.connection != connection) continue;
        if (restarted) {   // a new process: what was known of the old one does not hold
            mirror.serverSettings.reset();
            mirror.hdus.reset();
            mirror.revision = 0;
        }
        bool changed = true;
        if (listed) {
            const auto t = std::find_if(listed->begin(), listed->end(),
                                        [&](const remote::TargetSummary& s) { return s.name == mirror.target; });
            if (t == listed->end()) {
                gone << name;
                continue;
            }
            changed = t->revision == 0 || t->revision != mirror.revision;
        }
        if (changed) {
            staleMirrors_.insert(name);
            any = true;
        }
        fetchMirrorSettings(name);   // settings change without a new revision
    }
    for (const QString& name : gone) {
        mirrors_.erase(name);
        remote_->closeTarget(name);
    }
    if (!gone.isEmpty())
        statusBar()->showMessage(tr("No longer on their server: %1").arg(gone.join(QStringLiteral(", "))), 8000);
    if (any) QTimer::singleShot(0, this, &MainWindow::refreshMirrors);
    if (!gone.isEmpty()) return;
    statusBar()->showMessage(restarted ? tr("Reconnected to %1, which had restarted").arg(connection->label())
                                       : tr("Reconnected to %1").arg(connection->label()),
                             5000);
}

void MainWindow::closeMirrors(ServerConnection* connection) {
    for (auto it = mirrors_.begin(); it != mirrors_.end();) {
        if (it->second.connection != connection) {
            ++it;
            continue;
        }
        const QString name = it->first;
        it = mirrors_.erase(it);
        remote_->closeTarget(name);
    }
}

MainWindow::Mirror* MainWindow::displayedMirror() {
    const remote::Target* t = remote_->displayedTarget();
    if (!t) return nullptr;
    const auto it = mirrors_.find(QString::fromStdString(t->name));
    return it == mirrors_.end() ? nullptr : &it->second;
}

const MainWindow::Mirror* MainWindow::displayedMirror() const {
    return const_cast<MainWindow*>(this)->displayedMirror();
}

namespace {

// A server's unset part means the default (no trims, no turns, the header's
// world): compare what is shown with that.
std::map<std::string, fv::Affine2D> realTurns(const std::optional<std::map<std::string, fv::Affine2D>>& turns) {
    std::map<std::string, fv::Affine2D> out;
    if (turns)
        for (const auto& [key, turn] : *turns)
            if (!(turn == fv::Affine2D{})) out.emplace(key, turn);
    return out;
}

fv::WorldSettings clientWorld(const std::optional<fv::WorldSettings>& world) {
    fv::WorldSettings w = world.value_or(fv::WorldSettings{});
    w.profile.reset();   // from instrument profiles here, never sent
    return w;
}

// The parts set in `shown` that differ from `server` (to send), or, the other
// way round, the parts a server sets that differ from what is shown.
remote::FrameSettings settingsToSend(const remote::FrameSettings& shown, const remote::FrameSettings& server) {
    remote::FrameSettings out;
    if (shown.trims && *shown.trims != server.trims.value_or(std::vector<fv::Trim>{})) out.trims = shown.trims;
    if (shown.turns && realTurns(shown.turns) != realTurns(server.turns)) out.turns = realTurns(shown.turns);
    if (shown.world && clientWorld(shown.world) != clientWorld(server.world)) out.world = clientWorld(shown.world);
    return out;
}

bool hasParts(const remote::FrameSettings& s) { return s.trims || s.turns || s.world; }

} // namespace

void MainWindow::fetchMirrorSettings(const QString& name) {
    const auto it = mirrors_.find(name);
    if (it == mirrors_.end() || !it->second.connection) return;
    const std::uint64_t fetch = ++it->second.settingsFetches;
    qCDebug(lcMirror) << "fetching the settings of" << name << "from its server";
    it->second.connection->inBackground(
        this, std::chrono::seconds(20),
        [this, name, fetch, target = it->second.target](remote::RemoteClient& client) -> std::function<void()> {
            remote::FrameSettings settings;
            try {
                settings = client.frameSettings(target).settings;
            } catch (const std::exception& e) {
                // An older server, or not answering: nothing to follow, nothing sent back.
                return [this, name, error = QString::fromLocal8Bit(e.what())] {
                    qCDebug(lcMirror) << "fetching the settings of" << name << "failed:" << error;
                    statusBar()->showMessage(
                        tr("Could not get the trims, orientation and world settings of %1 from its server: %2")
                            .arg(name, error),
                        8000);
                };
            }
            return [this, name, fetch, settings] {
                const auto m = mirrors_.find(name);
                if (m == mirrors_.end() || m->second.settingsFetches != fetch) {
                    qCDebug(lcMirror) << "settings of" << name << "fetched, but a newer fetch is under way";
                    return;
                }
                const std::string local = name.toStdString();
                const remote::Target* t = remote_->store().find(local);
                if (!t) {
                    qCDebug(lcMirror) << "settings of" << name << "fetched, but the mirror is closed";
                    return;
                }
                m->second.serverSettings = settings;
                const remote::Target* shown = remote_->displayedTarget();
                qCDebug(lcMirror) << "settings of" << name << "fetched:" << (settings.trims ? int(settings.trims->size()) : -1)
                                  << "trims," << (settings.turns ? int(settings.turns->size()) : -1) << "turns,"
                                  << (settings.world ? "world set" : "no world") << "; on screen:"
                                  << (shown && shown->name == local);
                if (shown && shown->name == local) {
                    if (hasParts(settingsToSend(settings, shownFrameSettings()))) {
                        applyClientSettings(local, settings);
                        statusBar()->showMessage(tr("Trims, orientation or world coordinates of %1 set on its server")
                                                     .arg(name),
                                                 5000);
                    }
                    remote_->storeTargetSettings(local, shownFrameSettings());
                } else {
                    remote::FrameSettings merged = t->settings;   // parts the server leaves unset stay
                    if (settings.trims) merged.trims = settings.trims;
                    if (settings.turns) merged.turns = settings.turns;
                    if (settings.world) merged.world = settings.world;
                    remote_->storeTargetSettings(local, merged);
                }
                pushMirrorSettings(name);   // what this side has that the server does not say
            };
        });
}

void MainWindow::pushMirrorSettings(const QString& name) {
    const auto it = mirrors_.find(name);
    if (it == mirrors_.end() || !it->second.connection) return;   // not a mirror
    if (!it->second.serverSettings) {
        qCDebug(lcMirror) << "settings of" << name << "changed here; not sent: the server's are not known yet";
        return;
    }
    const std::string local = name.toStdString();
    const remote::Target* t = remote_->store().find(local);
    if (!t) return;
    const remote::Target* shown = remote_->displayedTarget();
    const remote::FrameSettings here =
        shown && shown->name == local ? shownFrameSettings() : t->settings;
    remote::FrameSettingsCommand command;
    command.target = it->second.target;
    command.settings = settingsToSend(here, *it->second.serverSettings);
    if (!hasParts(command.settings)) {
        qCDebug(lcMirror) << "settings of" << name << "changed here; the server has them already";
        return;
    }
    qCDebug(lcMirror) << "sending to the server for" << name << ":" << (command.settings.trims ? "trims" : "")
                      << (command.settings.turns ? "turns" : "") << (command.settings.world ? "world" : "");
    // Taken as sent; the server's Settings event brings back what it kept.
    remote::FrameSettings& known = *it->second.serverSettings;
    if (command.settings.trims) known.trims = command.settings.trims;
    if (command.settings.turns) known.turns = command.settings.turns;
    if (command.settings.world) known.world = command.settings.world;
    it->second.connection->inBackground(
        this, std::chrono::seconds(20), [this, name, command](remote::RemoteClient& client) -> std::function<void()> {
            try {
                client.setFrameSettings(command);
                return {};
            } catch (const std::exception& e) {
                return [this, name, error = QString::fromLocal8Bit(e.what())] {
                    qCDebug(lcMirror) << "sending the settings of" << name << "failed:" << error;
                    statusBar()->showMessage(tr("Could not send the settings of %1 to its server: %2").arg(name, error),
                                             8000);
                    fetchMirrorSettings(name);   // back to what the server has
                };
            }
        });
}

void MainWindow::fetchMirrorFile(const QString& name) {
    const auto it = mirrors_.find(name);
    if (it == mirrors_.end() || !it->second.connection) return;
    Mirror& m = it->second;
    const std::uint64_t fetch = ++m.fetches;
    m.connection->inBackground(
        this, std::chrono::seconds(20),
        [this, name, fetch, target = m.target, known = m.hdus](remote::RemoteClient& client) -> std::function<void()> {
            std::string file;
            std::optional<int> hdu;
            std::shared_ptr<const remote::HduListing> hdus;
            try {
                for (const remote::TargetSummary& t : client.targets())
                    if (t.name == target && t.source.starts_with("file:")) {
                        file = t.source.substr(5);
                        hdu = t.hdu;
                    }
                if (!file.empty())
                    hdus = known && known->path == file ? known
                                                        : std::make_shared<const remote::HduListing>(client.listHdus(file));
            } catch (const std::exception&) {
                return {};   // an older server, or not answering: keep what is known
            }
            return [this, name, fetch, file, hdu, hdus] {
                const auto found = mirrors_.find(name);
                if (found == mirrors_.end() || found->second.fetches != fetch) return;   // gone, or a newer fetch
                Mirror& mirror = found->second;
                mirror.file = file;
                if (!mirror.reopening) mirror.hdu = hdu;   // else reopenMirror's answer sets it
                mirror.hdus = hdus;
                if (displayedMirror() == &mirror) {
                    showMirrorHdus();
                    updateModeActions();
                    if (mirror.hdu && imageView_->frame().empty()) selectMirrorHdu(*mirror.hdu);   // tables only: its header
                }
            };
        });
}

void MainWindow::showMirrorHdus() {
    if (const remote::Target* t = shownFileTarget()) {
        const auto listing = fileListing(t->file);
        if (listing->hdus.size() < 2) {
            hduList_->clearHdus();
            hduDock_->hide();
            return;
        }
        const QSignalBlocker blocker(hduList_);
        hduList_->setHdus(listing->hdus);
        hduList_->setDisplayedHdu(t->fileHdu.value_or(-1));
        if (!t->fileHdu) {   // the mosaic: none selected
            hduList_->setCurrentItem(nullptr);
            hduList_->clearSelection();
        }
        hduDock_->show();
        return;
    }
    const Mirror* m = displayedMirror();
    if (!m || !m->hdus || m->hdus->hdus.size() < 2) {
        hduList_->clearHdus();
        hduDock_->hide();
        return;
    }
    hduList_->setHdus(m->hdus->hdus);
    hduList_->setDisplayedHdu(m->hdu.value_or(-1));
    if (!m->hdu) {   // all of them, as one frame: none selected
        const QSignalBlocker blocker(hduList_);
        hduList_->setCurrentItem(nullptr);
        hduList_->clearSelection();
    }
    hduDock_->show();
}

void MainWindow::selectMirrorHdu(int hdu) {
    Mirror* m = displayedMirror();
    if (!m || !m->hdus || m->reopening) return;
    if (m->hdu == hdu && !imageView_->frame().empty()) {   // back from a header-only entry: the image's header again
        if (imageView_->document()) header_->setMetadata(imageView_->document()->metadata());
        return;
    }
    const auto& entries = m->hdus->hdus;
    const auto e = std::find_if(entries.begin(), entries.end(), [hdu](const io::ImageFileEntry& x) { return x.index == hdu; });
    if (e == entries.end()) return;
    if (!e->hasImageData()) {
        // Its header (a group's attributes) from the server, in the background.
        statusBar()->showMessage(e->isTable() ? tr("HDU %1 is a table of %L2 rows; a server file's tables are not shown yet")
                                                    .arg(hdu)
                                                    .arg(e->tableRows)
                                              : tr("Reading the header of %1…")
                                                    .arg(e->extName.empty() ? tr("HDU %1").arg(hdu)
                                                                            : QString::fromStdString(e->extName)),
                                 5000);
        if (!m->connection) return;
        const remote::HeaderCommand command{m->file, hdu, {}};
        m->connection->inBackground(this, std::chrono::seconds(30),
                                    [this, command, table = e->isTable()](remote::RemoteClient& client) -> std::function<void()> {
                                        std::optional<fv::Metadata> header;
                                        QString error;
                                        try {
                                            header = client.readHeader(command);
                                        } catch (const std::exception& ex) {
                                            error = QString::fromLocal8Bit(ex.what());
                                        }
                                        return [this, header, error, table] {
                                            if (header) {
                                                header_->setMetadata(*header);
                                                headerDock_->show();
                                                // "Reading the header…" is done; what is said of a table stays.
                                                if (!table) statusBar()->clearMessage();
                                            } else {
                                                statusBar()->showMessage(error.section(QLatin1Char('\n'), 0, 0), 8000);
                                            }
                                        };
                                    });
        return;
    }
    reopenMirror(QString::fromStdString(remote_->displayedTarget()->name), hdu);
}

void MainWindow::reopenMirror(const QString& name, std::optional<int> hdu) {
    const auto it = mirrors_.find(name);
    if (it == mirrors_.end() || !it->second.connection || it->second.file.empty() || it->second.reopening) return;
    Mirror& m = it->second;
    m.reopening = true;
    updateModeActions();
    statusBar()->showMessage(tr("Opening %1 of %2 on its server…").arg(hdu ? tr("HDU %1").arg(*hdu) : tr("all HDUs"), name));
    const remote::OpenFileCommand command{m.file, m.target, hdu, {}};
    // Reading a big file takes a while; the new geometry arrives with the
    // server's update event (refreshMirrors).
    m.connection->inBackground(
        this, std::chrono::minutes(2), [this, name, command](remote::RemoteClient& client) -> std::function<void()> {
            QString error;
            std::optional<int> shown;
            try {
                shown = client.openFile(command).hdu;
            } catch (const std::exception& e) {
                error = QString::fromLocal8Bit(e.what());
            }
            return [this, name, error, shown] {
                const auto found = mirrors_.find(name);
                if (found == mirrors_.end()) return;
                Mirror& mirror = found->second;
                mirror.reopening = false;
                if (error.isEmpty()) {
                    mirror.hdu = shown;
                    statusBar()->clearMessage();
                } else {
                    statusBar()->clearMessage();
                    QMessageBox box(QMessageBox::Warning, tr("Open on the server"),
                                    error.section(QLatin1Char('\n'), 0, 0), QMessageBox::Ok, this);
                    if (error.contains(QLatin1Char('\n'))) box.setDetailedText(error);
                    box.exec();
                }
                if (displayedMirror() == &mirror) showMirrorHdus();   // the bold mark, or the selection back
                updateModeActions();
            };
        });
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

namespace {
QString fromFsPath(const std::filesystem::path& path) {
#ifdef _WIN32
    return QString::fromStdWString(path.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(path.string()));
#endif
}
} // namespace

void MainWindow::reloadProfiles(bool relayout) {
    // Shipped (beside the executable), then $FV_PROFILE_PATH, then the
    // user's: a later folder's profile replaces an earlier one's.
    std::vector<std::filesystem::path> folders;
    const QDir appDir(ui::PluginManager::executableDir());   // symlinks followed
    for (const QString& rel : QString::fromUtf8(FV_PROFILE_RELATIVE_DIRS).split(u'|', Qt::SkipEmptyParts)) {
        const QString dir = QDir::cleanPath(appDir.absoluteFilePath(rel));
        if (QFileInfo(dir).isDir()) {
            folders.push_back(fsPath(dir));
            break;
        }
    }
    QStringList watched;
    for (const QString& dir : qEnvironmentVariable("FV_PROFILE_PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        folders.push_back(fsPath(dir));
        watched << dir;
    }
    folders.push_back(fv::ProfileLibrary::userDirectory());
    watched << fromFsPath(fv::ProfileLibrary::userDirectory());

    auto library = std::make_shared<fv::ProfileLibrary>(folders);
    for (const auto& problem : library->problems())
        qWarning("Profile %s not taken in: %s", qPrintable(fromFsPath(problem.file)), problem.message.c_str());

    // Watch the folders (profiles added or removed) and each file (edited in place).
    if (const QStringList old = profileWatcher_->files() + profileWatcher_->directories(); !old.isEmpty())
        profileWatcher_->removePaths(old);
    for (const QString& folder : watched)
        for (const QString& dir : {folder, QDir(folder).filePath(QStringLiteral("detectors"))}) {
            if (!QFileInfo(dir).isDir()) continue;
            profileWatcher_->addPath(dir);
            for (const QString& name : QDir(dir).entryList({QStringLiteral("*.toml")}, QDir::Files))
                profileWatcher_->addPath(QDir(dir).filePath(name));
        }
    profiles_ = std::move(library);

    if (relayout)
        if (const remote::Target* t = shownFileTarget(); t && !t->fileHdu) relayoutShown(/*forgetView=*/false);
}

} // namespace fv::app
