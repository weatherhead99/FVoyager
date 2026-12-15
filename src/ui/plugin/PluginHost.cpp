#include "fv/ui/plugin/PluginHost.h"

#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"

#include <QDockWidget>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>

#include <utility>

namespace fv::ui {

PluginHost::PluginHost(ImageView* view, Backend backend, QObject* parent)
    : QObject(parent), view_(view), backend_(std::move(backend)) {
    connect(view_, &ImageView::dataChanged, this, &PluginHost::dataChanged);
    connect(view_, &ImageView::displayChanged, this, &PluginHost::displayChanged);
    connect(view_->canvas(), &CanvasView::viewChanged, this, &PluginHost::viewChanged);
    connect(view_->canvas(), &CanvasView::cursorMoved, this, &PluginHost::cursorMoved);
    connect(view_->canvas(), &CanvasView::cursorLeft, this, &PluginHost::cursorLeft);
}

CanvasView* PluginHost::canvas() const { return view_->canvas(); }
const fv::Frame& PluginHost::frame() const { return view_->frame(); }
std::size_t PluginHost::plane() const { return view_->plane(); }
QRectF PluginHost::viewRect() const { return view_->canvas()->viewRect(); }
std::vector<fv::Region> PluginHost::rois() const { return backend_.rois ? backend_.rois() : std::vector<fv::Region>{}; }
QString PluginHost::displayName() const { return backend_.displayName ? backend_.displayName() : QString(); }
QWidget* PluginHost::window() const { return view_->window(); }

QDockWidget* PluginHost::addDock(QWidget* content, const QString& title, const QString& objectName,
                                 Qt::DockWidgetArea area, bool show) {
    auto* dock = new QDockWidget(title, view_->window());
    dock->setObjectName(objectName);
    dock->setWidget(content);
    if (backend_.addDock) backend_.addDock(dock, area);
    dock->setVisible(show);
    return dock;
}

void PluginHost::addToolAction(QAction* action) {
    if (backend_.addToolAction) backend_.addToolAction(action);
}

void PluginHost::addCanvasTool(CanvasTool* tool) { view_->canvas()->addTool(tool); }

void PluginHost::addRemoteMethod(const QString& plugin, const QString& method, RemoteMethod function) {
    methods_[{plugin.toStdString(), method.toStdString()}] = std::move(function);
}

remote::PluginResult PluginHost::callRemote(const std::string& plugin, const std::string& method,
                                            const std::string& paramsJson) {
    using remote::RemoteError;
    if (plugin.empty() && method == "list") {
        QJsonArray list;
        for (const auto& [id, name] : pluginList_) {
            QJsonArray names;
            for (const auto& [key, fn] : methods_)
                if (key.first == id.toStdString()) names.append(QString::fromStdString(key.second));
            list.append(QJsonObject{{"id", id}, {"name", name}, {"methods", names}});
        }
        return {QJsonDocument(QJsonObject{{"plugins", list}}).toJson(QJsonDocument::Compact).toStdString(), {}};
    }
    const auto it = methods_.find({plugin, method});
    if (it == methods_.end())
        throw RemoteError(RemoteError::Code::NotFound, "no plugin method '" + plugin + "." + method + "'");
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(paramsJson), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        throw RemoteError(RemoteError::Code::BadRequest, "parameters must be a JSON object");
    return it->second(doc.object());
}

} // namespace fv::ui
