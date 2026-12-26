#pragma once
// Interactive tools on the image canvas (cut lines, markers, …), added by
// plugins (PluginHost::addCanvasTool). A tool draws an overlay and gets
// mouse and key events before the canvas navigates.

#include "fv/ui/export.h"

#include <QObject>
#include <QPointF>
#include <Qt>

#include <optional>

class QKeyEvent;
class QPainter;
class QwtScaleMap;

namespace fv::ui {

class CanvasView;

struct CanvasMouseEvent {
    QPointF frame;                       ///< frame coordinates (pixel centres at integers)
    QPointF screen;                      ///< canvas widget pixels
    Qt::MouseButton button = Qt::NoButton;
    Qt::MouseButtons buttons;
    Qt::KeyboardModifiers modifiers;
};

/// Event order on the canvas: the active tool (picked by the user, e.g. a
/// toolbar button) gets presses first; then Shift+drag draws an ROI; then
/// every tool may grab a press (e.g. on a handle of something it drew);
/// otherwise the canvas edits ROIs or pans. A tool that accepts a press gets
/// the moves and the release of that drag. Escape cancels the drag, or
/// deactivates the active tool.
class FV_UI_EXPORT CanvasTool : public QObject {
    Q_OBJECT

public:
    explicit CanvasTool(QObject* parent = nullptr) : QObject(parent) {}

    CanvasView* canvas() const { return canvas_; }
    bool isActive() const { return active_; }

    /// Return true to take the drag that starts with this press.
    virtual bool mousePress(const CanvasMouseEvent& event) { (void)event; return false; }
    virtual void mouseMove(const CanvasMouseEvent& event) { (void)event; }
    virtual void mouseRelease(const CanvasMouseEvent& event) { (void)event; }
    /// The drag was cancelled (Escape): put things back.
    virtual void cancelDrag() {}
    /// Cursor while hovering (no drag); nullopt: not over anything of this
    /// tool. The active tool defaults to a cross.
    virtual std::optional<Qt::CursorShape> hoverCursor(const CanvasMouseEvent& event) {
        (void)event;
        return active_ ? std::optional<Qt::CursorShape>(Qt::CrossCursor) : std::nullopt;
    }
    /// Keys while the canvas has focus (e.g. Delete); true if handled.
    virtual bool keyPress(QKeyEvent* event) { (void)event; return false; }
    /// Draws the overlay; maps convert frame coordinates to canvas pixels.
    virtual void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const {
        (void)painter, (void)xMap, (void)yMap;
    }

    /// A copy that draws what this tool draws now, as far as it belongs to
    /// `target`, and takes no input: for the canvas of a view showing that
    /// target while another view is current (several views, docs/DESIGN.md
    /// §5). nullptr (the default): nothing. The caller owns it.
    virtual CanvasTool* snapshot(const QString& target) const {
        (void)target;
        return nullptr;
    }

    /// Frame <-> canvas pixels (valid once added to a canvas).
    QPointF toScreen(QPointF frame) const;
    QPointF toFrame(QPointF screen) const;

public slots:
    /// Redraws the overlay (coalesced).
    void update();

signals:
    void activeChanged(bool active);
    /// update() was called: what it draws may have changed.
    void redrawn();

private:
    friend class CanvasView;
    CanvasView* canvas_ = nullptr;
    bool active_ = false;
};

} // namespace fv::ui
