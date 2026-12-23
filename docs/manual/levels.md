# Levels and stretch

The histogram right of the image sets which values the colour map spans, and how
(the stretch).

## Levels

Drag the yellow lines on the histogram to set the low/high
levels, or the band between them to move both. *Min/Max* uses the data
range. *Auto* uses the auto-levels method chosen from its arrow:
*Percentiles* (0.5–99.5 % by default; 0.1–99.9 to 5–95 %, or
*Custom…*), *ZScale* (as in ds9 and IRAF, good for sky images with
bright stars; *ZScale Contrast…* sets its contrast, 0.25 by default,
larger narrows the levels) or *σ-clipped* (the median ± 3σ after
clipping outliers, good for bias, dark and flat frames with hot pixels
or cosmic rays; *σ-Clipped Width…* sets the 3). The method chosen is
used for every view and whenever levels are set automatically (a new
file, HDU or plane reset, per-layer levels), and is kept between runs;
the *Auto* button's tooltip names it. *Box* (or View ▸ Levels from
Box, B) sets the levels from part of the image: drag a box on it and
the levels come from the pixels inside, with the Auto method; the tool
then turns itself off, so dragging pans again (Esc cancels, a click
does nothing). For a lasting area, right-click an ROI in the ROIs panel
▸ *Set Levels from ROI*. Over a server's image, before its full
resolution has arrived, the status bar says the levels came from the
overview. The stretch (linear,
sqrt, log, asinh) is chosen below the histogram. The *Log* button next
to *Auto* / *Min/Max* switches both histograms between log counts (the
default) and linear counts. Right-click the histogram's value axis for
*Scientific notation* (labels like `1.25e4`), which keeps the axis narrow.

## Zooming the levels histogram

Right-drag on it to zoom the value axis
about the pointer (drag up to zoom in, down to zoom out) for finer level
placement; when you let go it is recomputed with full resolution over the
zoomed range. While zoomed, left-drag outside the level band to pan.
Right-click (without dragging) → *Reset zoom* returns to the full range.

## Stretched histogram

Right of the gradient bar is a histogram of the
pixel values *after* the levels and stretch, on the same axis as the bar,
so each bin sits beside the colour those pixels get. Changing the stretch
or levels updates it (from a pixel sample while dragging the levels, then
from every pixel when you let go). Each bin is filled with the colour
those pixels get (File ▸ Settings ▸ Canvas turns that off for a plain
fill). ▲/▼ give the percentage of pixels clipped above the
high level or below the low level. The *Stretched histogram* checkbox
under the stretch selector shows or hides it.
