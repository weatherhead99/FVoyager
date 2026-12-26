# Regions, trimming and ROIs

## Regions

The **Regions** panel (View ▸ Panels ▸ Regions, Ctrl+R) lists the
image sections found in the header (any `*SEC` keyword such as DATASEC,
BIASSEC, TRIMSEC, DETSEC) with a checkbox each to outline it on the image.
When the file's [instrument profile](profiles.md) knows how the CCD was
read out, its image area, prescans and overscans are listed too (see
[CCD Regions](plugins/ccd-regions.md)).
Sections in this image's own pixels are shown by default; DETSEC, CCDSEC
and AMPSEC refer to other coordinate frames, so they start hidden and are
drawn dashed. `*SEC` keywords written in a non-standard form (e.g.
numpy-style `[2:4105:1,51:1074:1]`) are listed greyed out; hover over
them for the reason they are not drawn. Your choices are kept when
switching HDUs; right-click for Show all / Hide all. Double-click a row
(or right-click ▸ *Colour…*) to change its colour; right-click ▸ *Line
Style* (solid, dashed, dotted, dash-dot), *Line Width* and *Fill* (none,
the line's colour or any colour, with an *Opacity*) style its outline
and shade it. Choices are kept by name across HDUs (*Default Style*
undoes them); ROIs keep theirs with the ROI. Right-click a
row ▸ *Convert to ROI* to measure that section in the **ROIs** panel (and
from Python). In a mosaic a row
holds one section per layer and becomes one ROI each (`DATASEC_1`,
`DATASEC_2`, …). Dashed sections are converted where they are drawn,
i.e. in this image's pixels.

## Layer outlines

In a mosaic, the Regions panel has a **Layers** row: tick it to outline
every layer shown, with its label in the middle, to see which file and
HDU each part of the image comes from. The label is the layer's name
(as in the Layers panel), or a shorter one an
[instrument profile's `[labels]`](profiles.md#labels-short-names-for-the-layers)
makes from the headers, such as `5E` for output E of detector 5, or
that Python gives (`show(..., labels={...})`, see the
[Python guide](../python/guide.md)). The
outlines go round the pixels shown, so they follow trimming, turns and
hidden layers; a label is left out when its layer is too small on
screen. Like any row, it can be given a colour, line style and fill, and
it is saved by *Export Regions…*; it cannot trim the image.

## Region files (ds9)

**Region ▸ Import Regions…** adds the regions of a ds9 region file (`.reg`)
to the image shown, and **Region ▸ Export Regions…** saves the regions
shown in the Regions panel (header sections, ROIs and added regions; not
the ones you have hidden) as one. **Region ▸ Remove Added Regions** takes
off what was imported, and regions added from Python.

- **Shapes:** circle, ellipse, box (turned or not), polygon, point (ds9's
  point types and sizes), line (with arrowheads), vector and text.
  Annuli, pandas, projections, rulers, compasses, segments and composite
  regions are skipped, and the lines skipped are listed when the import
  is done.
- **Properties:** `text` becomes the region's label (a region without
  one is named after its `tag`, or its shape, with no label); `color`,
  `width`, `dash`, `fill`, `font` (text size), `textangle`, `point`,
  `line` and `vector` are kept. ds9 has one dash pattern, so dotted
  outlines come back dashed.
- **Coordinates:** `image` is the image's own pixels counted from 1, as
  in ds9; in a mosaic it is the mosaic's pixels counted from 1.
  `physical` goes through the header's `LTM`/`LTV` keywords when there
  are any, else it is `image`. Sky coordinates (`fk5`, `icrs`, `fk4`,
  `galactic`, `ecliptic`, `wcs`) go through the header's WCS, in
  sexagesimal or degrees, with sizes in `"`, `'` or degrees, and only
  when the file's sky system is the header's own (`fk5` and `icrs`
  count as one): FVoyager does not convert between sky systems.
- **Exporting** asks whether to write image pixels or, if the header has
  a sky WCS, its sky system, in degrees with sizes in arcseconds.
- A box turned by a multiple of 90° (as many files have) is read as an
  unrotated rectangle, so it can be made an ROI or used to trim.

## Trimming

Right-click a row of the Regions panel ▸ *Show Only “…”* to
show just that region (e.g. DATASEC, or DETSEC in a DETSEC mosaic: no
prescan or overscan), or ▸ *Trim Off “…”* to cut it off the edge of the
image (e.g. BIASSEC; a region in the middle cannot be cut off). In a
mosaic every layer is trimmed by its own section; ROIs work too (an ROI
shown only follows it as you move it). Steps add up (trim off BIASSEC,
then a prescan); *Show Only* starts afresh, picking an item again undoes
it, and *Undo Trimming* undoes all. Trimming only hides pixels (cursor,
statistics, FFT and histogram of the whole image follow it; the data and
the Overscan plugin still use them), and it is kept while switching HDUs,
mosaics and targets, e.g. the overscan-corrected image. Trimmed rows are
marked in the panel. Regions in another frame (dashed) cannot be used.

## ROIs

Press **R** (Region ▸ Draw ROI, or the toolbar button) and drag,
or Shift+left-drag at any time, to draw an ROI. It is a rectangle, a
circle or an ellipse, as chosen in Region ▸ ROI Shape (or the arrow next
to the toolbar button; choosing a shape there also starts drawing, and
the choice is remembered). Each new ROI gets a colour of its own, which its
histogram has too; after six the colours repeat:

- a **rectangle** is dragged corner to corner, and its edges snap to whole
  pixels;
- a **circle** is dragged from its centre outwards;
- an **ellipse** is dragged by its bounding box.

A circle's or ellipse's centre and radii snap to half pixels, so the
centre is on a pixel or on a pixel corner. A pixel counts when its centre
is inside. Click an ROI to select it, then drag inside to move it or drag
a handle to resize it: a rectangle's edges and corners, a circle's rim,
or the ends of an ellipse's axes (the first axis's handles also turn it).
Esc cancels a drag, Delete removes the selected ROI. A circle's or
ellipse's statistics count only the pixels inside; *Set Levels from ROI*
and the FFT plugin use its bounding box, and the Overscan plugin, *Show
Only* and *Trim Off* need a rectangle. A circle or ellipse read from a
region file can be made an ROI from the Regions panel (right-click ▸
*Convert to ROI*). The **ROIs** panel
(View ▸ Panels ▸ ROIs, Ctrl+Shift+R) lists each ROI's position, size and
statistics of the visible layers on the current plane (N, mean, median,
std, σ MAD, skew, kurtosis, min, max, sum; NaN and BLANK pixels are
skipped), updating live
while you drag. Std is the population standard deviation; σ MAD is the
median absolute deviation times 1.4826, an estimate of the noise σ that
hot pixels and cosmic rays barely move; skew is the population skewness
and kurt the excess kurtosis, both 0 for Gaussian noise (a positive
kurtosis means heavy tails, such as hot pixels). Right-click a row to rename, recolour, restyle (line
style, width, fill and opacity), delete or copy it (copied as
tab-separated text), or to delete all. Right-click ▸ *Set Levels from
ROI* sets the levels from only that ROI's pixels with the *Auto*
button's method (once: moving the ROI later leaves them; with per-layer
levels only the layers it covers change). Double-click its name to change
its colour (also from the Regions and Histogram panels). Python sees the colour and
style (`roi.set_style(line_style="dotted", fill=True, opacity=0.3)`;
moving an ROI keeps them). ROIs belong to the target or file
shown and are dropped when another file is opened. Right-click ▸ *Copy
to All Images* (or *Copy All ROIs to All Images*) puts an ROI on every
other open image — the file and each target, such as the
overscan-corrected one — at the same place, so switching between them
keeps it there; ROIs of the same name are replaced, after asking if
they were somewhere else. It is a copy: moving it later moves only the
one on the image shown.
