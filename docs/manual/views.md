# Several views

The window can show more than one image at once, each in its own *view*:
`flat1`, `flat2` and `math (flat1)` side by side, say, or two exposures
blinked one after the other. Window ▸ New View (Ctrl+Shift+N) adds a view
showing what the current one shows, at the same zoom; *Show in New View*
on a target's right-click menu in the Targets panel shows that target in a
new view.

## The current view

One view is the *current* one: the last one clicked. With more than one
view on screen it has a thin highlighted border and a bold caption. Every
panel follows it (the histogram and levels beside the views, HDUs, Layers,
Header, Regions, ROIs, the plugins), and so do the menus and shortcuts.
Clicking a target in the Targets panel shows it in the current view; the
list marks the targets other views show with `[view 2]`. Each view keeps
its own zoom, history (Image ▸ Swap with Previous) and flips.

Any number of views can show the same target, opened files included;
they show the same HDU or mosaic, with the same levels, stretch and colour
map (changing them in one changes them in all, unless Window ▸ Lock ▸
*Same Target: Levels and Colours* is off; see below), each at its own
zoom and pan. A view that is not current shows, without handles, the
[cut lines](plugins/cut-lines.md#which-image-a-line-is-measured-on) measured
on its target, and follows them as they are drawn or moved. To see two HDUs of one file side by
side, right-click the other HDU in the HDU list ▸ *Show in New View*: it
becomes its own target (`mef[AMPB]`) in a new view, and the first view
stays as it was. Image ▸ Duplicate Target (Ctrl+Shift+T) is the other
way: copy, then switch the copy.

Window ▸ Next View (Ctrl+Tab) and Previous View (Ctrl+Shift+Tab) step
through the views; Rename View… names one (views are numbered `1`, `2`,
… otherwise); Close View (Ctrl+W, or the ✕ on its caption) closes one,
leaving what it showed in the Targets panel. The last view cannot be
closed.

## Arranging

Window ▸ Arrange picks how the views share the window, once there are two
of them (with one, it is greyed out):

- **Tiled:** every view at once, in a grid that follows the window's
  shape, or in *One Row* or *One Column*. Drag the dividers to resize;
  *Even Out* makes them equal again. Each view has a caption with its name
  and what it shows.
- **Tabs:** one view at a time, with a tab for each above it. Drag tabs to
  reorder the views.

The arrangement is remembered between runs; the views themselves are not
(the window starts with one).

## Detached views

Window ▸ Detach View, or the ⇱ on a view's caption, moves a view into a
window of its own, e.g. on a second screen. It has no menus or panels of
its own: clicking it makes it the current view, and the main window's
panels, menus and shortcuts act on it. Window ▸ Attach View, the ⇲ on its
caption, or closing its window puts it back. The main window keeps at
least one view. A detached window comes back where it was.

## Locks and blink

Window ▸ Lock keeps the views in step with the current one, as ds9's Lock
menu does:

- **Pan and Zoom:** in pixels, or in world coordinates (the same world
  point in the centre, at the same world scale); views without matching
  world coordinates stay where they are.
- **Crosshair:** the cursor's place is marked in every other view (in
  world coordinates when pan and zoom are locked so).
- **Levels**, **Colours** (colour map, stretch, contrast/bias) and **Cube
  Plane**.
- **Same Target: Levels and Colours** (on by default): views showing the
  same target share its levels, colour map, stretch and contrast/bias.
  Turn it off to show one image two ways side by side, say linear and
  log, or two colour maps; each view then keeps its own, whichever is
  current. Turning it back on gives them the current view's.

The locks are remembered between runs.

Window ▸ Blink ▸ Blink Views (Ctrl+Shift+B) shows the views of the main
window one after another, every 0.25 to 2 seconds (set in the same menu);
any key or click stops it. Blinking tiled views switches to tabs while it
lasts.
