#pragma once
// Cut-line plugin: draw lines on the image and plot the pixel values along
// them (optionally averaged over a width). Lines are in frame coordinates
// with their ends on pixel centres; they stay when another image is shown.

#include "fv/core/Analysis.h"
#include "fv/core/Series.h"
#include "fv/ui/plugin/CanvasTool.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"

#include <QColor>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

class QAction;
class QComboBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;
class QSpinBox;
class QToolButton;

namespace fv::ui {
class SeriesPlot;
}

namespace fv::plugins::cutline {

struct CutLine {
    QString name;
    QPointF p0;
    QPointF p1;
    int width = 1;                                   ///< pixels across, odd
    fv::ProfileReduce reduce = fv::ProfileReduce::Mean;
    QColor color;
    bool onImage = true;                             ///< drawn on the image (and editable there)
    bool inPlot = true;                              ///< its profile is plotted
    fv::LineProfile profile;                         ///< filled by the plugin
    QString error;                                   ///< why the profile is empty (e.g. a server's error)
};

class Model : public QObject {
    Q_OBJECT

public:
    const std::vector<CutLine>& lines() const { return lines_; }
    const CutLine* line(int index) const;
    int selected() const { return selected_; }

    /// Adds a line (name "cutN" and a colour if unset); returns its index.
    int add(CutLine line);
    /// Replaces geometry and settings (not the profile).
    void set(int index, const CutLine& line);
    void remove(int index);
    void clear();
    void select(int index);   ///< -1: none
    void setProfile(int index, fv::LineProfile profile, QString error = {});

signals:
    /// Lines were added, removed or edited (profiles need recomputing).
    void changed();
    void selectionChanged(int index);
    /// Profiles were recomputed.
    void profilesChanged();

private:
    std::vector<CutLine> lines_;
    int selected_ = -1;
    int nextNumber_ = 1;
};

class Tool : public fv::ui::CanvasTool {
    Q_OBJECT

public:
    explicit Tool(Model* model, QObject* parent = nullptr);

    /// A point marked on the selected line (from hovering the plot).
    void setMarker(std::optional<QPointF> frame);

    bool mousePress(const fv::ui::CanvasMouseEvent& event) override;
    void mouseMove(const fv::ui::CanvasMouseEvent& event) override;
    void mouseRelease(const fv::ui::CanvasMouseEvent& event) override;
    void cancelDrag() override;
    std::optional<Qt::CursorShape> hoverCursor(const fv::ui::CanvasMouseEvent& event) override;
    bool keyPress(QKeyEvent* event) override;
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const override;
    /// The lines as they are now, for a view that stops being current.
    fv::ui::CanvasTool* snapshot() const override;

    /// A click on the canvas outside any line deselects.
    void canvasClicked(QPointF frame);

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
    std::optional<QPointF> marker_;
};

/// A line's profile against the distance along it.
fv::Series profileSeries(const CutLine& line);

class Panel : public QWidget {
    Q_OBJECT

public:
    Panel(Model* model, Tool* tool, QWidget* parent = nullptr);

signals:
    /// Right-click ▸ FFT of a line: show its profile's spectrum.
    void fftRequested(const QString& lineName);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();          ///< list and plot after lines changed
    void updatePlot();       ///< curves from the profiles
    void showSelected();     ///< controls for the selected line
    void editSelected(int width, int reduce);
    void chooseColor(int index);
    void listItemChanged(QTreeWidgetItem* item, int column);

    Model* model_;
    Tool* tool_;
    QTreeWidget* list_ = nullptr;
    QSpinBox* width_ = nullptr;
    QComboBox* reduce_ = nullptr;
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
    /// For a server's target in the background (applied when they arrive)
    /// unless `wait`.
    void computeProfiles(bool wait = false);
    /// Profiles are needed now (remote API, data series).
    void ensureProfiles();
    /// Offers each line's profile as a data series ("cutline:<name>").
    void publishSeries();

    fv::ui::PluginHost* host_ = nullptr;
    Model model_;
    Tool* tool_ = nullptr;
    QAction* action_ = nullptr;
    bool profilesQueued_ = false;
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: sampled off the GUI thread
    std::vector<QString> seriesIds_;   // offered to other plugins
};

} // namespace fv::plugins::cutline
