// MainWindow: several views in one window (docs/DESIGN.md §5, "Several views
// in one window"). The window's members about what is shown belong to the
// current view; the others' are kept in viewStates_ and swapped in when one
// becomes current.

#include "MainWindow.h"

#include "RemoteController.h"
#include "ViewArea.h"

#include "fv/core/FrameServer.h"
#include "fv/core/Roi.h"
#include "fv/core/io/ImageFile.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/HduList.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/LayerPanel.h"
#include "fv/ui/MetadataTable.h"
#include "fv/ui/RegionList.h"
#include "fv/ui/RoiPanel.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QDockWidget>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QKeyEvent>
#include <QTimer>
#include <QApplication>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fv::app {

void MainWindow::exchangeViewState(ViewState& state) {
    using std::swap;
    swap(shownKey_, state.shownKey);
    swap(previousKey_, state.previousKey);
    swap(trims_, state.trims);
    swap(trimBase_, state.trimBase);
    swap(baseRegions_, state.baseRegions);
    swap(baseUnreadable_, state.baseUnreadable);
    swap(roiStatsShown_, state.roiStatsShown);
    swap(pluginRegions_, state.pluginRegions);
    swap(trimNotes_, state.trimNotes);
}

void MainWindow::connectView(ui::ImageView* view) {
    ui::CanvasView* canvas = view->canvas();
    const auto current = [this, view] { return imageView_ == view; };

    // What every view shares.
    if (navigationCombo_)
        canvas->setNavigationMode(static_cast<ui::NavigationMode>(navigationCombo_->currentData().toInt()));
    const QSettings saved;
    if (const auto shape = fv::parseRegionShape(
            saved.value(QStringLiteral("roi/shape"), QStringLiteral("rectangle")).toString().toStdString()))
        canvas->setRoiShape(*shape);
    view->setWorldAxes(saved.value(QStringLiteral("view/worldAxes"), true).toBool());
    view->setDownsampling(
        saved.value(QStringLiteral("view/downsampling"), QStringLiteral("mean")).toString().toStdString());
    connect(canvas, &ui::CanvasView::navigationModeChanged, this, [this, canvas](ui::NavigationMode mode) {
        for (ViewPane* pane : viewArea_->views())
            if (pane->imageView()->canvas() != canvas) pane->imageView()->canvas()->setNavigationMode(mode);
        if (!navigationCombo_) return;
        const QSignalBlocker blocker(navigationCombo_);
        navigationCombo_->setCurrentIndex(navigationCombo_->findData(static_cast<int>(mode)));
        for (const auto& [m, key] : {std::pair{ui::NavigationMode::WheelZoom, "none"},
                                     std::pair{ui::NavigationMode::RightDragZoom, "zoom"},
                                     std::pair{ui::NavigationMode::RightDragContrast, "contrast"},
                                     std::pair{ui::NavigationMode::RightDragLevels, "levels"}})
            if (m == mode) QSettings().setValue(QStringLiteral("canvas/rightDrag"), QString::fromLatin1(key));
    });

    // Any view: the readout follows the cursor, wherever it is.
    connect(view, &ui::ImageView::pixelInfoChanged, pixelInfo_, &QLabel::setText);
    connect(view, &ui::ImageView::colorDragInfo, this, [this](const QString& text) {
        if (text.isEmpty()) statusBar()->clearMessage();
        else statusBar()->showMessage(text);
    });

    // The current view only: the panels show what it shows.
    connect(view, &ui::ImageView::perLayerLevelsChanged, this, [this, current](bool on) {
        if (current()) layerPanel_->setPerLayerLevels(on);
    });
    connect(view, &ui::ImageView::layerClicked, this, [this, current](std::size_t layer) {
        if (!current() || !multiLayer()) return;
        layerPanel_->selectLayer(layer);
        showLayerHeader(layer);
    });
    connect(view, &ui::ImageView::dataChanged, this, [this, current] {
        if (current()) updateRoiStats();
    });
    connect(view, &ui::ImageView::worldChanged, this, [this, current] {
        if (current()) showWorldStatus();
    });
    connect(view, &ui::ImageView::boxLevelsApplied, this, [this, current](bool applied, bool coarse) {
        if (current()) reportBoxLevels(applied, coarse);
    });
    connect(canvas, &ui::CanvasView::roiEdited, this, [this, current](const fv::Region& roi) {
        if (current()) storeRoi(roi);
    });
    connect(canvas, &ui::CanvasView::roiEditing, this, [this, current](const fv::Region& roi) {
        if (!current()) return;
        const long long w = std::llround(roi.width()), h = std::llround(roi.height());
        const QString name = QString::fromStdString(roi.name.empty() ? std::string("(new)") : roi.name);
        const auto n = [](double v) { return QString::number(v, 'f', 1); };
        if (roi.shape == fv::RegionShape::Circle)
            statusBar()->showMessage(tr("ROI %1  centre %2, %3  radius %4").arg(name, n(roi.cx), n(roi.cy), n(roi.rx)),
                                     3000);
        else if (roi.shape == fv::RegionShape::Ellipse)
            statusBar()->showMessage(tr("ROI %1  centre %2, %3  semi-axes %4 × %5  angle %6°")
                                         .arg(name, n(roi.cx), n(roi.cy), n(roi.rx), n(roi.ry), n(roi.angle)),
                                     3000);
        else
            statusBar()->showMessage(tr("ROI %1  x %2–%3, y %4–%5  (%6 × %7)")
                                         .arg(name)
                                         .arg(std::llround(roi.xMin + 0.5))
                                         .arg(std::llround(roi.xMax - 0.5))
                                         .arg(std::llround(roi.yMin + 0.5))
                                         .arg(std::llround(roi.yMax - 0.5))
                                         .arg(w)
                                         .arg(h),
                                     3000);
        // Live statistics while they are cheap: not from a server (a round
        // trip per mouse move); those update when the drag ends.
        if (!roi.name.empty() && w * h <= 4'000'000 && !fv::frameServer(imageView_->frame()))
            roiPanel_->updateRoi(roi, fv::roiStats(imageView_->frame(), roi, imageView_->plane()));
    });
    connect(canvas, &ui::CanvasView::roiSelected, this, [this, current](const QString& name) {
        if (current()) roiPanel_->selectRoi(name);
    });
    connect(canvas, &ui::CanvasView::roiDeleteRequested, this, [this, current](const QString& name) {
        if (current()) removeRois(name);
    });
    // Locks: the current view leads.
    connect(canvas, &ui::CanvasView::viewChanged, this, [this, current] {
        if (current()) syncPan();
    });
    connect(view, &ui::ImageView::displayChanged, this, [this, current] {
        if (current()) syncDisplay();
    });
    connect(view, &ui::ImageView::dataChanged, this, [this, current] {
        if (current()) syncPlane();
    });
    connect(canvas, &ui::CanvasView::cursorMoved, this, [this, view](QPointF at) {
        if (!locks_.crosshair) return;
        // In world coordinates when pan and zoom are locked so, else in frame pixels.
        std::optional<std::vector<double>> world;
        if (locks_.pan == "world") world = view->world().toWorld(at.x(), at.y(), view->plane());
        for (ViewPane* pane : viewArea_->views()) {
            ui::ImageView* other = pane->imageView();
            if (other == view) {
                other->canvas()->setCrosshair(std::nullopt);
                continue;
            }
            std::optional<QPointF> mark = at;
            if (locks_.pan == "world") {
                mark.reset();
                if (world)
                    if (const auto f = other->world().toFrame(*world)) mark = QPointF(f->first, f->second);
            }
            other->canvas()->setCrosshair(mark);
        }
    });
    connect(canvas, &ui::CanvasView::cursorLeft, this, [this] {
        for (ViewPane* pane : viewArea_->views()) pane->imageView()->canvas()->setCrosshair(std::nullopt);
    });
    // The canvas tools' actions show the current view's tools.
    const auto mirror = [this, current](QAction* const* action) {
        return [this, current, action](bool on) {
            if (!current() || !*action) return;
            const QSignalBlocker blocker(*action);
            (*action)->setChecked(on);
        };
    };
    connect(canvas, &ui::CanvasView::boxZoomToolChanged, this, mirror(&boxZoomAction_));
    connect(canvas, &ui::CanvasView::roiToolChanged, this, mirror(&roiToolAction_));
    connect(canvas, &ui::CanvasView::boxLevelsToolChanged, this, mirror(&boxLevelsAction_));
}

void MainWindow::recordShown() {
    if (shownKey_.isEmpty() || imageView_->frame().empty()) return;
    fv::ViewRecord record = captureRecord();
    if (shownKey_.startsWith(QLatin1String("target:"))) {
        const std::string name = shownKey_.mid(7).toStdString();
        rememberEntry(name, &record);   // a file's entry: for the file, between runs too
        remote_->storeTargetSettings(name, record.settings);
        record.settings = {};
    }
    records_[shownKey_] = std::move(record);
}

void MainWindow::viewSwitched(ViewPane* previous, ViewPane* current) {
    if (!current || current->imageView() == imageView_) return;
    // Put the old view's state away (it is still there: a view going away
    // makes its neighbour current first).
    recordShown();
    leaving_.reset();
    leftKey_.clear();
    ui::CanvasView* oldCanvas = imageView_->canvas();
    oldCanvas->setRoiTool(false);
    oldCanvas->setBoxZoomTool(false);
    oldCanvas->setBoxLevelsTool(false);
    if (previous) {
        ViewState& old = viewStates_[previous];
        old = ViewState{};
        if (const remote::Target* t = remote_->displayedTarget()) old.target = t->name;
        old.windowTitle = windowTitle();
        exchangeViewState(old);
    }
    // And take the new one's out.
    imageView_ = current->imageView();
    ViewState next;
    if (const auto it = viewStates_.find(current); it != viewStates_.end()) {
        next = std::move(it->second);
        viewStates_.erase(it);
    }
    const std::string target = next.target;
    const QString title = next.windowTitle;
    exchangeViewState(next);
    // A target shown there may have gone since.
    if (!target.empty() && !remote_->store().find(target)) {
        clearView();
        remote_->adoptDisplayed({});
    } else {
        remote_->adoptDisplayed(QString::fromStdString(target));
    }
    if (pluginHost_) {
        pluginHost_->setImageView(imageView_);
        pluginHost_->notifyShownEntryChanged();
    }
    refreshShownPanels();
    setWindowTitle(title.isEmpty() ? QStringLiteral("FVoyager") : title);
    syncLocks();
    if (viewArea_->views().size() > 1)
        statusBar()->showMessage(tr("View %1").arg(current->name()) +
                                     (current->title().isEmpty() ? QString() : QStringLiteral(": ") + current->title()),
                                 3000);
}

void MainWindow::refreshShownPanels() {
    if (const remote::Target* t = remote_->displayedTarget(); t && t->frame.empty() && (!t->file.empty() || displayedMirror())) {
        showFileWithoutImage();   // a file of tables only
        return;
    }
    const fv::Frame& frame = imageView_->frame();
    if (frame.layers().size() > 1) {
        layerPanel_->setFrame(frame);
        layerPanel_->setPerLayerLevels(imageView_->perLayerLevels());
        layerPanel_->selectLayer(0);
    } else {
        layerPanel_->clear();
    }
    header_->setMetadata(frame.empty() ? fv::Metadata{} : frame.layers().front().metadata());
    if (remote_->displayedTarget()) {
        showMirrorHdus();
    } else {
        hduList_->clearHdus();
    }
    regionList_->setUnreadableSections(baseUnreadable_);
    refreshRegions();
    updateModeActions();
    showWorldStatus();
    checkPluginFile();
    updateTargetList();
}

ViewPane* MainWindow::newView(bool copy) {
    const std::string target = copy && remote_->displayedTarget() ? remote_->displayedTarget()->name : std::string();
    auto* view = new ui::ImageView;
    ViewPane* pane = viewArea_->addView(view, viewArea_->freeName());
    connectView(view);
    viewArea_->setCurrent(pane);   // viewSwitched: an empty view
    if (!target.empty()) {
        // As the old view left it: its record has its levels and zoom.
        remote_->displayTarget(QString::fromStdString(target));
    }
    return pane;
}

void MainWindow::showInNewView(const QString& name) {
    if (!remote_->store().find(name.toStdString())) return;
    newView(/*copy=*/false);
    remote_->displayTarget(name);
}

void MainWindow::closeView(ViewPane* pane) {
    if (!pane || viewArea_->views().size() < 2) return;
    if (viewArea_->current() == pane) viewArea_->setCurrent(viewArea_->neighbour(pane, -1));
    viewStates_.erase(pane);
    viewArea_->removeView(pane);
    updateTargetList();
}

void MainWindow::clearOtherView(ViewPane* pane) {
    const auto it = viewStates_.find(pane);
    if (it == viewStates_.end()) return;
    it->second = ViewState{};
    pane->imageView()->setFrame(fv::Frame{});
    if (pluginHost_) pluginHost_->clearSnapshots(pane->imageView());
    pane->setTitle({});
}

QStringList MainWindow::otherViewsShowing(const std::string& name) const {
    QStringList names;
    for (ViewPane* pane : viewArea_->views()) {
        const auto it = viewStates_.find(pane);
        if (it == viewStates_.end()) continue;
        const ViewState& s = it->second;
        if (!name.empty() && s.target == name) names << pane->name();
    }
    return names;
}

void MainWindow::dropClosedTargetsFromViews() {
    std::vector<ViewPane*> gone;
    for (const auto& [pane, state] : viewStates_)
        if (!state.target.empty() && !remote_->store().find(state.target)) gone.push_back(pane);
    for (ViewPane* pane : gone) clearOtherView(pane);
}

void MainWindow::updateOtherViews(const QString& name, bool resetView, bool resetLevels) {
    const remote::Target* t = remote_->store().find(name.toStdString());
    if (!t) return;
    for (const auto& [pane, state] : viewStates_) {
        if (state.target != t->name) continue;
        ui::ImageView* view = pane->imageView();
        fv::Frame frame = t->frame;
        if (resetView) {
            view->setFrame(frame, /*resetView=*/true);
        } else {
            for (fv::Layer& layer : frame.layers())   // keep the layers hidden there
                for (const fv::Layer& old : view->frame().layers())
                    if (old.name == layer.name) layer.visible = old.visible;
            view->updateFrame(frame, resetLevels);
        }
    }
}

void MainWindow::createWindowMenu() {
    QMenu* window = windowMenu_ = menuBar()->addMenu(tr("&Window"));
    window->setToolTipsVisible(true);
    QAction* add = window->addAction(tr("&New View"), this, [this] { newView(/*copy=*/true); });
    add->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    add->setToolTip(tr("Another view of what the current one shows (a target), beside it or in a tab"));
    QAction* close = window->addAction(tr("&Close View"), this, [this] { closeView(viewArea_->current()); });
    close->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
    close->setToolTip(tr("Close the current view; what it shows stays in the Targets panel"));
    window->addAction(tr("&Rename View…"), this, [this] {
        ViewPane* pane = viewArea_->current();
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename View"), tr("Name:"), QLineEdit::Normal,
                                                   pane->name(), &ok);
        if (!ok || name.trimmed() == pane->name()) return;
        if (!viewArea_->renameView(pane, name))
            statusBar()->showMessage(tr("A view called %1 exists already.").arg(name.trimmed()), 5000);
        updateTargetList();
    });
    window->addSeparator();
    QAction* nextView = window->addAction(tr("Ne&xt View"), this, [this] {
        viewArea_->setCurrent(viewArea_->neighbour(viewArea_->current(), +1));
    });
    nextView->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab));
    QAction* previousView = window->addAction(tr("Pre&vious View"), this, [this] {
        viewArea_->setCurrent(viewArea_->neighbour(viewArea_->current(), -1));
    });
    previousView->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab));
    QAction* detach = window->addAction(tr("&Detach View"), this, [this] {
        ViewPane* pane = viewArea_->current();
        if (!pane->detached() && viewArea_->views().size() - static_cast<std::size_t>(std::count_if(
                                     viewArea_->views().begin(), viewArea_->views().end(),
                                     [](ViewPane* p) { return p->detached(); })) < 2) {
            statusBar()->showMessage(tr("The main window keeps one view: make another first (Window ▸ New View)."),
                                     6000);
            return;
        }
        viewArea_->setDetached(pane, !pane->detached());
    });
    detach->setToolTip(tr("Move the current view into a window of its own, or put it back"));
    connect(window, &QMenu::aboutToShow, this, [this, detach, close] {
        detach->setText(viewArea_->current()->detached() ? tr("&Attach View") : tr("&Detach View"));
        close->setEnabled(viewArea_->views().size() > 1);
    });

    window->addSeparator();
    QMenu* arrange = window->addMenu(tr("&Arrange"));
    arrange->setToolTipsVisible(true);
    auto* arrangeGroup = new QActionGroup(arrange);
    const std::pair<ViewArea::Arrangement, QString> arrangements[] = {
        {ViewArea::Arrangement::Tiled, tr("&Tiled")},
        {ViewArea::Arrangement::Tabs, tr("T&abs")}};
    QSettings saved;
    const bool savedTabs = saved.value(QStringLiteral("views/arrangement")).toString() == QLatin1String("tabs");
    for (const auto& [arrangement, text] : arrangements) {
        QAction* a = arrange->addAction(text);
        a->setCheckable(true);
        a->setToolTip(arrangement == ViewArea::Arrangement::Tiled ? tr("Every view at once, side by side")
                                                                  : tr("One view at a time, with a tab for each"));
        arrangeGroup->addAction(a);
        const auto mode = arrangement;
        if ((mode == ViewArea::Arrangement::Tabs) == savedTabs) {
            a->setChecked(true);
            viewArea_->setArrangement(mode);
        }
        connect(a, &QAction::triggered, this, [this, mode] {
            viewArea_->setArrangement(mode);
            QSettings().setValue(QStringLiteral("views/arrangement"),
                                 mode == ViewArea::Arrangement::Tabs ? QStringLiteral("tabs") : QStringLiteral("tiled"));
        });
    }
    arrange->addSeparator();
    auto* tilingGroup = new QActionGroup(arrange);
    const std::pair<ViewArea::Tiling, QString> tilings[] = {{ViewArea::Tiling::Grid, tr("&Grid")},
                                                             {ViewArea::Tiling::Row, tr("One &Row")},
                                                             {ViewArea::Tiling::Column, tr("One &Column")}};
    const int savedTiling = saved.value(QStringLiteral("views/tiling"), 0).toInt();
    for (const auto& [tiling, text] : tilings) {
        QAction* a = arrange->addAction(text);
        a->setCheckable(true);
        a->setToolTip(tr("How Tiled places the views"));
        tilingGroup->addAction(a);
        const auto mode = tiling;
        if (static_cast<int>(mode) == savedTiling) {
            a->setChecked(true);
            viewArea_->setTiling(mode);
        }
        connect(a, &QAction::triggered, this, [this, mode] {
            viewArea_->setTiling(mode);
            QSettings().setValue(QStringLiteral("views/tiling"), static_cast<int>(mode));
        });
    }
    arrange->addSeparator();
    arrange->addAction(tr("&Even Out"), viewArea_, &ViewArea::evenOut)->setToolTip(tr("Tiled: every view the same size again"));
    connect(arrange, &QMenu::aboutToShow, this, [this, arrangeGroup, tilingGroup] {
        // Python may have changed them.
        arrangeGroup->actions().at(static_cast<int>(viewArea_->arrangement()))->setChecked(true);
        tilingGroup->actions().at(static_cast<int>(viewArea_->tiling()))->setChecked(true);
    });


    // Blink: through the attached views, on a timer.
    blinkTimer_ = new QTimer(this);
    blinkTimer_->setInterval(saved.value(QStringLiteral("views/blinkInterval"), 500).toInt());
    connect(blinkTimer_, &QTimer::timeout, this, [this] {
        viewArea_->setCurrent(viewArea_->neighbour(viewArea_->current(), +1, /*attachedOnly=*/true));
    });
    QMenu* blink = window->addMenu(tr("&Blink"));
    blink->setToolTipsVisible(true);
    blinkAction_ = blink->addAction(tr("&Blink Views"));
    blinkAction_->setCheckable(true);
    blinkAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
    blinkAction_->setToolTip(tr("Show the views in the main window one after another, on a timer; any key or "
                                "click stops it (Ctrl+Shift+B)"));
    connect(blinkAction_, &QAction::toggled, this, &MainWindow::setBlinking);
    blink->addSeparator();
    auto* intervalGroup = new QActionGroup(blink);
    for (const int ms : {250, 500, 1000, 2000}) {
        QAction* a = blink->addAction(tr("Every %1 s").arg(QLocale().toString(ms / 1000.0)));
        a->setCheckable(true);
        intervalGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, ms] {
            blinkTimer_->setInterval(ms);
            QSettings().setValue(QStringLiteral("views/blinkInterval"), ms);
        });
    }
    connect(blink, &QMenu::aboutToShow, this, [this, intervalGroup] {
        const int ms = blinkTimer_->interval();
        for (QAction* a : intervalGroup->actions()) a->setChecked(false);
        const int index = ms <= 250 ? 0 : ms <= 500 ? 1 : ms <= 1000 ? 2 : 3;
        intervalGroup->actions().at(index)->setChecked(true);
    });

    // Lock: what the views keep in step, as ds9's Lock menu.
    QMenu* lock = window->addMenu(tr("&Lock"));
    lock->setToolTipsVisible(true);
    QMenu* pan = lock->addMenu(tr("&Pan and Zoom"));
    auto* panGroup = new QActionGroup(pan);
    const std::pair<std::string, QString> pans[] = {
        {"", tr("&Off")}, {"pixels", tr("In &Pixels")}, {"world", tr("In &World Coordinates")}};
    std::vector<std::pair<std::string, QAction*>> panActions;
    for (const auto& [key, text] : pans) {
        QAction* a = pan->addAction(text);
        a->setCheckable(true);
        panGroup->addAction(a);
        panActions.emplace_back(key, a);
        connect(a, &QAction::triggered, this, [this, k = key] {
            remote::ViewLocks l = locks_;
            l.pan = k;
            setLocks(l);
        });
    }
    struct Flag {
        bool remote::ViewLocks::*member;
        QString text;
        QString tip;
    };
    const Flag flags[] = {
        {&remote::ViewLocks::crosshair, tr("&Crosshair"), tr("Mark the cursor's place in every other view")},
        {&remote::ViewLocks::levels, tr("&Levels"), tr("Every view gets the current one's levels")},
        {&remote::ViewLocks::colors, tr("C&olours"), tr("Every view gets the current one's colour map, stretch and contrast/bias")},
        {&remote::ViewLocks::plane, tr("Cube P&lane"), tr("Every view shows the current one's cube plane")},
        {&remote::ViewLocks::sameTarget, tr("Same &Target: Levels and Colours"),
         tr("Views showing the same target share its levels, colour map, stretch and contrast/bias; off: each "
            "view of it keeps its own")}};
    std::vector<std::pair<bool remote::ViewLocks::*, QAction*>> flagActions;
    for (const Flag& f : flags) {
        QAction* a = lock->addAction(f.text);
        a->setCheckable(true);
        a->setToolTip(f.tip);
        flagActions.emplace_back(f.member, a);
        connect(a, &QAction::triggered, this, [this, member = f.member](bool on) {
            remote::ViewLocks l = locks_;
            l.*member = on;
            setLocks(l);
        });
    }
    connect(lock, &QMenu::aboutToShow, this, [this, panActions, flagActions] {
        for (const auto& [key, a] : panActions) a->setChecked(locks_.pan == key);
        for (const auto& [member, a] : flagActions) a->setChecked(locks_.*member);
    });
    locks_.pan = saved.value(QStringLiteral("views/lockPan")).toString().toStdString();
    if (locks_.pan != "pixels" && locks_.pan != "world") locks_.pan.clear();
    locks_.crosshair = saved.value(QStringLiteral("views/lockCrosshair"), false).toBool();
    locks_.levels = saved.value(QStringLiteral("views/lockLevels"), false).toBool();
    locks_.colors = saved.value(QStringLiteral("views/lockColors"), false).toBool();
    locks_.plane = saved.value(QStringLiteral("views/lockPlane"), false).toBool();
    locks_.sameTarget = saved.value(QStringLiteral("views/lockSameTarget"), true).toBool();

    // Arranging, stepping and blinking mean something from two views on;
    // detaching needs two in the main window (it keeps one).
    const auto updateEntries = [this, arrange, blink, nextView, previousView, detach] {
        std::size_t attached = 0;
        for (ViewPane* pane : viewArea_->views())
            if (!pane->detached()) ++attached;
        const bool several = viewArea_->views().size() > 1;
        arrange->menuAction()->setEnabled(attached > 1);
        blink->menuAction()->setEnabled(attached > 1);
        nextView->setEnabled(several);
        previousView->setEnabled(several);
        detach->setEnabled(viewArea_->current()->detached() || attached > 1);
    };
    connect(viewArea_, &ViewArea::viewsChanged, this, updateEntries);
    connect(viewArea_, &ViewArea::currentChanged, this, updateEntries);
    updateEntries();
}

// --- locks -------------------------------------------------------------------

void MainWindow::syncPan() {
    if (locks_.pan.empty()) return;
    ui::CanvasView* lead = imageView_->canvas();
    const QRectF rect = lead->viewRect();
    if (rect.isEmpty()) return;
    const bool world = locks_.pan == "world";
    const fv::FrameWorld& leadWorld = imageView_->world();
    QStringList unmatched;
    for (ViewPane* pane : viewArea_->views()) {
        ui::ImageView* view = pane->imageView();
        if (view == imageView_ || view->frame().empty()) continue;
        if (!world) {
            view->canvas()->setViewRect(rect);
            continue;
        }
        // The same world point in the centre, at the same world scale.
        const QPointF c = rect.center();
        const auto w0 = leadWorld.toWorld(c.x(), c.y(), imageView_->plane());
        const auto w1 = leadWorld.toWorld(c.x() + 1.0, c.y(), imageView_->plane());
        const fv::FrameWorld& other = view->world();
        std::optional<std::pair<double, double>> f0, f1;
        if (w0 && w1) {
            f0 = other.toFrame(*w0);
            f1 = other.toFrame(*w1);
        }
        if (!f0 || !f1) {
            unmatched << pane->name();
            continue;
        }
        const double scale = std::hypot(f1->first - f0->first, f1->second - f0->second);
        if (!(scale > 0) || !std::isfinite(scale)) {
            unmatched << pane->name();
            continue;
        }
        const double w = rect.width() * scale, h = rect.height() * scale;
        view->canvas()->setViewRect(QRectF(f0->first - w / 2, f0->second - h / 2, w, h));
    }
    if (!unmatched.isEmpty())
        statusBar()->showMessage(tr("Pan and zoom locked in world coordinates: view %1 has none that match, so it "
                                    "stays where it is.").arg(unmatched.join(QStringLiteral(", "))),
                                 4000);
}

void MainWindow::syncDisplay() {
    if (imageView_->frame().empty()) return;
    // Views of the same target always show it alike; Lock decides for the rest.
    const remote::Target* shown = remote_->displayedTarget();
    const std::string same = shown && locks_.sameTarget ? shown->name : std::string();
    if (!locks_.levels && !locks_.colors && (same.empty() || otherViewsShowing(same).isEmpty())) return;
    const fv::DisplaySettings& lead = imageView_->displaySettings();
    for (ViewPane* pane : viewArea_->views()) {
        ui::ImageView* view = pane->imageView();
        if (view == imageView_ || view->frame().empty()) continue;
        const auto state = viewStates_.find(pane);
        const bool sameTarget = !same.empty() && state != viewStates_.end() && state->second.target == same;
        const bool colors = locks_.colors || sameTarget, levels = locks_.levels || sameTarget;
        if (!colors && !levels) continue;
        const fv::DisplaySettings& d = view->displaySettings();
        if (colors) {
            if (!(d.colorMap == lead.colorMap)) view->setColorMap(lead.colorMap);
            if (d.stretch != lead.stretch) view->setStretch(lead.stretch);
            if (d.colorContrast != lead.colorContrast || d.colorBias != lead.colorBias)
                view->setContrastBias(lead.colorContrast, lead.colorBias);
        }
        if (levels && (d.levels.low != lead.levels.low || d.levels.high != lead.levels.high))
            view->setLevels(lead.levels);
    }
}

void MainWindow::syncPlane() {
    if (!locks_.plane) return;
    const std::size_t plane = imageView_->plane();
    for (ViewPane* pane : viewArea_->views()) {
        ui::ImageView* view = pane->imageView();
        if (view != imageView_ && view->plane() != plane && !view->frame().empty()) view->setPlane(plane);
    }
}

void MainWindow::syncLocks() {
    syncDisplay();
    syncPlane();
    syncPan();
}

void MainWindow::setLocks(const remote::ViewLocks& locks) {
    const bool crosshairOff = locks_.crosshair && !locks.crosshair;
    locks_ = locks;
    if (crosshairOff)
        for (ViewPane* pane : viewArea_->views()) pane->imageView()->canvas()->setCrosshair(std::nullopt);
    QSettings settings;
    settings.setValue(QStringLiteral("views/lockPan"), QString::fromStdString(locks_.pan));
    settings.setValue(QStringLiteral("views/lockCrosshair"), locks_.crosshair);
    settings.setValue(QStringLiteral("views/lockLevels"), locks_.levels);
    settings.setValue(QStringLiteral("views/lockColors"), locks_.colors);
    settings.setValue(QStringLiteral("views/lockPlane"), locks_.plane);
    settings.setValue(QStringLiteral("views/lockSameTarget"), locks_.sameTarget);
    syncLocks();
}

// --- blink -------------------------------------------------------------------

void MainWindow::setBlinking(bool on) {
    if (on == blinkTimer_->isActive()) return;
    if (on) {
        std::size_t attached = 0;
        for (ViewPane* pane : viewArea_->views())
            if (!pane->detached()) ++attached;
        if (attached < 2) {
            statusBar()->showMessage(tr("Blink needs two views in the main window (Window ▸ New View)."), 5000);
            if (blinkAction_) {
                const QSignalBlocker blocker(blinkAction_);
                blinkAction_->setChecked(false);
            }
            return;
        }
        blinkTiled_ = viewArea_->arrangement() == ViewArea::Arrangement::Tiled;
        if (blinkTiled_) viewArea_->setArrangement(ViewArea::Arrangement::Tabs);   // one at a time
        blinkTimer_->start();
        qApp->installEventFilter(this);
        statusBar()->showMessage(tr("Blinking: any key or click stops it."), 4000);
    } else {
        blinkTimer_->stop();
        qApp->removeEventFilter(this);
        if (blinkTiled_) viewArea_->setArrangement(ViewArea::Arrangement::Tiled);
        blinkTiled_ = false;
    }
    if (blinkAction_) {
        const QSignalBlocker blocker(blinkAction_);
        blinkAction_->setChecked(on);
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (blinkTimer_ && blinkTimer_->isActive()) {
        if (event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            const QKeySequence pressed(key->keyCombination());
            // The Blink shortcut itself toggles it (the action stops it).
            if (!(blinkAction_ && blinkAction_->shortcut() == pressed) && key->key() != Qt::Key_Shift &&
                key->key() != Qt::Key_Control && key->key() != Qt::Key_Alt && key->key() != Qt::Key_Meta)
                setBlinking(false);
        } else if (event->type() == QEvent::MouseButtonPress) {
            setBlinking(false);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// --- Python ------------------------------------------------------------------

namespace {
const char* arrangementName(ViewArea::Arrangement a) {
    switch (a) {
    case ViewArea::Arrangement::Tiled: return "tiled";
    case ViewArea::Arrangement::Tabs: return "tabs";
    }
    return "tiled";
}
const char* tilingName(ViewArea::Tiling t) {
    switch (t) {
    case ViewArea::Tiling::Grid: return "grid";
    case ViewArea::Tiling::Row: return "row";
    case ViewArea::Tiling::Column: return "column";
    }
    return "grid";
}
} // namespace

ViewPane* MainWindow::viewNamed(const std::string& name) const {
    if (name.empty()) return viewArea_->current();
    if (ViewPane* pane = viewArea_->find(QString::fromStdString(name))) return pane;
    throw remote::RemoteError(remote::RemoteError::Code::NotFound, "no view named '" + name + "'");
}

remote::ViewsState MainWindow::viewsState() const {
    remote::ViewsState state;
    for (ViewPane* pane : viewArea_->views()) {
        remote::ViewInfo info;
        info.name = pane->name().toStdString();
        info.current = pane == viewArea_->current();
        info.detached = pane->detached();
        if (info.current) {
            if (const remote::Target* t = remote_->displayedTarget()) info.target = t->name;
        } else if (const auto it = viewStates_.find(pane); it != viewStates_.end()) {
            info.target = it->second.target;
        }
        state.views.push_back(std::move(info));
    }
    state.arrangement = arrangementName(viewArea_->arrangement());
    state.tiling = tilingName(viewArea_->tiling());
    state.locks = locks_;
    state.blinking = blinkTimer_->isActive();
    state.blinkInterval = blinkTimer_->interval() / 1000.0;
    return state;
}

remote::ViewsState MainWindow::viewsRequest(const remote::ViewsCommand& command) {
    using Action = remote::ViewsCommand::Action;
    using remote::RemoteError;
    const auto needTarget = [this](const std::string& name) {
        if (!remote_->store().find(name)) throw RemoteError(RemoteError::Code::NotFound, "no target named '" + name + "'");
    };
    switch (command.action) {
    case Action::List:
        break;
    case Action::New:
        if (!command.target.empty()) needTarget(command.target);
        newView(/*copy=*/false);
        if (!command.target.empty()) remote_->displayTarget(QString::fromStdString(command.target));
        break;
    case Action::Close: {
        ViewPane* pane = viewNamed(command.view);
        if (viewArea_->views().size() < 2) throw RemoteError(RemoteError::Code::BadRequest, "the last view cannot be closed");
        closeView(pane);
        break;
    }
    case Action::Show: {
        needTarget(command.target);
        ViewPane* pane = viewNamed(command.view);
        viewArea_->setCurrent(pane);
        remote_->displayTarget(QString::fromStdString(command.target));
        break;
    }
    case Action::Current:
        viewArea_->setCurrent(viewNamed(command.view));
        break;
    case Action::Arrange: {
        if (!command.arrangement.empty()) {
            std::optional<ViewArea::Arrangement> a;
            for (const auto x : {ViewArea::Arrangement::Tiled, ViewArea::Arrangement::Tabs})
                if (command.arrangement == arrangementName(x)) a = x;
            if (!a) throw RemoteError(RemoteError::Code::BadRequest, "arrangement must be tiled or tabs");
            viewArea_->setArrangement(*a);
            QSettings().setValue(QStringLiteral("views/arrangement"), QString::fromLatin1(arrangementName(*a)));
        }
        if (!command.tiling.empty()) {
            std::optional<ViewArea::Tiling> t;
            for (const auto x : {ViewArea::Tiling::Grid, ViewArea::Tiling::Row, ViewArea::Tiling::Column})
                if (command.tiling == tilingName(x)) t = x;
            if (!t) throw RemoteError(RemoteError::Code::BadRequest, "tiling must be grid, row or column");
            viewArea_->setTiling(*t);
            QSettings().setValue(QStringLiteral("views/tiling"), static_cast<int>(*t));
        }
        break;
    }
    case Action::Detach: {
        ViewPane* pane = viewNamed(command.view);
        viewArea_->setDetached(pane, command.on);
        if (pane->detached() != command.on)
            throw RemoteError(RemoteError::Code::BadRequest, "the main window keeps one view: make another first");
        break;
    }
    case Action::Rename: {
        ViewPane* pane = viewNamed(command.view);
        if (!viewArea_->renameView(pane, QString::fromStdString(command.name)))
            throw RemoteError(RemoteError::Code::BadRequest,
                              "'" + command.name + "' is empty or the name of another view");
        updateTargetList();
        break;
    }
    case Action::Lock: {
        const std::string& pan = command.locks.pan;
        if (!pan.empty() && pan != "pixels" && pan != "world")
            throw RemoteError(RemoteError::Code::BadRequest, "pan must be '', 'pixels' or 'world'");
        setLocks(command.locks);
        break;
    }
    case Action::Blink:
        if (command.interval < 0) throw RemoteError(RemoteError::Code::BadRequest, "the interval must be positive");
        if (command.interval > 0) {
            blinkTimer_->setInterval(std::max(50, static_cast<int>(std::lround(command.interval * 1000))));
            QSettings().setValue(QStringLiteral("views/blinkInterval"), blinkTimer_->interval());
        }
        setBlinking(command.on);
        if (command.on && !blinkTimer_->isActive())
            throw RemoteError(RemoteError::Code::BadRequest, "blink needs two views in the main window");
        break;
    }
    return viewsState();
}

} // namespace fv::app
