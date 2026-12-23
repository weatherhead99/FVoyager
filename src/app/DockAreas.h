#pragma once
// Collapsible dock areas, roughly as KDevelop does it: clicking the current
// tab of tabbed docks (or View ▸ Panels) folds the whole dock area down to
// its tab strip, leaving the image the room; clicking a tab of it again, or
// opening one of its docks from the View menu, unfolds it at the size it
// had. A dock that is on its own (no tabs) folds to its title bar, which
// unfolds it when clicked.

#include <QList>
#include <QObject>
#include <QPoint>
#include <QPointer>

#include <map>
#include <vector>

class QDockWidget;
class QMainWindow;
class QTabBar;

namespace fv::app {

class DockAreas : public QObject {
    Q_OBJECT

public:
    explicit DockAreas(QMainWindow* window);

    bool collapsed(Qt::DockWidgetArea area) const;
    void setCollapsed(Qt::DockWidgetArea area, bool collapse);
    /// Unfolds every area (e.g. before the layout is reset).
    void expandAll();
    /// Folds every area: those with open docks now, the others as soon as
    /// the program opens a dock there (opening one from the View menu
    /// shows it unfolded). For starting with the image given the room.
    void foldAll();
    /// Follows a dock: View menu toggles, moves, floating. Call for every
    /// dock of the window, including ones plugins add later.
    void watch(QDockWidget* dock);

signals:
    void collapsedChanged(Qt::DockWidgetArea area, bool collapsed);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Folded {
        QPointer<QDockWidget> dock;
        int size = 0;               ///< width (left, right) or height to unfold to
        bool emptyTitle = false;    ///< title bar replaced: the tab strip stands in
        bool verticalTitle = false; ///< vertical title bar added (left, right)
    };

    /// The docks open (not closed, not floating) in `area`.
    QList<QDockWidget*> docksIn(Qt::DockWidgetArea area) const;
    bool tabbed(QDockWidget* dock) const;
    Folded fold(QDockWidget* dock, Qt::DockWidgetArea area);
    static void unfold(const Folded& f);
    /// Shrinks or restores the docks' sizes once the layout has caught up.
    void resizeLater(const QList<QDockWidget*>& docks, const QList<int>& sizes, Qt::DockWidgetArea area);
    void watchTabBars();
    QDockWidget* dockForTab(const QTabBar* bar, int index) const;
    /// Forgets a dock that left its area (moved, floated, closed), unfolded.
    void release(QDockWidget* dock);
    int findFolded(Qt::DockWidgetArea area, const QDockWidget* dock) const;

    QMainWindow* window_;
    std::map<Qt::DockWidgetArea, std::vector<Folded>> folded_;
    std::map<Qt::DockWidgetArea, bool> foldWhenFilled_;   ///< foldAll() on an empty area: true until it folds
    bool changing_ = false;
    // A click on a tab: pressed and released on the same tab without a drag.
    QPointer<QTabBar> pressedBar_;
    int pressedTab_ = -1;
    bool pressedCurrent_ = false;
    QPoint pressedAt_;
};

} // namespace fv::app
