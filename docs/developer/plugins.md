# Writing a plugin

A plugin is a shared library (a CMake `MODULE`) with one `QObject` class
that implements `fv::ui::Plugin`. FVoyager loads every plugin it finds at
start-up; in `initialize()` the plugin adds what it offers through the
`fv::ui::PluginHost` it is given: docks, menu and toolbar actions, canvas
tools, regions, targets, data series and methods for the Python API. The
bundled plugins in `plugins/` are complete examples; `plugins/histogram` is
a small one.

## The class and its metadata

```cpp
#include <fv/ui/plugin/Plugin.h>
#include <fv/ui/plugin/PluginHost.h>
#include <QObject>

class MyPlugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "myplugin.json")
    Q_INTERFACES(fv::ui::Plugin)
public:
    void initialize(fv::ui::PluginHost& host) override;
};
```

`myplugin.json` describes it; the viewer reads it before loading the code:

```json
{ "id": "myplugin", "name": "My plugin", "version": "1.0",
  "apiVersion": 1, "description": "What it does" }
```

A plugin with the wrong IID, another `apiVersion` than
`fv::ui::kPluginApiVersion`, or a missing or duplicate `id` is refused.
Help ▸ Plugins… and `fvoyager --list-plugins` show why.

## Building

Inside the FVoyager tree, `cmake/FVPlugins.cmake` provides a helper that
builds the library, links it to `fv::ui` and installs it with the others:

```cmake
fv_add_plugin(myplugin SOURCES MyPlugin.h MyPlugin.cpp myplugin.json)
```

Plugins must be built against the same FVoyager, Qt and compiler as the
viewer.

## Where plugins are found

`$FV_PLUGIN_PATH` (`:`-separated; `;` on Windows) first, then relative to
the executable: `../lib/fvoyager/plugins` (and `../lib64/…`) for the build
tree and installs, or `plugins` on Windows. The first plugin with a given
id wins.

## What the host offers

- **What is shown:** `frame()`, `plane()`, `viewRect()`, `rois()`, the open
  `file()` and `selectedEntry()`, with signals such as `dataChanged`,
  `displayChanged`, `viewChanged`, `roisChanged`, `cursorMoved` and
  `fileChanged`.
- **Adding things:** `addDock`, `addToolAction` (Tools menu and toolbar),
  `addCanvasTool` (mouse and key handling and an overlay, see
  `fv::ui::CanvasTool`), `addRemoteMethod` (reached from Python with
  `viewer.call_plugin(id, method, ...)`), and `setPluginRegions` for
  regions in the Regions panel.
- **Targets:** `showTarget`, `setTargetDisplay`, `displayTarget` and
  `closeTarget` put a plugin's results in the same target store Python
  uses, so they get the viewer's levels, colour maps and ROIs.
- **Data series:** `addSeries` publishes 1-D data other plugins can read
  (the FFT panel transforms the cut lines' and histogram's series, the Plot
  panel lists them all). Call `notifySeriesChanged` when the data changes,
  also while your panel is hidden.
- **Settings and memory:** `settings(plugin)` for settings kept between
  runs, and `memory(plugin)` for what is remembered per file.
- **Work off the GUI thread:** `fv::ui::LatestTask` runs a job in the
  background and drops requests that a newer one replaces.

The [plugin API reference](plugin-api.md) lists every class and call, and
[the design notes](../DESIGN.md) (§7) say why it is shaped this way.
