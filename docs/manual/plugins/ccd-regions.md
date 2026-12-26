# CCD Regions

Open it with Tools ▸ CCD Regions. Regions for a CCD's
readout layout when the header has no (or wrong) sections. *Enable CCD
regions* adds them to the region list, where other panels such as
Overscan use them; to hide them from view but keep them, untick them in
the Regions panel instead. When an instrument profile gives a layer's
readout, its regions are listed without enabling anything, as header
sections are, with *profile* as their source (*ccd* for those set up
here). Otherwise, give the
serial and parallel *Prescan*, the *Image area* (light-sensitive
columns × rows) and the *Binning* along the image's x and y (counts are
physical pixels, divided by the binning), which way the *Serial
register* runs — along x, or along y for files that store the detector
transposed — and the *Readout corner* — where the amplifier is in the
image's own pixels (FITS pixel 1,1 at the bottom left); a mosaic's
layers each get a corner in the table, which gives it as it appears on
the canvas, so a layer flipped or turned shows it moved (and choosing
one there means the corner as shown).
Whatever is left of each layer is the serial and parallel overscan.
Layers placed by an instrument profile take their corner, serial axis,
prescans and image area from the profile instead (their corner can't be changed in
the table; binning still comes from the panel). An HDU shown on its own
gets its readout from the file's profile too. While every layer shown
takes its readout from a profile, the panel shows the profile's
prescans, image area, serial axis and corner greyed out, and *Enable CCD regions*
ticked. Untick *Use the
instrument profile's readout* to set them by hand (then *Enable CCD
regions* adds yours) or to have none; the choice is
remembered with the file like the other settings.
The *image area*, *serial prescan*, *serial overscan*, *parallel
prescan* and *parallel overscan* join the region list like header
sections (*Show Only*, *Trim Off*). The Overscan panel uses the *serial
overscan* and the *image area* when the header has no BIASSEC or
DATASEC, or the file's instrument profile ignores them. The settings are remembered
per file (and, for a split Archon frame, for its taps), so a file opened
again gets its own geometry back; a file with none gets the last one
used. With *Remember how files were shown* off, only the last one used
is kept.
Python: `viewer.ccd_regions(serial_prescan=50, columns=2048, rows=4096,
corner="bottom-right")`.
