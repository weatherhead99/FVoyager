#pragma once
// Finds and loads plugins (QPluginLoader), checking their metadata and API
// version first (docs/DESIGN.md §7).

#include "fv/ui/export.h"

#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class QPluginLoader;

namespace fv::ui {

class Plugin;
class PluginHost;

struct PluginInfo {
    QString path;
    QString id;
    QString name;
    QString version;
    QString description;
    bool loaded = false;
    QString error;   ///< why it was not loaded
};

class FV_UI_EXPORT PluginManager {
public:
    explicit PluginManager(PluginHost& host);
    ~PluginManager();
    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    /// Where plugins are looked for, in order: $FV_PLUGIN_PATH (':' or ';'
    /// separated), then next to the application (build tree and install
    /// layouts). Directories that do not exist are left out.
    static QStringList defaultSearchPaths();

    /// The folder of the real executable, with symlinks followed: started
    /// through a link (e.g. ~/.local/bin/fvoyager into a build tree),
    /// QCoreApplication::applicationDirPath() is the link's folder, where
    /// the plugins and profiles found relative to the executable are not.
    static QString executableDir();

    /// Loads every plugin library in `directories`; the first plugin with a
    /// given id wins. Safe to call once.
    void loadAll(const QStringList& directories);
    /// Calls Plugin::shutdown on each loaded plugin (also done on destruction).
    void shutdown();

    const std::vector<PluginInfo>& plugins() const { return infos_; }

private:
    void load(const QString& path);

    PluginHost& host_;
    std::vector<PluginInfo> infos_;
    std::vector<Plugin*> loaded_;
    bool shutDown_ = false;
};

} // namespace fv::ui
