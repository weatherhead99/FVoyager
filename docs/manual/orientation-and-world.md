# Orientation and world coordinates

## Orientation

Right-click layers in the Layers panel (select several
with Ctrl or Shift), or use Image ▸ Orientation for a single image, to
*Flip Horizontally*, *Flip Vertically* or *Rotate 90° Left/Right*. A layer
turns about the lower-left corner of its box; its header sections go
with it, and the cursor readout still gives the layer's own pixels. The
turns are kept per layer name and per HDU, mosaic or target (updates of
a target keep them), and remembered with the file (see [Memory](keep-view-and-memory.md#memory)), until
*Reset Orientation*. Keep View carries them to other HDUs.

## World coordinates

A FITS header's WCS (read with wcslib, if
FVoyager was built with it) adds world coordinates to the cursor
readout: RA and Dec as sexagesimal, other axes with their units (e.g.
`FOCX 0.135 mm`). A mosaic uses its layers' WCS only when they all have
one and agree to half a pixel. When the world coordinates run along the
axes (a linear WCS such as a focal plane in mm), the axes are labelled
in world units; View ▸ Axes ▸ *Pixels* keeps them in pixels. A bad or
inconsistent WCS is named in the status bar, and the readout's tooltip
says where the world coordinates came from. Image ▸ World Coordinates…
chooses between the header WCS (and which of its descriptions) and a
map set by hand: a unit, axis names, the size of a frame pixel and a
reference point, e.g. "frame pixel (0, 0) is at (-61.4, 30.2) mm". A
preview draws where each layer lands, with a dot on its first pixel,
and updates as you type; Apply tries it on the image. From Python:
`set_world()` (see the [Python guide](../python/guide.md)). A mosaic placed by an instrument profile has
the profile's focal-plane map; one set by hand still wins over it.
