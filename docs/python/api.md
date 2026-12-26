# Python API reference

Everything below is importable from the `fvoyager` package
(`import fvoyager as fv`). The [Python guide](guide.md) shows how the pieces
fit together.

## The quick interface

```{eval-rst}
.. autofunction:: fvoyager.show
.. autofunction:: fvoyager.get
.. autofunction:: fvoyager.open
.. autofunction:: fvoyager.header
.. autoclass:: fvoyager.Header
.. autofunction:: fvoyager.levels
.. autofunction:: fvoyager.rois
.. autofunction:: fvoyager.roi
.. autofunction:: fvoyager.targets
.. autofunction:: fvoyager.close
.. autofunction:: fvoyager.viewer
.. autofunction:: fvoyager.use
.. autofunction:: fvoyager.start
```

## Connecting

```{eval-rst}
.. autofunction:: fvoyager.connect
.. autofunction:: fvoyager.list_viewers
.. autofunction:: fvoyager.runtime_dir
.. autoclass:: fvoyager.ConnectionInfo
.. autoclass:: fvoyager.Viewer
```

## Targets and their settings

```{eval-rst}
.. autoclass:: fvoyager.Target
.. autoclass:: fvoyager.TargetInfo
.. autoclass:: fvoyager.View
.. autoclass:: fvoyager.WindowView
.. autoclass:: fvoyager.WindowViews
.. autoclass:: fvoyager.FrameSettings
.. autoclass:: fvoyager.World
.. autoclass:: fvoyager.WorldAxis
.. autoclass:: fvoyager.WorldSettings
.. autoclass:: fvoyager.LinearWorld
```

## Showing arrays

```{eval-rst}
.. autoclass:: fvoyager.Layer
.. autofunction:: fvoyager.translation
```

## Regions and ROIs

```{eval-rst}
.. autoclass:: fvoyager.Region
.. autoclass:: fvoyager.Roi
.. autoclass:: fvoyager.RoiStats
```

## Analyses

```{eval-rst}
.. autoclass:: fvoyager.Histogram
.. autoclass:: fvoyager.HistogramFit
.. autoclass:: fvoyager.FitModel
.. autoclass:: fvoyager.FitParameter
.. autoclass:: fvoyager.Spectrum
.. autoclass:: fvoyager.PowerSpectrum
.. autoclass:: fvoyager.Autocorrelation
.. autoclass:: fvoyager.Overscan
.. autoclass:: fvoyager.OverscanLayer
.. autoclass:: fvoyager.Profile
.. autoclass:: fvoyager.Raster
.. autoclass:: fvoyager.Table
.. autoclass:: fvoyager.TableColumn
.. autoclass:: fvoyager.MathCheck
```

## Files and pyramids on a server

```{eval-rst}
.. autoclass:: fvoyager.FileEntry
.. autoclass:: fvoyager.FileList
.. autoclass:: fvoyager.HduInfo
.. autoclass:: fvoyager.HduList
.. autoclass:: fvoyager.Geometry
.. autoclass:: fvoyager.LayerGeometry
.. autofunction:: fvoyager.level_sizes
```

## Events, plugins and errors

```{eval-rst}
.. autoclass:: fvoyager.Event
.. autoclass:: fvoyager.PluginInfo
.. autoexception:: fvoyager.FVoyagerError
.. autoexception:: fvoyager.RegionFileWarning
.. autoexception:: fvoyager.MathWarning
```
