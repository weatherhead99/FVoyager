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

## Window/level drag

With *Right drag: Window/level* in the status bar, right-dragging the
image moves and resizes the levels. Drag left or right to move them
(rightwards raises them, so the image darkens) and up or down to narrow
or widen them (up narrows, for more contrast). Dragging across the
canvas's full width moves them by their own width; its full height
narrows or widens them tenfold. The steps are even in the stretch, so
with a log stretch a drag moves through the faint values as smoothly as
the bright ones. The level markers on the histogram follow the drag
(unless the levels are per layer), and Auto or Box replace the result
as they replace levels set by hand. With per-layer levels, the layer you
press on changes; press outside every layer to change them all.

## Contrast and bias

With *Right drag: Contrast/bias*, right-dragging changes the colour
map's contrast and bias, as ds9 does, and leaves the levels alone: the
colours slide along the values (left/right, the bias) and squeeze or
widen around them (up/down, the contrast) after the stretch. Contrast
below 1 leaves the colour map's ends unused. The canvas, its colour bar
and the coloured stretched histogram show it; the gradient bar keeps
showing the colour map itself, for editing. While contrast and bias
aren't 1 and 0.5, the histogram panel also shows:

- blue dashed lines on the data histogram, inside the levels, at the
  values where the colours reach the colour map's ends, with the region
  between them shaded blue: that is where the colours actually change;
- on the stretched histogram, blue dashed lines at the same places and
  blue hatching beyond them, where every pixel gets an end colour; its ▲/▼
  percentages count those pixels too;
- a button beside the stretch selector with the values, e.g.
  `C 1.80  B 0.42`, which resets them to 1 and 0.5 when clicked (a
  right double-click on the image does the same).

Drag a blue dashed line on the data histogram to move where the
colours reach that end of the map (the contrast); the other end stays
put, and the levels don't change. Drag inside the blue region to slide
the colours along the values without changing their spread (the
bias), as dragging inside the orange band moves the levels. While
contrast and bias are 1 and 0.5 the lines sit on the level edges and
are hidden: Shift-drag a level edge to pull that end of the colours
inwards, or Shift-drag inside the band to move the bias. Shift also
grabs a blue line lying right next to a level edge, which the edge
would otherwise take. Dragging the lines keeps both ends inside the
levels, so it only raises the contrast; use the right-drag for
contrast below 1.

Contrast and bias are part of *Stretch and Colour Map*: a file opened
again comes back with them, and [Keep View](keep-view-and-memory.md)
carries them. From Python, `set_display(color_contrast=…,
color_bias=…)` sets them.

Contrast and bias work on the colour table, so a high contrast uses
only part of it: at contrast 10, about 400 steps span the screen, and
fine structure in 16- or 32-bit data with wide levels can look banded.
The window/level drag narrows the levels themselves and doesn't band.
For values beyond the levels, contrast/bias keeps the colour of the
levels' ends, while window/level gives them colours of their own.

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
