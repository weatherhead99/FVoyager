#pragma once
// What the application offers plugins (docs/DESIGN.md §7): the frame on
// screen and its plane, view and ROIs with change signals, and places to add
// docks, actions, canvas tools and remote-API methods.

#include "fv/core/Frame.h"
#include "fv/core/Region.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/export.h"

#include <QJsonObject>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QString>

#include <functional>
#include <map>
#include <string>
#include <vector>

class QAction;
class QDockWidget;
class QWidget;

namespace fv::ui {

class CanvasTool;
class CanvasView;
class ImageView;

class FV_UI_EXPORT PluginHost : public QObject {
    Q_OBJECT

public:
    /// A remote method: JSON parameters in, PluginResult out. Throw
    /// remote::RemoteError for bad parameters.
    using RemoteMethod = std::function<remote::PluginResult(const QJsonObject& params)>;

    /// What the application provides (MainWindow); unset functions are no-ops.
    struct Backend {
        std::function<void(QDockWidget*, Qt::DockWidgetArea)> addDock;   ///< place it, list it in View
        std::function<void(QAction*)> addToolAction;                      ///< Tools menu + toolbar
        std::function<std::vector<fv::Region>()> rois;                    ///< ROIs of what is shown
        std::function<QString()> displayName;                             ///< e.g. "ccd.fits[2]", target name
    };

    PluginHost(ImageView* view, Backend backend, QObject* parent = nullptr);

    // --- what is shown --------------------------------------------------
    ImageView* imageView() const { return view_; }
    CanvasView* canvas() const;
    const fv::Frame& frame() const;
    std::size_t plane() const;
    /// The visible area of the canvas in frame coordinates.
    QRectF viewRect() const;
    std::vector<fv::Region> rois() const;
    QString displayName() const;
    /// Parent for dialogs.
    QWidget* window() const;

    // --- adding things (call from Plugin::initialize) --------------------
    /// Wraps `content` in a dock (objectName: for saving the layout); hidden
    /// until the user shows it from the View menu, unless `show`.
    QDockWidget* addDock(QWidget* content, const QString& title, const QString& objectName,
                         Qt::DockWidgetArea area = Qt::BottomDockWidgetArea, bool show = false);
    void addToolAction(QAction* action);
    void addCanvasTool(CanvasTool* tool);
    /// Python: viewer.call_plugin(plugin, method, **params).
    void addRemoteMethod(const QString& plugin, const QString& method, RemoteMethod function);

    // --- for the application ---------------------------------------------
    /// Runs a remote method; plugin "" + "list" lists them. Throws
    /// remote::RemoteError (NotFound, BadRequest).
    remote::PluginResult callRemote(const std::string& plugin, const std::string& method,
                                    const std::string& paramsJson);
    /// Called by the application when the ROIs of what is shown changed.
    void notifyRoisChanged() { emit roisChanged(); }
    /// Plugins loaded (id, name), for "list".
    void setPluginList(std::vector<std::pair<QString, QString>> plugins) { pluginList_ = std::move(plugins); }

signals:
    /// The pixels on screen changed: new frame or data, plane, layer visibility.
    void dataChanged();
    /// Levels, stretch or colour map may have changed (the image was redrawn).
    void displayChanged();
    void viewChanged();
    void roisChanged();
    void cursorMoved(QPointF frame);
    void cursorLeft();

private:
    ImageView* view_;
    Backend backend_;
    std::map<std::pair<std::string, std::string>, RemoteMethod> methods_;
    std::vector<std::pair<QString, QString>> pluginList_;
};

} // namespace fv::ui
