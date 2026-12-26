# Plugin API reference

The plugin SDK: `fv/ui/plugin/`, part of the `fvui` library. See
[Writing a plugin](plugins.md) for how the pieces fit together.

## Plugin

```{doxygenclass} fv::ui::Plugin
:members:
```

## PluginHost

```{doxygenclass} fv::ui::PluginHost
:members:
```

## Data series

The 1-D data plugins offer one another is [`fv::Series`](core-api.md), part
of the core. `fv::ui::SeriesPlot` draws them, in the bundled plugins' panels
and in yours, and
`PluginHost::plotSeries()` sends one to the Plot panel.

```{doxygenclass} fv::ui::SeriesPlot
:members:
```

## CanvasTool

```{doxygenclass} fv::ui::CanvasTool
:members:
```

## CanvasMouseEvent

```{doxygenstruct} fv::ui::CanvasMouseEvent
:members:
```

## PluginSettings

```{doxygenclass} fv::ui::PluginSettings
:members:
```

## PluginMemory

```{doxygenclass} fv::ui::PluginMemory
:members:
```

## LatestTask

```{doxygenclass} fv::ui::LatestTask
:members:
```

## Constants

```{doxygenvariable} fv::ui::kPluginApiVersion
```
