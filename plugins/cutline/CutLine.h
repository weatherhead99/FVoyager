#pragma once
// Cut-line plugin: draw lines on the image and plot the pixel values along
// them (optionally averaged over a width). Lines are in frame coordinates
// with their ends on pixel centres; they stay when another image is shown.
// A line drawn on one layer can be repeated on every other, at the same place
// in the order its pixels were read (one line for each amplifier). It is
// measured on what the view shows, or on the targets chosen for it, at the
// same pixels of each.

#include "fv/core/Analysis.h"
#include "fv/core/Series.h"
#include "fv/ui/plugin/CanvasTool.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"

#include <QByteArray>
#include <QColor>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QWidget>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QTreeWidgetItem;
class QSpinBox;
class QToolButton;

namespace fv::ui {
class CurveList;
class SeriesPlot;
class TargetPicker;
}

namespace fv::plugins::cutline {

/// A line repeated on another layer, or measured on another target.
struct Copy {
    QString target;                     ///< one of the line's; empty: what the view shows
    std::optional<std::size_t> layer;   ///< index in the frame; none: where the line is, on that target
    QString key;                        ///< the same one in another image, and after changes
    QString name;                       ///< for the user
    QString under;                      ///< without `layer`, repeated on others: the one the line lies on there
    bool closed = false;                ///< its target is; the profile is the last one
    QPointF p0, p1;
    QColor color;
    fv::LineProfile profile;
    QString error;
};

struct CutLine {
    QString name;
    QPointF p0;
    QPointF p1;
    int width = 1;                                   ///< pixels across, odd
    fv::ProfileReduce reduce = fv::ProfileReduce::Mean;
    QColor color;
    bool onImage = true;                             ///< drawn on the image (and editable there)
    bool inPlot = true;                              ///< its profile is plotted
    bool everyLayer = false;                         ///< repeated on the frame's other layers
    bool layerColors = false;                        ///< the copies have colours of their own, not the line's
    std::set<QString> unplotted;                     ///< keys of the copies left out of the plot
    std::vector<QString> targets;                    ///< measured on these; none: on what the view shows
    // Filled by the plugin:
    fv::LineProfile profile;
    QString layer;                                   ///< with everyLayer: the layer it was drawn on; empty: none there
    QString target;                                  ///< the profile's: the first of `targets`, or the one shown
    bool closed = false;                             ///< that one is; the profile is the last one
    std::vector<Copy> copies;                        ///< on each other visible layer and target
    QString error;                                   ///< why the profile is empty (e.g. a server's error)
};

/// A part of a line: the line itself (copy -1) or one of its copies.
struct Part {
    int copy = -1;
    QPointF p0, p1;
    QColor color;
    bool own = false;   ///< where the line itself is, not on another layer
};
/// What a view of `target` draws of `line`; `followed`: whether lines not
/// kept to targets are measured on what that view shows.
std::vector<Part> partsOn(const CutLine& line, const QString& target, bool followed);

class Model : public QObject {
    Q_OBJECT

public:
    const std::vector<CutLine>& lines() const { return lines_; }
    const CutLine* line(int index) const;
    /// The selected line, or the main one of several: the one with handles,
    /// which the controls show; -1: none.
    int selected() const { return selected_; }
    const std::set<int>& selection() const { return selection_; }

    /// Adds a line (name "cutN" and a colour if unset); returns its index.
    int add(CutLine line);
    /// Replaces geometry and settings (not the profile).
    void set(int index, const CutLine& line);
    void remove(int index) { remove(std::set<int>{index}); }
    void remove(const std::set<int>& indices);
    void clear();
    void select(int index);   ///< it alone; -1: none
    void select(std::set<int> indices, int main);
    void setProfile(int index, fv::LineProfile profile, QString error = {});
    /// Where line `index` is measured: the target, the layer it lies on
    /// (when repeated on others), and its copies. Those on the same layer and
    /// target keep their profiles until new ones arrive. True if others are
    /// listed now.
    bool setPlaces(int index, QString target, bool closed, QString layer, std::vector<Copy> copies);
    /// Of line `index`'s copy with this key and layer, if it (still) has one.
    void setCopyProfile(int index, const QString& key, std::optional<std::size_t> layer, fv::LineProfile profile, QString error);
    void renameTarget(const QString& from, const QString& to);
    /// Makes the copies lines of their own.
    void separate(int index);

signals:
    /// Lines were added, removed or edited (profiles need recomputing).
    void changed();
    void selectionChanged(int index);
    /// Copies moved, came or went.
    void copiesChanged(bool relisted);
    /// Profiles were recomputed.
    void profilesChanged();

private:
    std::vector<CutLine> lines_;
    int selected_ = -1;         // in selection_
    std::set<int> selection_;
    int nextNumber_ = 1;
};

class Tool : public fv::ui::CanvasTool {
    Q_OBJECT

public:
    explicit Tool(Model* model, QObject* parent = nullptr);

    /// A point marked on a line, or on one of its copies, in its colour.
    struct Marker {
        QPointF at;   ///< in the frame
        QColor color;
    };
    /// The points marked (from hovering the plot).
    void setMarkers(std::vector<Marker> markers);
    const std::vector<Marker>& markers() const { return markers_; }
    /// A line (copy -1) or one of its copies, by index.
    using Index = std::pair<int, int>;
    /// Draws all but these in grey; nullopt: each in its colour.
    void setStandOut(std::optional<std::set<Index>> parts);
    const std::optional<std::set<Index>>& standOut() const { return standOut_; }
    /// The target the current view shows: lines kept to others are not drawn.
    void setTarget(const QString& target);
    std::vector<Part> parts(const CutLine& line) const { return partsOn(line, target_, true); }

    bool mousePress(const fv::ui::CanvasMouseEvent& event) override;
    void mouseMove(const fv::ui::CanvasMouseEvent& event) override;
    void mouseRelease(const fv::ui::CanvasMouseEvent& event) override;
    void cancelDrag() override;
    std::optional<Qt::CursorShape> hoverCursor(const fv::ui::CanvasMouseEvent& event) override;
    bool keyPress(QKeyEvent* event) override;
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const override;
    /// The lines as they are now that are measured on `target`.
    fv::ui::CanvasTool* snapshot(const QString& target) const override;

    /// Whether a new line is being dragged out.
    bool isDrawing() const { return drag_ && drag_->handle == Handle::New; }

    /// A click on the canvas outside any line deselects.
    void canvasClicked(QPointF frame);

signals:
    /// A new line was dragged out to its end.
    void lineDrawn();

private:
    enum class Handle { None, Start, End, Body, New };
    struct Hit {
        Handle handle = Handle::None;
        int index = -1;
    };
    Hit hitTest(QPointF screen) const;

    Model* model_;
    struct Drag {
        Handle handle = Handle::None;
        int index = -1;
        CutLine original;
        QPointF pressFrame;
        QPointF pressScreen;
    };
    std::optional<Drag> drag_;
    std::optional<std::set<Index>> standOut_;
    QString target_;
    std::vector<Marker> markers_;
};

/// A line's profile, or that of one of its copies, against the distance along it.
fv::Series profileSeries(const CutLine& line, const Copy* copy = nullptr);

class Panel : public QWidget {
    Q_OBJECT

public:
    Panel(Model* model, Tool* tool, QWidget* parent = nullptr);

public slots:
    /// Whether it can be seen: not closed, nor behind another tab. While it
    /// can, Grey Others greys the lines on the image too.
    void setOnScreen(bool on);
    void setTargets(std::vector<QString> open);   ///< those to choose from

signals:
    /// Right-click ▸ FFT of a line: show its profile's spectrum.
    void fftRequested(const QString& lineName);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();          ///< list and plot after lines changed
    void updatePlot();       ///< curves from the profiles
    void showSelected();     ///< controls for the selected line
    /// Changes every selected line.
    void editSelected(const std::function<void(CutLine&)>& change);
    void chooseColor();      ///< for them
    /// Whether copy `copy` of line `line` (-1: the line) stands out: selected,
    /// or, a copy, its line is.
    bool standsOut(int line, int copy) const;
    void greyLines();        ///< on the image, as in the plot
    void deleteSelected();   ///< a copy selected without its line is only left out of the plot
    void listPicked();
    std::set<int> pickedLines() const;   ///< those selected in the list, or with a copy that is
    void listItemChanged(QTreeWidgetItem* item, int column);
    int lineOf(const QTreeWidgetItem* item) const;   ///< its own or its copy's; -1: none

    Model* model_;
    Tool* tool_;
    fv::ui::CurveList* list_ = nullptr;
    QSpinBox* width_ = nullptr;
    QComboBox* reduce_ = nullptr;
    QCheckBox* everyLayer_ = nullptr;
    QCheckBox* layerColors_ = nullptr;
    fv::ui::TargetPicker* targets_ = nullptr;
    std::vector<QString> openTargets_;
    bool onScreen_ = false;
    QToolButton* delete_ = nullptr;
    QToolButton* clear_ = nullptr;
    QToolButton* copy_ = nullptr;
    QToolButton* export_ = nullptr;
    QLabel* info_ = nullptr;
    fv::ui::SeriesPlot* plot_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "cutline.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    void scheduleProfiles();
    /// Where each line is measured: the copies of those repeated on every
    /// layer and of those with several targets.
    void placeCopies();
    void targetsChanged();
    /// For a server's target in the background (applied when they arrive)
    /// unless `wait`.
    void computeProfiles(bool wait = false);
    /// Profiles are needed now (remote API, data series).
    void ensureProfiles();
    /// Offers each line's profile as a data series ("cutline:<name>"), a
    /// copy's as "cutline:<name>:<layer>".
    void publishSeries();

    fv::ui::PluginHost* host_ = nullptr;
    Model model_;
    Tool* tool_ = nullptr;
    QAction* action_ = nullptr;
    bool profilesQueued_ = false;
    std::map<QString, QByteArray> stamps_;   ///< of the targets lines are kept to, when last measured
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: sampled off the GUI thread
    std::vector<QString> seriesIds_;   // offered to other plugins
};

} // namespace fv::plugins::cutline
