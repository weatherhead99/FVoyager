#include "fv/ui/plugin/PluginHost.h"

#include "fv/core/ImageDocument.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"

#include <QDataStream>
#include <QDockWidget>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaMethod>
#include <QSettings>

#include <algorithm>
#include <stdexcept>

#include <utility>

namespace fv::ui {

PluginHost::PluginHost(ImageView* view, Backend backend, QObject* parent)
    : QObject(parent), view_(view), backend_(std::move(backend)) {
    connectView();
}

void PluginHost::connectView() {
    for (const QMetaObject::Connection& c : viewConnections_) disconnect(c);
    viewConnections_ = {
        connect(view_, &ImageView::dataChanged, this, &PluginHost::dataChanged),
        connect(view_, &ImageView::displayChanged, this, &PluginHost::displayChanged),
        connect(view_->canvas(), &CanvasView::viewChanged, this, &PluginHost::viewChanged),
        connect(view_->canvas(), &CanvasView::cursorMoved, this, &PluginHost::cursorMoved),
        connect(view_->canvas(), &CanvasView::cursorLeft, this, &PluginHost::cursorLeft),
        connect(view_->canvas(), &CanvasView::clicked, this, &PluginHost::canvasClicked),
    };
}

void PluginHost::snapshotTools(ImageView* view, const QString& target) {
    if (!view) return;
    CanvasView* canvas = view->canvas();
    canvas->clearOverlays();
    for (const QPointer<CanvasTool>& tool : tools_)
        if (tool) canvas->addOverlay(tool->snapshot(target));
}

void PluginHost::snapshotOthers() {
    if (!backend_.otherViews) return;
    for (const auto& [view, target] : backend_.otherViews())
        if (view != view_) snapshotTools(view, target);
}

void PluginHost::clearSnapshots(ImageView* view) {
    if (view) view->canvas()->clearOverlays();
}

void PluginHost::setImageView(ImageView* view) {
    if (!view || view == view_) return;
    CanvasView* from = view_->canvas();
    view->canvas()->clearOverlays();
    view_ = view;
    connectView();
    for (const QPointer<CanvasTool>& tool : tools_) {
        if (!tool) continue;
        from->removeTool(tool);
        view_->canvas()->addTool(tool);
    }
    emit currentViewChanged();
    emit dataChanged();
    emit viewChanged();
    emit roisChanged();
    snapshotOthers();   // the view left keeps what the tools drew there
}

CanvasView* PluginHost::canvas() const { return view_->canvas(); }
const fv::Frame& PluginHost::frame() const { return view_->frame(); }
std::size_t PluginHost::plane() const { return view_->plane(); }
QRectF PluginHost::viewRect() const { return view_->canvas()->viewRect(); }
std::vector<fv::Region> PluginHost::rois() const { return backend_.rois ? backend_.rois() : std::vector<fv::Region>{}; }
std::vector<fv::Region> PluginHost::pluginRegions() const {
    return backend_.pluginRegions ? backend_.pluginRegions() : std::vector<fv::Region>{};
}
void PluginHost::setRoiColor(const QString& name, const QColor& color) {
    if (backend_.setRoiColor) backend_.setRoiColor(name, color);
}
QString PluginHost::displayName() const { return backend_.displayName ? backend_.displayName() : QString(); }
QWidget* PluginHost::window() const { return view_->window(); }
io::ImageFile* PluginHost::file() const { return backend_.file ? backend_.file() : nullptr; }
int PluginHost::selectedEntry() const { return backend_.selectedEntry ? backend_.selectedEntry() : -1; }

QDockWidget* PluginHost::addDock(QWidget* content, const QString& title, const QString& objectName,
                                 Qt::DockWidgetArea area, bool show) {
    return addDock(content, title, objectName, PanelGroup::Analysis, area, show);
}

QDockWidget* PluginHost::addDock(QWidget* content, const QString& title, const QString& objectName,
                                 PanelGroup group, Qt::DockWidgetArea area, bool show) {
    auto* dock = new QDockWidget(title, view_->window());
    dock->setObjectName(objectName);
    dock->setWidget(content);
    if (backend_.addDock) backend_.addDock(dock, area, group);
    dock->setVisible(show);
    return dock;
}

void PluginHost::addToolAction(QAction* action) {
    if (backend_.addToolAction) backend_.addToolAction(action);
}

void PluginHost::addCanvasTool(CanvasTool* tool) {
    tools_.emplace_back(tool);
    connect(tool, &CanvasTool::redrawn, this, &PluginHost::snapshotOthers);   // the other views follow what it draws
    view_->canvas()->addTool(tool);
}

void PluginHost::addRemoteMethod(const QString& plugin, const QString& method, RemoteMethod function) {
    methods_[{plugin.toStdString(), method.toStdString()}] = std::move(function);
}

void PluginHost::setPluginRegions(const QString& owner, std::vector<fv::Region> regions) {
    if (backend_.setPluginRegions) backend_.setPluginRegions(owner, std::move(regions));
}

void PluginHost::showTarget(remote::ShowCommand command, TargetMemory memory) {
    if (!backend_.showTarget) throw remote::RemoteError(remote::RemoteError::Code::Unsupported, "targets are not available");
    // Before it is shown, so plugins reading their memory then find it.
    if (backend_.setTargetMemory)
        backend_.setTargetMemory(QString::fromStdString(command.target), memory == TargetMemory::OfShown);
    backend_.showTarget(std::move(command));
}

void PluginHost::setTargetDisplay(const remote::DisplayCommand& command) {
    if (backend_.setTargetDisplay) backend_.setTargetDisplay(command);
}

void PluginHost::displayTarget(const QString& name) {
    if (backend_.displayTarget) backend_.displayTarget(name);
}

void PluginHost::closeTarget(const QString& name) {
    if (backend_.closeTarget) backend_.closeTarget(name);
}

bool PluginHost::hasTarget(const QString& name) const { return backend_.hasTarget && backend_.hasTarget(name); }
QString PluginHost::shownTarget() const { return backend_.shownTarget ? backend_.shownTarget() : QString(); }
std::vector<QString> PluginHost::targets() const {
    return backend_.targets ? backend_.targets() : std::vector<QString>{};
}
std::optional<PluginHost::TargetView> PluginHost::target(const QString& name) const {
    return backend_.target ? backend_.target(name) : std::nullopt;
}

QByteArray PluginHost::targetStamp(const QString& name) const {
    const std::optional<TargetView> t = target(name);
    if (!t) return {};
    QByteArray stamp;
    QDataStream out(&stamp, QIODevice::WriteOnly);
    out << quint64(t->revision) << quint64(t->plane);
    for (const fv::Layer& l : t->frame.layers()) {
        const fv::Affine2D& m = l.toFrame;
        out << quint64(reinterpret_cast<std::uintptr_t>(l.document.get()))
            << quint64(l.document ? l.document->version() : 0) << l.visible;
        // Where its corner and unit steps go: the transform, whatever it is kept as.
        for (const auto& [x, y] : {m.apply(0, 0), m.apply(1, 0), m.apply(0, 1)}) out << x << y;
        const fv::PixelRect shown = l.shownPixels();
        for (const auto v : {shown.x0, shown.y0, shown.x1, shown.y1}) out << qint64(v);
    }
    return stamp;
}

void PluginHost::addSeries(const QString& id, const QString& title, const QString& section, SeriesSource fetch,
                           bool made) {
    const auto it = std::find_if(series_.begin(), series_.end(), [&](const SeriesEntry& e) { return e.info.id == id; });
    if (it != series_.end()) {
        const bool relisted = it->info.title != title || it->info.section != section || it->info.made != made;
        *it = {{id, title, section, made}, std::move(fetch)};
        if (relisted) emit seriesListChanged();
        emit seriesChanged(id);
        return;
    }
    series_.push_back({{id, title, section, made}, std::move(fetch)});
    emit seriesListChanged();
}

void PluginHost::setSeriesMade(const QString& id, bool made) {
    for (SeriesEntry& e : series_)
        if (e.info.id == id && e.info.made != made) {
            e.info.made = made;
            emit seriesListChanged();
            return;
        }
}

void PluginHost::removeSeries(const QString& id) {
    const auto it = std::find_if(series_.begin(), series_.end(), [&](const SeriesEntry& e) { return e.info.id == id; });
    if (it == series_.end()) return;
    series_.erase(it);
    emit seriesListChanged();
}

std::vector<PluginHost::SeriesInfo> PluginHost::seriesList() const {
    std::vector<SeriesInfo> out;
    for (const SeriesEntry& e : series_) out.push_back(e.info);
    return out;
}

std::optional<fv::Series> PluginHost::series(const QString& id) const {
    for (const SeriesEntry& e : series_)
        if (e.info.id == id && e.fetch) {
            fv::Series s = e.fetch();
            if (s.title.empty()) s.title = e.info.title.toStdString();
            s.check();
            return s;
        }
    return std::nullopt;
}

bool PluginHost::requestSeries(const QString& id) {
    if (!isSignalConnected(QMetaMethod::fromSignal(&PluginHost::seriesRequested))) return false;
    emit seriesRequested(id);
    return true;
}

bool PluginHost::plotSeries(const fv::Series& series, const QString& section) {
    series.check();
    if (!isSignalConnected(QMetaMethod::fromSignal(&PluginHost::plotRequested))) return false;
    emit plotRequested(series, section);
    return true;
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

// --- kept between runs ------------------------------------------------------------

QString PluginHost::pluginId(const Plugin& plugin) const {
    const auto it = ids_.find(&plugin);
    return it != ids_.end() ? it->second : QString();
}

PluginSettings PluginHost::settings(const Plugin& plugin) const {
    const QString id = pluginId(plugin);
    if (id.isEmpty()) throw std::logic_error("PluginHost::settings: a plugin the host does not know");
    return PluginSettings(id);
}

PluginMemory PluginHost::memory(const Plugin& plugin) {
    const QString id = pluginId(plugin);
    if (id.isEmpty()) throw std::logic_error("PluginHost::memory: a plugin the host does not know");
    return PluginMemory(*this, id);
}

PluginSettings::PluginSettings(QString pluginId) : id_(std::move(pluginId)) {}

QVariant PluginSettings::value(const QString& key, const QVariant& defaultValue) const {
    return QSettings().value(group() + QLatin1Char('/') + key, defaultValue);
}

void PluginSettings::setValue(const QString& key, const QVariant& value) const {
    QSettings().setValue(group() + QLatin1Char('/') + key, value);
}

bool PluginSettings::contains(const QString& key) const { return QSettings().contains(group() + QLatin1Char('/') + key); }

void PluginSettings::remove(const QString& key) const {
    QSettings().remove(key.isEmpty() ? group() : group() + QLatin1Char('/') + key);
}

QStringList PluginSettings::keys() const {
    QSettings s;
    s.beginGroup(group());
    return s.allKeys();
}

bool PluginSettings::adoptGroup(const QString& oldGroup) const {
    QSettings s;
    s.beginGroup(oldGroup);
    const QStringList old = s.allKeys();
    s.endGroup();
    if (old.isEmpty()) return false;
    const bool fresh = keys().isEmpty();
    if (fresh)
        for (const QString& key : old) s.setValue(group() + QLatin1Char('/') + key, s.value(oldGroup + QLatin1Char('/') + key));
    s.remove(oldGroup);
    return fresh;
}

namespace {
const QString kFile = QStringLiteral("file");
const QString kEntries = QStringLiteral("entries");
} // namespace

PluginMemory::PluginMemory(PluginHost& host, QString pluginId) : host_(&host), id_(std::move(pluginId)) {}

bool PluginMemory::available() const {
    const PluginHost::Backend& b = host_->backend_;
    return b.memoryEntry && b.pluginMemory && b.setPluginMemory && !b.memoryEntry().isEmpty();
}

QJsonValue PluginMemory::value(const QString& key, Scope scope) const {
    if (!available()) return QJsonValue(QJsonValue::Undefined);
    const QJsonObject all = host_->backend_.pluginMemory(id_);
    const QJsonObject values = scope == Scope::File
                                   ? all[kFile].toObject()
                                   : all[kEntries].toObject()[host_->backend_.memoryEntry()].toObject();
    return values.contains(key) ? values[key] : QJsonValue(QJsonValue::Undefined);
}

namespace {
/// Sets (or with an undefined value removes) `key` in `all` at `scope`,
/// dropping objects left empty.
void put(QJsonObject& all, PluginMemory::Scope scope, const QString& entry, const QString& key, const QJsonValue& value) {
    const auto set = [&](QJsonObject& o) {
        if (value.isUndefined()) o.remove(key);
        else o[key] = value;
    };
    if (scope == PluginMemory::Scope::File) {
        QJsonObject file = all[kFile].toObject();
        set(file);
        if (file.isEmpty()) all.remove(kFile);
        else all[kFile] = file;
        return;
    }
    QJsonObject entries = all[kEntries].toObject();
    QJsonObject values = entries[entry].toObject();
    set(values);
    if (values.isEmpty()) entries.remove(entry);
    else entries[entry] = values;
    if (entries.isEmpty()) all.remove(kEntries);
    else all[kEntries] = entries;
}
} // namespace

void PluginMemory::setValue(const QString& key, const QJsonValue& value, Scope scope) const {
    if (!available()) return;
    QJsonObject all = host_->backend_.pluginMemory(id_);
    put(all, scope, host_->backend_.memoryEntry(), key, value);
    host_->backend_.setPluginMemory(id_, all);
}

void PluginMemory::remove(const QString& key, Scope scope) const { setValue(key, QJsonValue(QJsonValue::Undefined), scope); }

QString PluginMemory::entry() const {
    const PluginHost::Backend& b = host_->backend_;
    return b.memoryEntry ? b.memoryEntry() : QString();
}

bool PluginMemory::fileChanged() const {
    return available() && host_->backend_.memoryFileChanged && host_->backend_.memoryFileChanged();
}

} // namespace fv::ui
