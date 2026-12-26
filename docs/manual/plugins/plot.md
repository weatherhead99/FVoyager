# Plot

Press **P** (Tools ▸ Plot). Plots 1-D data that has no panel of its own,
such as table columns, several curves over one another.

**From a table:** click *Plot…* in the [Table panel](table.md), or
right-click a column ▸ *Plot Column …*. Choose the column to plot, what to
plot it against (the row number or another column), and the columns that
hold its errors, if there are any.

**From another panel:** *Add* lists what the others offer: each cut line,
the histogram, the overscan profile, the Table panel's current column. A
curve is a copy. It stays as it was when the image or the line it came from
changes, so that you can compare it with a later one.

- **The list** beside the plot: tick a curve to show it, double-click to
  rename it. *Remove* (Delete), *Colour…* and the style apply to the
  selected curves.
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
first 16,777,216 rows of a table are plotted. The curves are not kept when
FVoyager is closed.
