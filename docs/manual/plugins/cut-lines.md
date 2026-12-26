# Cut lines

Press **L** (Tools ▸ Draw Cut Line) and drag to
draw a line; hold **Ctrl** to keep it horizontal or vertical. Ends snap to
pixel centres. The **Cut Lines** panel (View ▸ Panels ▸ Cut Lines, **Ctrl+Shift+L**;
it also opens when the first line is drawn) plots the values along every line
against the distance from its start; *Width* averages an odd number of
pixels across the line (shown as a dashed band) using the *Mean* or
*Median*. The list beside the plot has an *Image* and a *Plot* checkbox
per line to hide it on the image or drop its profile from the plot
(right-click for all at once); double-click a name or right-click ▸
*Colour…* to recolour it on both. Click a line to select it, drag an end to move it or the line
to shift it (Ctrl constrains these too), Delete removes it. Shift+click or
Ctrl+click in the list selects several lines, to delete them or change their
width, colour, *Every layer* and *Colour by layer* together (see
[Selecting curves](index.md#selecting-curves)). Hovering the
plot marks the matching point on every line plotted, in its colour, at the
same distance along each; a shorter line has none past its end. A line has a gap where the
image has no data. *Copy* puts the profiles plotted on the
clipboard as text and *Export…* saves them as CSV.

## Which image a line is measured on

A line follows the view at first: it stays when another image is shown and is
measured on that one. To keep a line on an image, or to compare several, such
as an image before and after overscan correction, select the line and tick the
targets in *On: …* above the plot. It then has one curve for each, whatever
the view shows. The list's *Measured On* column names the target of every
curve; it is in italics for a line that follows the view.

- **The same pixels:** the line is at the same pixel coordinates in every
  target. Nothing is matched up, so if one image is turned or its pixels are
  numbered differently, the line lies on another part of it.
- **On the image,** a line is drawn only in views that show a target it is
  measured on. With several views, one that follows the view is drawn in the
  current view and in others showing the same target.
- **Moving the line** measures it again on all its targets, and new pixels in
  a target change its curve, even if no view shows it.
- **A closed target** leaves its last curve, marked *(closed)*. Untick it in
  *On: …* to take the curve off.
- Tick *What the view shows* to have the line follow the view again. With
  *Every layer*, the line is repeated on the layers of each target.

## The same line on every amplifier

Tick *Every layer* to repeat the selected line on every other visible layer
of a mosaic, for example on each amplifier. Moving, widening or hiding the
line does the same to its copies.

- **Colour:** the copies have the line's colour. Tick *Colour by layer* to
  give each layer a colour of its own.
- **The same place** is counted from the first pixel each layer read out,
  so a copy is mirrored where the readout is, and prescans and overscans line
  up in the plot. The readout order comes from the
  [instrument profile](../profiles.md) (or the Archon plugin). A layer
  without one is counted from its pixel (0, 0), as if stored in the order it
  was read. Files on a server are always counted this way for now.
- **Each line reads only its own layer.** Where it runs off that, its curve
  has a gap, also if another layer lies there.
- **In the list,** a line opens to show its copies by layer. Untick *Plot* to
  leave one out; pick one to have its curve stand out and see its position;
  pick the line to have it stand out with all its copies.
  *Delete* on copies alone only unticks them. The
  layer the line was drawn on is named below the plot.
- **On the image,** drag the line you drew; clicking a copy selects it.
  Hovering the plot marks the point on all those plotted.
- Right-click ▸ *Make Separate Lines* turns the copies into ordinary lines,
  to move each by itself. They get different colours.
