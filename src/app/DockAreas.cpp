#include "DockAreas.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QEvent>
#include <QMainWindow>
#include <QMouseEvent>
#include <QTabBar>
#include <QTimer>

namespace fv::app {

namespace {

bool across(Qt::DockWidgetArea area) { return area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea; }

QString plainTitle(QString text) { return text.remove(QLatin1Char('&')); }

/// A press and release close together: a click, not a drag.
bool isClick(const QPoint& pressedAt, const QMouseEvent* release) {
    return (release->globalPosition().toPoint() - pressedAt).manhattanLength() < QApplication::startDragDistance();
}

/// A folded tabbed dock's title bar: nothing, zero high. A bare QWidget has
/// no size hint (-1 x -1), and QDockWidget takes the hint's height as the
/// title's, so its minimum size came out negative (Qt warned on start-up).
class EmptyTitleBar : public QWidget {
public:
    using QWidget::QWidget;
    QSize sizeHint() const override { return {0, 0}; }
    QSize minimumSizeHint() const override { return {0, 0}; }
};

} // namespace

DockAreas::DockAreas(QMainWindow* window) : QObject(window), window_(window) {
    window_->installEventFilter(this);   // tab bars appear as docks are tabbed
}

bool DockAreas::collapsed(Qt::DockWidgetArea area) const { return folded_.count(area) > 0; }

QList<QDockWidget*> DockAreas::docksIn(Qt::DockWidgetArea area) const {
    QList<QDockWidget*> out;
    for (QDockWidget* d : window_->findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly))
        if (!d->isFloating() && window_->dockWidgetArea(d) == area && d->toggleViewAction()->isChecked()) out << d;
    return out;
}

bool DockAreas::tabbed(QDockWidget* dock) const {
    for (QDockWidget* other : window_->tabifiedDockWidgets(dock))
        if (other->toggleViewAction()->isChecked()) return true;
    return false;
}

DockAreas::Folded DockAreas::fold(QDockWidget* dock, Qt::DockWidgetArea area) {
    Folded f;
    f.dock = dock;
    if (dock->isVisible()) f.size = across(area) ? dock->width() : dock->height();
    if (QWidget* content = dock->widget()) content->hide();
    if (tabbed(dock)) {
        if (!dock->titleBarWidget()) {
            dock->setTitleBarWidget(new EmptyTitleBar(dock));   // no title: the tabs say which is which
            f.emptyTitle = true;
        }
    } else if (across(area) && !dock->features().testFlag(QDockWidget::DockWidgetVerticalTitleBar)) {
        dock->setFeatures(dock->features() | QDockWidget::DockWidgetVerticalTitleBar);
        f.verticalTitle = true;
    }
    return f;
}

void DockAreas::unfold(const Folded& f) {
    if (!f.dock) return;
    if (QWidget* content = f.dock->widget()) content->show();
    if (f.emptyTitle) {
        QWidget* title = f.dock->titleBarWidget();
        f.dock->setTitleBarWidget(nullptr);
        delete title;
    }
    if (f.verticalTitle) f.dock->setFeatures(f.dock->features() & ~QDockWidget::DockWidgetVerticalTitleBar);
}

void DockAreas::resizeLater(const QList<QDockWidget*>& docks, const QList<int>& sizes, Qt::DockWidgetArea area) {
    if (docks.isEmpty()) return;
    QList<QPointer<QDockWidget>> guarded;
    for (QDockWidget* d : docks) guarded << d;
    const Qt::Orientation orientation = across(area) ? Qt::Horizontal : Qt::Vertical;
    QTimer::singleShot(0, this, [this, guarded, sizes, orientation] {
        QList<QDockWidget*> live;
        QList<int> liveSizes;
        for (qsizetype i = 0; i < guarded.size() && i < sizes.size(); ++i)
            if (guarded[i] && !guarded[i]->isFloating()) {
                live << guarded[i];
                liveSizes << sizes[i];
            }
        if (!live.isEmpty()) window_->resizeDocks(live, liveSizes, orientation);
    });
}

void DockAreas::setCollapsed(Qt::DockWidgetArea area, bool collapse) {
    if (collapse == collapsed(area)) return;
    watchTabBars();
    if (collapse) {
        const QList<QDockWidget*> docks = docksIn(area);
        if (docks.isEmpty()) return;
        std::vector<Folded> list;
        changing_ = true;
        for (QDockWidget* d : docks) list.push_back(fold(d, area));
        changing_ = false;
        folded_[area] = std::move(list);
        resizeLater(docks, QList<int>(docks.size(), 1), area);   // down to the minimum
    } else {
        const auto it = folded_.find(area);
        const std::vector<Folded> list = std::move(it->second);
        folded_.erase(it);
        QList<QDockWidget*> docks;
        QList<int> sizes;
        changing_ = true;
        for (const Folded& f : list) {
            unfold(f);
            if (f.dock && f.size > 0 && f.dock->toggleViewAction()->isChecked()) {
                docks << f.dock;
                sizes << f.size;
            }
        }
        changing_ = false;
        resizeLater(docks, sizes, area);
    }
    emit collapsedChanged(area, collapse);
}

void DockAreas::expandAll() {
    foldWhenFilled_.clear();
    while (!folded_.empty()) setCollapsed(folded_.begin()->first, false);
}

void DockAreas::foldAll() {
    for (Qt::DockWidgetArea area : {Qt::LeftDockWidgetArea, Qt::RightDockWidgetArea, Qt::TopDockWidgetArea,
                                    Qt::BottomDockWidgetArea}) {
        if (collapsed(area)) continue;
        if (docksIn(area).isEmpty()) foldWhenFilled_[area] = true;
        else setCollapsed(area, true);
    }
}

int DockAreas::findFolded(Qt::DockWidgetArea area, const QDockWidget* dock) const {
    const auto it = folded_.find(area);
    if (it == folded_.end()) return -1;
    for (std::size_t i = 0; i < it->second.size(); ++i)
        if (it->second[i].dock == dock) return static_cast<int>(i);
    return -1;
}

void DockAreas::release(QDockWidget* dock) {
    for (auto it = folded_.begin(); it != folded_.end(); ++it) {
        const int i = findFolded(it->first, dock);
        if (i < 0) continue;
        unfold(it->second[static_cast<std::size_t>(i)]);
        it->second.erase(it->second.begin() + i);
        if (it->second.empty()) {
            const Qt::DockWidgetArea area = it->first;
            folded_.erase(it);
            emit collapsedChanged(area, false);
        }
        return;
    }
}

void DockAreas::watch(QDockWidget* dock) {
    dock->installEventFilter(this);   // clicks on a folded dock's title bar
    // The View menu entry (and its shortcut) closes a panel only when it is
    // in front: one behind another's tab, or in a folded area, is brought
    // forward instead. This replaces QDockWidget's own handler, which
    // closes it whenever it is open.
    QAction* toggle = dock->toggleViewAction();
    disconnect(toggle, &QAction::triggered, dock, nullptr);
    connect(toggle, &QAction::triggered, this, [this, dock, toggle](bool on) {
        const Qt::DockWidgetArea area = window_->dockWidgetArea(dock);
        const bool folded = !dock->isFloating() && collapsed(area);
        if (!on && !dock->isHidden() && !folded && !dock->visibleRegion().isEmpty()) {
            dock->close();   // in front: close it, as Qt's own handler does
            return;
        }
        if (!on) toggle->setChecked(true);   // open, but behind a tab or folded: stays open
        if (dock->isHidden()) dock->show();
        dock->raise();   // the dock asked for comes to the front of its tabs
        foldWhenFilled_.erase(area);   // asked for: shown unfolded
        if (folded) setCollapsed(area, false);
    });
    connect(dock, &QDockWidget::visibilityChanged, this, [this, dock](bool visible) {
        // A dock shown in a folded area by the program (not from the View
        // menu, which unfolds the area right after): fold it too.
        if (!visible || changing_ || dock->isFloating()) return;
        const Qt::DockWidgetArea area = window_->dockWidgetArea(dock);
        if (foldWhenFilled_.count(area)) {
            // The first docks the program opens in an area foldAll() left
            // empty: fold them once they are all in (after a View-menu
            // toggle, which unfolds, has had its say).
            QTimer::singleShot(0, this, [this, area] {
                if (foldWhenFilled_.erase(area) && !collapsed(area)) setCollapsed(area, true);
            });
            return;
        }
        if (!collapsed(area) || findFolded(area, dock) >= 0) return;
        changing_ = true;
        folded_[area].push_back(fold(dock, area));
        changing_ = false;
        resizeLater({dock}, {1}, area);
    });
    connect(dock, &QDockWidget::dockLocationChanged, this, [this, dock] {
        if (!changing_) release(dock);
    });
    connect(dock, &QDockWidget::topLevelChanged, this, [this, dock](bool floating) {
        if (floating) release(dock);
    });
}

void DockAreas::watchTabBars() {
    for (QTabBar* bar : window_->findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (bar->property("fvDockAreas").toBool()) continue;
        bar->setProperty("fvDockAreas", true);
        bar->installEventFilter(this);
    }
}

QDockWidget* DockAreas::dockForTab(const QTabBar* bar, int index) const {
    const QString text = plainTitle(bar->tabText(index));
    for (QDockWidget* d : window_->findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly))
        if (!d->isFloating() && plainTitle(d->windowTitle()) == text) return d;
    return nullptr;
}

bool DockAreas::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window_) {
        if (event->type() == QEvent::ChildPolished) watchTabBars();
        return false;
    }
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease) return false;
    const auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() != Qt::LeftButton) return false;

    if (auto* bar = qobject_cast<QTabBar*>(watched)) {
        const int tab = bar->tabAt(mouse->position().toPoint());
        if (type == QEvent::MouseButtonPress) {
            pressedBar_ = bar;
            pressedTab_ = tab;
            pressedCurrent_ = tab >= 0 && tab == bar->currentIndex();
            pressedAt_ = mouse->globalPosition().toPoint();
            return false;
        }
        const bool click = pressedBar_ == bar && pressedTab_ >= 0 && tab == pressedTab_ && isClick(pressedAt_, mouse);
        const bool wasCurrent = pressedCurrent_;
        pressedBar_ = nullptr;
        pressedTab_ = -1;
        if (!click) return false;
        if (QDockWidget* dock = dockForTab(bar, tab)) {
            const Qt::DockWidgetArea area = window_->dockWidgetArea(dock);
            if (collapsed(area)) setCollapsed(area, false);   // any tab unfolds
            else if (wasCurrent) setCollapsed(area, true);    // the current one folds
        }
        return false;
    }

    if (auto* dock = qobject_cast<QDockWidget*>(watched)) {
        // A folded dock on its own is all title bar: a click unfolds it.
        if (type == QEvent::MouseButtonPress) {
            pressedAt_ = mouse->globalPosition().toPoint();
            return false;
        }
        const Qt::DockWidgetArea area = window_->dockWidgetArea(dock);
        if (!dock->isFloating() && findFolded(area, dock) >= 0 && isClick(pressedAt_, mouse))
            setCollapsed(area, false);
    }
    return false;
}

} // namespace fv::app
