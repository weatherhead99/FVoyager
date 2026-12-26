# Plot

Press **P** (Tools ▸ Plot). Plots 1-D data from the other panels and from
tables, several curves over one another. The list beside the plot has a
section for each kind; tick a curve to show it.

**What the other panels plot** is listed by itself, in italics and not
ticked, once it exists. The Plot panel never makes any of it: draw the cut
line, or open the Histogram or Overscan panel, first. Until then the list is
empty.

- *Cut lines:* each line's profile.
- *Histogram:* the counts of each histogram plotted there, with the panel's
  bins and range.
- *Overscan:* the overscan profile of the layer chosen in the
  [Overscan panel](overscan.md): the median or mean of the overscan pixels in
  each row (or column), as measured, before a constant or polynomial is
  fitted to it.
- *Tables:* the column of the current cell in the [Table panel](table.md).

Once ticked, these follow their panel, also while that is closed: they change
with the image, the line or the settings. *Keep Copy* adds the selected curves
again as they are now, to compare them with later ones.

**Table plots:** click *Plot…* in the Table panel, or right-click a column ▸
*Plot Column …*. Choose the column to plot, what to plot it against (the row
number or another column), and the columns that hold its errors, if there are
any. These stay as they are when another table is shown.

- **The list:** double-click a curve to rename it; clear the name to have its
  own back. *Remove* (Delete) takes table plots and copies off the list; what
  another panel plots can only be unticked. *Colour…* and the style apply to
  the selected curves; for several at once and *Grey Others*, see
  [Selecting curves](index.md#selecting-curves). Click a section's arrow to
  fold it away.
- **Style:** *Automatic* draws a line for equally spaced data, points for
  one column against another and steps for a histogram; or choose *Line*,
  *Points*, *Line and points* or *Steps*. A line joins points in the
  table's order.
- **Log x**, **Log y:** logarithmic axes. Points at or below zero cannot be
  shown on them; the line below the plot says how many there are.
- **Reading values:** the curve's name and the values of the point under the
  mouse are given below the plot.
- **Copy** puts the curves shown on the clipboard as tab-separated text,
  **Export…** saves them as CSV: one line for each point, with the curve's
  name when there are several.

Zooming is as in [the other plots](index.md#zooming-the-plots). Curves too long
for the screen are thinned so that the lowest and highest values stay visible.
Error bars are left out for curves of more than 20,000 points, and only the
first 16,777,216 rows of a table are plotted. Ticks, table plots and copies
are not kept when FVoyager is closed.
