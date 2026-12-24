#pragma once

// Several image views in the window's centre (docs/DESIGN.md §5, "Several
// views in one window"): all in a grid, a row or a column (Tiled), or one
// at a time with a tab each (Tabs); a view can also be detached into a
// window of its own. With one view in the window, both show just it. One levels panel beside the area shows the current view's.
//
// The area only arranges views; what they show is the window's business.

#include <QByteArray>
#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>
#include <map>
#include <vector>

class QAction;
class QLabel;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QToolButton;

namespace fv::ui {
class ImageView;
}

namespace fv::app {

class ViewArea;

/// One view: its ImageView under a caption (name and what it shows, with
/// detach and close buttons). Lives in the area or, detached, in a window
/// of its own.
class ViewPane : public QWidget {
    Q_OBJECT

public:
    ui::ImageView* imageView() const { return view_; }
    QString name() const { return name_; }
    /// What the caption says after the name, e.g. the image shown.
    QString title() const { return title_; }
    void setTitle(const QString& title);
    bool detached() const { return detached_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    friend class ViewArea;
    ViewPane(ViewArea* area, ui::ImageView* view, const QString& name);
    void setName(const QString& name);
    void updateCaption();
    /// Watches the view's widgets for clicks and focus (made current).
    void watch(QWidget* widget);

    ViewArea* area_;
    ui::ImageView* view_;
    QString name_;
    QString title_;
    bool detached_ = false;
    QWidget* caption_ = nullptr;
    QLabel* label_ = nullptr;
    QToolButton* detachButton_ = nullptr;
    QToolButton* closeButton_ = nullptr;
    QWidget* levelsPanel_ = nullptr;   // the view's, in the area's stack
    QWidget* window_ = nullptr;        // the top-level window while detached
    bool marked_ = false;              // the current view, with others shown
};

class ViewArea : public QWidget {
    Q_OBJECT

public:
    enum class Arrangement { Tiled, Tabs };
    enum class Tiling { Grid, Row, Column };   ///< Row: side by side; Column: one above another

    explicit ViewArea(QWidget* parent = nullptr);
    ~ViewArea() override;

    /// Adds a view (taking it, and moving its levels panel beside the area)
    /// named `name`; it is not made current.
    ViewPane* addView(ui::ImageView* view, const QString& name);
    /// Removes and deletes a view; the last one cannot be removed. If it was
    /// current, its neighbour becomes current first.
    bool removeView(ViewPane* pane);
    const std::vector<ViewPane*>& views() const { return views_; }
    ViewPane* find(const QString& name) const;
    /// "1", "2", ...: the lowest number not in use.
    QString freeName() const;
    bool renameView(ViewPane* pane, const QString& name);

    ViewPane* current() const { return current_; }
    void setCurrent(ViewPane* pane);
    /// The next (step +1) or previous (-1) view in order, wrapping; attached
    /// views only when `attachedOnly`.
    ViewPane* neighbour(ViewPane* from, int step, bool attachedOnly = false) const;

    Arrangement arrangement() const { return arrangement_; }
    void setArrangement(Arrangement arrangement);
    Tiling tiling() const { return tiling_; }
    void setTiling(Tiling tiling);
    /// Tiled: makes every view the same size again.
    void evenOut();

    /// Moves a view into a top-level window of its own, or back.
    void setDetached(ViewPane* pane, bool detached);

    /// Whether `pane` can be seen: attached and shown by the arrangement,
    /// or detached.
    bool isShown(const ViewPane* pane) const;

    /// The window's actions, added to a detached view's window so their
    /// shortcuts work there too.
    void setWindowActions(std::function<QList<QAction*>()> actions) { windowActions_ = std::move(actions); }

signals:
    /// The current view changed (`previous` may be null, or already gone
    /// when it was removed).
    void currentChanged(ViewPane* previous, ViewPane* current);
    /// The user asked to close a view (its caption button).
    void closeRequested(ViewPane* pane);
    /// Views were added, removed, renamed, reordered, detached or attached.
    void viewsChanged();
    void arrangementChanged();

private:
    friend class ViewPane;
    void relayout();
    QWidget* buildGrid(const std::vector<ViewPane*>& panes);
    void updateMarks();
    void updateTabs();
    std::vector<ViewPane*> attached() const;
    /// The attached view Tabs shows.
    ViewPane* shownAttached() const;

    std::vector<ViewPane*> views_;
    ViewPane* current_ = nullptr;
    Arrangement arrangement_ = Arrangement::Tiled;
    Tiling tiling_ = Tiling::Grid;
    QTabBar* tabs_ = nullptr;
    QWidget* holder_ = nullptr;          // where the arranged views go
    QPointer<QWidget> layoutRoot_;       // the current grid of splitters (Tiled)
    QStackedWidget* levels_ = nullptr;   // the current view's levels panel
    ViewPane* lastAttached_ = nullptr;   // the attached view last current
    bool updatingTabs_ = false;
    std::function<QList<QAction*>()> windowActions_;
    std::map<QString, QByteArray> detachedGeometry_;   // by view name, this run
};

} // namespace fv::app
