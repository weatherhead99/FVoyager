#include "fv/ui/plugin/PluginManager.h"

#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QLibrary>
#include <QPluginLoader>

#include <algorithm>
#include <exception>

#ifndef FV_PLUGIN_RELATIVE_DIRS
#define FV_PLUGIN_RELATIVE_DIRS "plugins"
#endif

namespace fv::ui {

PluginManager::PluginManager(PluginHost& host) : host_(host) {}

PluginManager::~PluginManager() { shutdown(); }

QStringList PluginManager::defaultSearchPaths() {
    QStringList candidates;
    const QString env = qEnvironmentVariable("FV_PLUGIN_PATH");
#ifdef Q_OS_WIN
    const QChar separator(';');
#else
    const QChar separator(':');
#endif
    for (const QString& dir : env.split(separator, Qt::SkipEmptyParts)) candidates << dir;
    // Relative to the executable: set at build time (see plugins/CMakeLists.txt).
    const QDir app(executableDir());
    for (const QString& rel : QString::fromUtf8(FV_PLUGIN_RELATIVE_DIRS).split('|', Qt::SkipEmptyParts))
        candidates << QDir::cleanPath(app.filePath(rel));
    QStringList out;
    for (const QString& dir : candidates)
        if (QFileInfo(dir).isDir() && !out.contains(QDir(dir).canonicalPath()))
            out << QDir(dir).canonicalPath();
    return out;
}

QString PluginManager::executableDir() {
    const QString real = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    return real.isEmpty() ? QCoreApplication::applicationDirPath() : QFileInfo(real).absolutePath();
}

void PluginManager::loadAll(const QStringList& directories) {
    for (const QString& dir : directories) {
        const QDir d(dir);
        for (const QFileInfo& file : d.entryInfoList(QDir::Files, QDir::Name))
            if (QLibrary::isLibrary(file.fileName())) load(file.absoluteFilePath());
    }
    std::vector<std::pair<QString, QString>> list;
    for (const PluginInfo& info : infos_)
        if (info.loaded) list.emplace_back(info.id, info.name);
    host_.setPluginList(std::move(list));
}

void PluginManager::load(const QString& path) {
    PluginInfo info;
    info.path = path;
    // QPluginLoader keeps one instance per library for the process; it is
    // never unloaded (plugins' widgets and tools live until exit).
    QPluginLoader loader(path);
    const QJsonObject meta = loader.metaData();
    const QJsonObject data = meta.value("MetaData").toObject();
    info.id = data.value("id").toString();
    info.name = data.value("name").toString(info.id);
    info.version = data.value("version").toString();
    info.description = data.value("description").toString();

    if (meta.isEmpty()) {
        info.error = QStringLiteral("not a Qt plugin");
    } else if (meta.value("IID").toString() != QStringLiteral(FV_PLUGIN_IID)) {
        info.error = QStringLiteral("not an FVoyager plugin (interface %1)").arg(meta.value("IID").toString());
    } else if (data.value("apiVersion").toInt(-1) != kPluginApiVersion) {
        info.error = QStringLiteral("built for plugin API %1, this FVoyager has %2")
                         .arg(data.value("apiVersion").toInt(-1))
                         .arg(kPluginApiVersion);
    } else if (info.id.isEmpty()) {
        info.error = QStringLiteral("no \"id\" in its metadata");
    } else if (std::any_of(infos_.begin(), infos_.end(),
                           [&](const PluginInfo& p) { return p.loaded && p.id == info.id; })) {
        info.error = QStringLiteral("a plugin with id \"%1\" is already loaded").arg(info.id);
    } else if (QObject* instance = loader.instance(); !instance) {
        info.error = loader.errorString();
    } else if (auto* plugin = qobject_cast<Plugin*>(instance); !plugin) {
        info.error = QStringLiteral("does not implement fv::ui::Plugin");
    } else {
        try {
            host_.registerPlugin(*plugin, info.id);   // for host.settings(*this), host.memory(*this)
            plugin->initialize(host_);
            info.loaded = true;
            loaded_.push_back(plugin);
        } catch (const std::exception& e) {
            info.error = QStringLiteral("initialisation failed: %1").arg(QString::fromLocal8Bit(e.what()));
        }
    }
    if (!info.loaded) qWarning("FVoyager: plugin %s not loaded: %s", qUtf8Printable(path), qUtf8Printable(info.error));
    infos_.push_back(std::move(info));
}

void PluginManager::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    for (auto it = loaded_.rbegin(); it != loaded_.rend(); ++it) (*it)->shutdown();
}

} // namespace fv::ui
