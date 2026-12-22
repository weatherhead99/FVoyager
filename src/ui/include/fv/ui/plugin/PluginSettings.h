#pragma once
// What plugins keep between runs (docs/DESIGN.md §5, "Settings and memory
// between runs"), from PluginHost::settings(*this) and memory(*this):
//
//   PluginSettings: global preferences, in QSettings under plugins/<id>/.
//   PluginMemory:   per-file values, in the file's entry of the
//                   application's memory of what was shown (fv::ViewMemory),
//                   for the whole file or the entry (HDU, mosaic) on screen.
//
// The usual pattern: per-file memory when there is some, else the global
// settings ("the geometry saved for this file, else the last one used").

#include "fv/ui/export.h"

#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVariant>

namespace fv::ui {

class PluginHost;

/// A plugin's preferences: QSettings scoped to `plugins/<plugin id>/`, so
/// plugins never see or clash with each other's keys. Cheap to copy; each
/// call opens QSettings (the application's organisation and name). Writing
/// changes QSettings, not this object, so the writers are const.
class FV_UI_EXPORT PluginSettings {
public:
    explicit PluginSettings(QString pluginId);

    const QString& pluginId() const { return id_; }
    QVariant value(const QString& key, const QVariant& defaultValue = {}) const;
    void setValue(const QString& key, const QVariant& value) const;
    bool contains(const QString& key) const;
    /// Removes `key`, or every key of the plugin when `key` is empty.
    void remove(const QString& key) const;
    /// The plugin's keys ("a", "group/b").
    QStringList keys() const;
    /// For plugins that saved under a QSettings group of their own before
    /// (e.g. "spacenav"): moves its keys here, once — only when nothing is
    /// saved here yet — and removes the old group. True if keys moved.
    bool adoptGroup(const QString& oldGroup) const;

private:
    QString group() const { return QStringLiteral("plugins/") + id_; }
    QString id_;
};

/// A plugin's memory of the open file: kept with how the file was shown, so
/// it comes back when the file is opened again, and is pruned and
/// forgotten with it. Values are JSON. Copy freely; it reads the host's
/// state on each call.
class FV_UI_EXPORT PluginMemory {
public:
    enum class Scope {
        Entry,   ///< the HDU or mosaic on screen (changes with shownEntryChanged())
        File,    ///< the whole file
    };

    PluginMemory(PluginHost& host, QString pluginId);

    /// False while no entry of a local file is shown (nothing, a table only,
    /// a remote target) or memory is turned off (Settings ▸ Memory): values
    /// read as undefined and writes are dropped.
    bool available() const;
    /// The value saved under `key`; undefined (QJsonValue::Undefined) if none.
    QJsonValue value(const QString& key, Scope scope = Scope::Entry) const;
    /// Writing changes the host's memory, not this object: const, as PluginSettings.
    void setValue(const QString& key, const QJsonValue& value, Scope scope = Scope::Entry) const;
    void remove(const QString& key, Scope scope = Scope::Entry) const;
    /// What the Entry scope refers to: "hdu:<n>", "mosaic", or for a target
    /// made from one (PluginHost::showTarget with TargetMemory::OfShown)
    /// "<entry>/<target>", e.g. "hdu:0/archon". Empty when not available.
    /// On such a target the File scope is still the file's.
    QString entry() const;
    /// The file changed (other size or time) since its memory was written;
    /// the plugin decides whether its values still apply.
    bool fileChanged() const;

private:
    PluginHost* host_;
    QString id_;
};

} // namespace fv::ui
