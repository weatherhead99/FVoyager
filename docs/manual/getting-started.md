# Getting started

Start the viewer with a file, or open one from File ▸ Open or by dropping it
on the window:

```bash
fvoyager image.fits
fvoyager --name lab2 --no-remote image.fits   # viewer name; no Python API
fvoyager --list-plugins                        # which plugins load (and why not)
```

`fvoyager --version` prints the version and the libraries it was built
with; `fvoyager --self-test` checks them without opening a window.

## A first look

- **Pan and zoom:** left-drag pans, the wheel zooms about the cursor and
  double-click fits the image. See [The canvas and panels](canvas.md).
- **Levels:** drag the yellow lines on the histogram right of the image, or
  press *Auto*. See [Levels and stretch](levels.md).
- **Colour map:** right-click the gradient bar for presets. See
  [Colour maps](colour-maps.md).
- **Several HDUs:** the **HDUs** panel lists them; Ctrl+PgDn and Ctrl+PgUp
  step through them, and Ctrl+M shows them all as one mosaic. See
  [Opening data](opening-data.md).
- **Measure:** press **R** and drag for an ROI with statistics, **L** for a
  cut line, **H** for a histogram. See [Regions, trimming and
  ROIs](regions-and-rois.md) and [Plugins](plugins/index.md).
- **From Python:** `import fvoyager as fv; fv.connect().show(array, "name")`.
  See [Using FVoyager from Python](../python/guide.md).

To build FVoyager yourself, see [Building FVoyager](../BUILDING.md).
