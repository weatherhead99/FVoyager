#pragma once
// Plugin interface (docs/DESIGN.md §7). A plugin is a shared library with
// one QObject class that implements fv::ui::Plugin:
//
//   class MyPlugin : public QObject, public fv::ui::Plugin {
//       Q_OBJECT
//       Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "myplugin.json")
//       Q_INTERFACES(fv::ui::Plugin)
//   public:
//       void initialize(fv::ui::PluginHost& host) override;
//   };
//
// myplugin.json describes it; the application reads it before loading:
//
//   { "id": "myplugin", "name": "My plugin", "version": "1.0",
//     "apiVersion": 1, "description": "What it does" }
//
// In initialize() the plugin adds what it offers through the host: docks,
// actions, canvas tools and methods for the remote (Python) API. Plugins
// must be built against the same FVoyager, Qt and compiler as the app.

#include <QtPlugin>

namespace fv::ui {

class PluginHost;

/// Bumped when the plugin interfaces change incompatibly; plugins built for
/// another version are not loaded.
inline constexpr int kPluginApiVersion = 1;

#define FV_PLUGIN_IID "org.fvoyager.Plugin/1"

class Plugin {
public:
    virtual ~Plugin() = default;
    /// Called once after loading, on the GUI thread. The host outlives the
    /// plugin; widgets and tools given to it are owned by the application.
    virtual void initialize(PluginHost& host) = 0;
    /// Called before the application quits.
    virtual void shutdown() {}
};

} // namespace fv::ui

Q_DECLARE_INTERFACE(fv::ui::Plugin, FV_PLUGIN_IID)
