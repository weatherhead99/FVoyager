# Using FVoyager from Python

The `fvoyager` package shows numpy arrays in a running viewer and reads data, regions
and events back. The [API reference](api.md) lists every class and method.

```bash
pip install ./python          # numpy, pyzmq, protobuf
```

## The quick interface

For getting arrays to and from a console, a handful of functions work on
the package itself, the way matplotlib's `pyplot` works on a current
figure:

```python
import numpy as np
import fvoyager as fv

fv.show(a)                         # into the viewer as target "image"
fv.show(a, start=True)             # the same, starting a viewer if none runs
fv.show(b, "dark")                 # as "dark"; a later fv.show(c) updates "dark"
img = fv.get()                     # what the current view shows, as numpy
dark = fv.get("dark")
name = fv.open("/data/flat1.fits") # a file into the viewer, shown; returns its name
fv.open("/data/flat1.fits[AMPE]")  # one entry, as ds9 takes it ([2], [/entry/data])
fv.header()["EXPTIME"]             # header records, without the pixels; h.get(), "KEY" in h
fv.levels(0, 1000)                 # or fv.levels("zscale"), stretch=, colormap=
fv.rois(); cut = fv.roi()          # ROI names; the pixels of the last one drawn
fv.targets(); fv.close("dark")
```

- The first call connects to the viewer most recently started on this
  machine. A headless `fvoyager-server` has no screen to show anything
  on, so these functions use one only after `fv.connect("NAME")`. With no
  viewer running, `start=True` starts one (the
  `fvoyager` program on `PATH`, or the one `$FVOYAGER` names; or pass
  its path as `start="/path/to/fvoyager"`), waits until it answers and
  leaves it running after Python exits. `fv.start()` does the same
  without showing anything.
- `fv.get()`, `fv.header()` and `fv.roi()` return a **{layer name: …}
  dict** for a mosaic (several layers, such as a file opened as all its
  HDUs), not one array; pass `layer=` to `header()` for one layer.
- `fv.connect(...)` returns a full `Viewer` and makes it the current one,
  and `fv.viewer()` hands over the current one, so the two styles mix.
  `fv.use(v)` switches to another viewer.

## The full interface

Everything else goes through a `Viewer` object:

```python
import numpy as np
import fvoyager as fv

v = fv.connect()                           # the viewer running on this machine
dark = v.show(np.random.normal(size=(512, 512)), "dark")
dark.set_display(stretch="asinh", colormap="viridis")  # "grey_r": reversed grey
dark.set_display(auto_levels="zscale")       # or "sigma" (sigma=3), "minmax",
dark.set_display(auto_levels="percentile", percent=(1, 99))   # contrast= for zscale
dark.set_display(auto_levels="zscale", levels_roi="roi1")      # from that ROI's pixels
dark.set_display(color_contrast=2, color_bias=0.4)   # ds9's contrast/bias on the colour map
dark.set_contrast_bias()                   # back to 1 and 0.5
v.colormaps()                              # the names colormap= takes: presets, then your own
v.show({"amp0": a0, "amp1": a1}, "ccd")    # several arrays: a mosaic (grid, or
                                           # DETSEC from metadata=...)
v.show({"ccd5_ampE": a0, "ccd5_ampF": a1}, "fp",
       labels={"ccd5_ampE": "5E", "ccd5_ampF": "5F"})  # short labels in the layer outlines
                                           # (Regions ▸ Layers); or fv.Layer(..., label="5E")
for r in v.frame("ccd").regions():         # header sections and added regions
    print(r.name, r.bounds)
v.frame("dark").add_regions(fv.Region.from_pixels("star", 100, 120, 200, 220))
v.frame("dark").add_regions([              # ds9's shapes, as annotations
    fv.Region.vector("hot column", 410, 80, 40, 90),        # an arrow up to (410, 120)
    fv.Region.text("ghost", 600, 700, size=14),
    fv.Region.circle("halo", 520, 300, 25),
    fv.Region.ellipse("trail", 200, 400, 60, 8, angle=30),
    fv.Region.polygon("vignetted", [(0, 0), (80, 0), (0, 80)]),
    fv.Region.point("star", 120, 210, marker="cross"),
    fv.Region.line("cut", 0, 50, 300, 50, arrow_end=True),
    fv.Region.box("tilted", 700, 500, 60, 20, angle=15),
])
v.load_regions("marks.reg")                # a ds9 region file, read here; replace=True drops
                                           # the regions added before
v.save_regions("out.reg", system="sky")    # the regions shown, as a ds9 file ("image": pixels)
img = v.frame("dark").data()               # numpy array back
hdr = v.frame("dark").header()             # its header records, without the pixels
img = v.frame().data()                     # whatever is on screen, opened files too
raw = v.frame("raw").data()                # an opened file you named "raw" (see below)
roi = v.frame().add_roi(100, 149, 200, 239) # pixels x 100–149, y 200–239
print(roi.pixels, roi.size, roi.bounds)    # (100, 149, 200, 239) (50, 40) edges
print(roi.stats().mean)                    # also count, median, std, mad, mad_std, skew, kurtosis, min, max, sum
cut = roi.data()                           # numpy cut-out ({layer: array} for mosaics)
for r in v.frame().rois():                 # ROIs drawn in the viewer too
    print(r.name, r.pixels)
v.frame().roi("roi1").move_to(0, 9, 0, 9)  # or .remove(); v.frame().clear_rois()
ring = v.frame().set_roi(fv.Region.circle("ring", 512, 300, 20.5))  # or Region.ellipse
vals = ring.data()[ring.mask()]            # the pixels inside; ring.stats() counts the same
v.frame().set_view(center=(512, 300), zoom=4)  # pan/zoom the window; fit=True
print(v.frame().view())                    # centre, zoom, visible bounds, plane
cube = v.frame("cube")
cube.set_view(plane=10)                    # show plane 10 of a cube
img = cube.data(plane=cube.view().plane)   # just the plane on screen (2-D)
ccd = v.frame("ccd")
ccd.set_trims([("only", "DATASEC")])       # as Regions ▸ Show Only; "without" removes
ccd.orient("flip_h", ["amp1"])             # "flip_v", "left", "right"; all layers if none
ccd.set_world(fv.LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm", ("FX", "FY")))
print(ccd.world().source, ccd.trims(), ccd.orientation())
v.show(data, "raw", trims=[("only", "DATASEC")], world=fv.WorldSettings(alt="B"))
h = v.histogram(source="roi1", bins=100)   # the Histogram panel's data (and settings)
# plt.stairs(h.counts, h.edges) plots it; also h.below, h.above, h.total, ...
s = v.fft(source="roi1", window="hann")    # complex spectrum: s.values, s.fx, s.fy
p = v.psd(source="roi1", method="welch", average="median", segment=128)   # p.density, p.fx, p.fy, p.variance
a = v.autocorrelation(source="roi1")       # a.correlation, a.covariance against a.lag_x, a.lag_y
# s.magnitude, s.phase; source="cutline:cut1" or "histogram" gives s.frequency
info, arrays = v.call_plugin("cutline", "get")   # any plugin method: JSON + arrays
v.on("updated", lambda e: print(e.target)) # events, on a background thread
for frame in camera:                       # live data: newer frames replace
    v.stream(frame, "camera")              # older ones the viewer has not shown
```

- Arrays are `(rows, columns)` with row 0 at the **bottom** (FITS convention,
  like matplotlib's `origin="lower"`); pass `origin="upper"` for top-down
  images. Any integer, float32/64, complex or bool dtype, either byte order.
- `show()` to an existing name updates it in place, keeping zoom, pan and
  levels. The window shows the most recently shown target; the **Targets**
  panel (Ctrl+T) lists them all, click one to show it. Files opened in
  the window are targets too, named after the file (`flat_001`; rename
  them in the Targets panel), so `v.frame("flat_001").data()` reads one
  and `v.targets()` lists it with `source="file:<path>"`. A file image
  too big to hold whole (see the manual's Opening data page) is read in
  parts: ROI data and statistics, histograms and profiles read only what
  they need, while `data()` and `v.math()` read it whole, and are
  refused (`FVoyagerError`, saying how big it is) above the viewer's
  *Read whole at most* limit. Right-click an
  entry to close it (closing a target also tells connected Python
  clients).
- `v.open_file(path, name="", hdu=None)` opens a file on the viewer's
  own computer as a target, as File ▸ *Open as Targets…* does (its
  mosaic placed by its profile; `hdu` for one entry, by index or by name:
  `hdu="AMPE"`, `hdu="/exposure/ccd5"`). Any file you can read works; `~` is expanded, but
  a relative path is taken from the viewer's working folder, not
  Python's, so pass absolute paths. The default name is the file's name
  without extensions; opening the same file again reloads it. A file with
  no image, only tables, gives a target with no layers. On a
  `fvoyager-server`, `open_file` reads files under its `--root` folders
  instead.
- `v.list_hdus(path)` lists a file's entries (`HduList` of `HduInfo`) in
  tree order: for HDF5 the root `/`, each group, then what it holds, each
  with `parent` (the group's index; `None` at the top and for FITS) and
  `ext_name` (EXTNAME or HDF5 path; `name` is its last part). Look an
  entry up by index or name (`hdus["/exposure/ccd5"]`), list a group's
  contents with `hdus.children(entry)` (`children()`: the top level), and
  `print(hdus)` shows the tree. `v.read_header(path, hdu=None)` gives an
  entry's header as `(key, value, comment)` records, as the Header panel
  shows it: FITS cards, a dataset's or group's attributes; `hdu` is an
  index or a name, `None` entry 0 (an HDF5 file's own attributes, or the
  primary HDU).
- `v.math(expression, name="", float64=False, recompute=False, **labels)` computes a
  numpy-like expression over targets into a new target and shows it
  (Image Math), on a viewer or a `fvoyager-server` alike:
  `v.math("flat1 - flat2")`, `v.math("(A - B) / 2", "half", A="flat1",
  B="flat2")`, `v.math("raw - mean(raw, axis=1)")` (each row's mean
  removed: reductions keep the reduced axis, as numpy's `keepdims=True`),
  `v.math("flat1 / flat1.EXPTIME")` (a header value: the layer's header,
  then its file's primary header), `v.math("exp['AMPF'] - exp['AMPE']")`
  (one layer of a mosaic, by name or profile label). Inputs are target names (opened files
  included), `` `backquoted names` `` for any others, or
  labels bound by keyword (`bindings={...}` for labels that clash with
  the method's own parameters). The functions are numpy's (`where`,
  `clip`, `sqrt`, `isnan`, …) with reductions `mean`, `median`, `sum`,
  `min`, `max`, `std`, `var`, `percentile` and their `nan…` forms, taking
  `axis=` (a number, `'x'`, `'y'` or `'plane'`). `&`, `|` and `~` are
  logical and bind below comparisons, so `where(A > 1 & B < 2, A, nan)`
  needs no brackets. Mosaics are computed per layer, matched by name,
  then label, then position; a one-layer input applies to every layer.
  The result is float32 (or float64), named `math (<first input>)` by
  default, and has the first multi-layer input's placement, trims, turns,
  world coordinates and ROIs, so `t.rois()[0].stats()` measures it at
  once; its source is `math:<expression>`. A target of that name is
  replaced, never one of the inputs. Layers left out come as a
  `MathWarning`; errors raise `FVoyagerError` with the place marked under
  the expression. With `recompute=True` the result follows its inputs:
  `v.math("raw - dark", "clean", recompute=True)` and then every
  `v.show(frame, "raw")` (or a stream) computes `clean` again (in the
  viewer on a worker thread, latest frame wins; on a server at once). It
  stops following when an input is closed, and a result that would
  recompute in a loop is refused. `v.check_math(...)` checks an expression without
  computing it (`MathCheck`: inputs, reference, notes, summary).
- The viewer's window can show several views (Window ▸ New View; see
  [Several views](../manual/views.md)). `v.views()` lists them
  (`WindowViews`: `views` of `WindowView` with `name`, `target`,
  `current`, `detached`; `arrangement`, `tiling`, `locks`, `blinking`).
  `v.new_view("dark")` adds a view showing a target (or nothing) and
  makes it current; `v.show_in("2", "flat")` shows a target in view `"2"`;
  `v.set_current_view("1")`, `v.close_view("2")` (its target stays),
  `v.rename_view("2", "dark")`; `v.arrange("tiled", tiling="row")` or
  `v.arrange("tabs")`; `v.detach("2")` / `v.detach("2", on=False)`;
  `v.lock(pan="world", levels=True)` (also `crosshair`, `colors`,
  `plane`, and `same_target=False` to let views of one target have their
  own levels and colours; `pan` is `""`, `"pixels"` or `"world"`); `v.blink(True,
  interval=0.5)`. `show()` acts on the current view, or with
  `view="2"` on that one (which becomes current). A "displayed" event's
  `view` names the view that now shows the target. A
  headless `fvoyager-server` has no window: these raise
  `FVoyagerError("unsupported")`.
- ROIs use the same 0-based, bottom-up pixel indices; `pixels` is
  inclusive. `Region.bounds` are pixel edges (`x0 - 0.5` … `x1 + 0.5`). Adding
  an ROI with an existing name moves it; a new one gets a colour of its own
  unless you give one. Drawing, moving or deleting an ROI
  in the viewer sends a regions event for that target
  (`v.on("regions_changed", ...)`), as do changes made from Python.
- Regions come in ds9's shapes: `Region.box` (turned by `angle` degrees),
  `circle`, `ellipse`, `polygon`, `point` (marker "circle", "box",
  "diamond", "cross", "x", "arrow" or "boxcircle", `size` in screen
  pixels), `line` (`arrow_start`, `arrow_end`), `text` (the text is the
  name; `size` in points) and `vector` (from a point, a length towards an
  angle, with an arrowhead). Angles are degrees counter-clockwise from +x.
  They are drawn, listed and exported with the image. An unrotated
  rectangle, a circle or an ellipse can be an ROI; `set_roi` refuses the
  others. Read back, `shape`, `cx`, `cy`, `rx`, `ry`, `angle` and
  `points` give the geometry and `bounds` the bounding box;
  `region.contains(x, y)` tests frame points (arrays too).
- A circle or ellipse ROI has its centre and radii snapped to half pixels.
  A pixel is inside when its centre is. `pixels` is the range of the
  pixels inside, `data()` the bounding box's cut-out, and `mask()` a
  bool array of the same rows and columns, True inside (`data()[...,
  mask]` gives the values); `stats()` counts only the pixels inside.
  `move_to` is for rectangles: move a round ROI with `set_roi`.
- `load_regions(path, replace=False)` and `save_regions(path=None,
  system="image")` read and write ds9 region files for what the window
  shows, as Region ▸ Import Regions… and Export Regions… do (see the
  manual's Regions page for the shapes, properties and coordinate
  systems). The file is read and written on the Python side;
  `save_regions()` without a path returns the text. Lines that cannot be
  read, and regions that cannot be written, come as a
  `fv.RegionFileWarning`. `add_regions` and `load_regions` work on an
  opened file as well as on a frame shown from Python.
- `set_view()` uses the same pixel coordinates; `zoom` is screen pixels per
  image pixel (1 = one to one). Values left out are kept. It changes the
  window when that target is on screen; otherwise the view is kept and
  applied when the target is next shown. `data(plane=n)` and
  `roi.data(plane=n)` return one plane of a cube instead of all of them.
- Trims, layer turns and world coordinates belong to each target and
  survive `show()` updates: `set_trims()`, `orient()` / `set_turns()` /
  `reset_orientation()` and `set_world()` (a `LinearWorld` set by hand;
  `use_header=False` ignores the header WCS, `alt="B"` picks an alternate
  one). Each replaces only its own part and returns the target's
  `FrameSettings`; `frame_settings()`, `world()`, `trims()` and
  `orientation()` read them back, and `v.on("settings", ...)` reports
  changes, made in the viewer too. Turns are keyed by layer name (`"#0"`
  for an unnamed layer). They apply at once when the target is on screen,
  otherwise when it is next shown. With **View ▸ Keep View** (Ctrl+K) on,
  switching keeps the window's settings instead and writes them to the
  target shown; *Keep View Parts* picks which, and **Swap with Previous**
  (Ctrl+B) blinks between the last two. `view().keep_view` and
  `view().keep_parts` tell a script whether that will happen.
- Several viewers: each gets a name (`fvoyager`, `fvoyager-2`, … or
  `--name`); `fv.connect("fvoyager-2")` picks one, `fv.list_viewers()` lists
  them. Without a name, `fv.connect()` takes the viewer started last, and a
  headless `fvoyager-server` (`window` is False in the list) only when no
  viewer is running. The status bar shows this viewer's name.
- Another machine: `fv.connect(ssh="me@desktop")` tunnels through SSH (needs
  key-based login). Viewers only listen on 127.0.0.1, and every request
  carries a per-viewer key from a user-only file, so other users cannot
  drive your viewer.
- `histogram(**settings)` returns the histogram selected in the Histogram panel, for the
  window's current image and plane; settings given (`source` = "image",
  "view" or an ROI name, `bins` = a count or a rule: "auto"/"fd", "scott",
  "doane", "entropy", "sturges", "rice", "sqrt" or "integer"; `bin_width` = fixed-width
  bins; `entropy_m` = M of the entropy rule (1–10); `range` = "data", "levels" or "manual", `low`/`high`, `log`,
  `cumulative`, `density`) change the panel first; `h.counts` are always counts, `h.densities` the densities; `h.bin_rule`, `h.bin_width` and
  `h.widened` report the bins used. Fitting: `fit` = a model id (from
  `v.fit_models()`, e.g. "gauss", "poisson_gauss"; True refits, False/None
  removes the fit), `fit_range` = (low, high), "levels" or None, `params` =
  {name: start value, or {"value", "fixed", "min", "max"}} (replacing what
  was set for the model), `statistic` = "poisson" or "least_squares",
  `integrate`, `auto_refit`. The fit is shown on the panel and returned as
  `h.fit`, a `HistogramFit`: `h.fit["sigma"]`, `.errors`, `.fixed`,
  `.derived` (e.g. FWHM), `.covariance`, `.reduced` (statistic per degree
  of freedom), `.converged`, and the curve `.x`, `.y` in counts per bin;
  `h.fit_error` says why a fit failed. For a bias frame, read noise in ADU:
  `v.histogram(fit="gauss", fit_range=(950, 1050)).fit["sigma"]`.
  `v.plugins()` lists the plugins and the methods
  `call_plugin()` reaches; `cutline.get` returns the drawn lines and their
  profiles (`<name>.distance`, `.value`, `.x`, `.y`), and for a line on every
  layer those of its `copies` (`<name>.copy0.value`, …).
- `export_image(path=None, **options)` draws the image as the viewer shows
  it, again at any size, as File ▸ Export ▸ Image… does: `area` ("view" or
  "image"), `zoom` (file pixels per image pixel) or `width` / `height`,
  `overlays`, `scale_overlays`, `colorbar`, `axes`, `scale_bar`, `format` ("png", "jpg",
  "tiff", "webp", "pdf"; by default from the path's suffix) and `timeout`
  (seconds to wait for tiles, 60). With a path the file is written on
  this machine, also over SSH; without one it returns the file's bytes if
  a format is given, else a (height, width, 4) uint8 RGBA array, e.g.
  `plt.imshow(v.export_image())` or
  `v.export_image("ccd.pdf", area="image", colorbar=True, axes=True)`.
- `fft(**settings)` returns the FFT panel's transform as a `Spectrum`:
  complex `values` (unnormalised, zero frequency at index `n // 2`), with
  `fx`/`fy` (2-D, cycles per image pixel) or `frequency` (1-D, cycles per
  unit of the series' x axis). Settings: `source` ("image", "view", an ROI
  name, "cutline:<name>" or "histogram"), `form` ("polar" / "cartesian",
  the panel display and target names), `window` ("none", "hann",
  "hamming"), `subtract_mean`. The 2-D result is also readable as
  `v.frame("fft.magnitude").data()` etc.
- `psd(**settings)` returns the power spectral density as a
  `PowerSpectrum`, and `autocorrelation(**settings)` an `Autocorrelation`;
  the FFT panel changes to show it. `density` is two-sided, in data units²
  per unit of frequency, so that its integral, `variance`, is the variance
  of the data. An `Autocorrelation` has the `covariance` in data units² and
  `correlation`, the same divided by its value at lag 0, against
  `lag_x`/`lag_y` (2-D, pixels) or `lag` (1-D). Settings: `source`,
  `window` and `subtract_mean` as for `fft()`; `method` ("periodogram"
  or "welch"), `average` of the segments ("mean" or "median"),
  `segment` (samples along each axis, 256) and `overlap` (Welch's, 0 to
  0.95). What they do is in the manual's [FFT page](../manual/plugins/fft.md).
- `Target.psd(area, ...)` and `Target.autocorrelation(area, ...)` take the
  same settings as arguments and need no window: for a target on
  `fvoyager-server` they run there and send only the result.
- `overscan(**settings)` returns the Overscan panel's correction as an
  `Overscan` with one `OverscanLayer` per layer: the corrected `image`, the
  `lines` / `measured` / `rejected` profile, the `model` subtracted per
  row (or column; `bias()` broadcasts it), `level`, `rms` and Chebyshev
  `coefficients`. Settings: `region` ("auto", a header keyword or an ROI
  name), `method` ("constant", "line" — or "row" / "column" — or
  "polynomial"), `statistic` ("median" / "mean"), `axis` ("auto", "rows",
  "columns"), `skip`, `order`, `clip_sigma`. `show_overscan(...)` also
  shows the corrected image and the panel.
- File ▸ Settings… can turn the API off.
