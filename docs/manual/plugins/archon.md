# Archon

Open it with Tools ▸ Archon Taps. Splits a frame saved by the
Archon GUI — one image of all CCD outputs, with nothing in the header
saying where they are — into one layer per tap. *Open .acf…* (or
*Paste…* the [CONFIG] lines) of the configuration the frame was taken
with; the panel lists its taps (`TAPLINEn`: channel, which way each line
is read, gain and offset) and the frame they make (`PIXELCOUNT` ×
`LINECOUNT` per tap, side by side in tap order; `FRAMEMODE` 2 puts the
first half of the taps in a row from FITS row 1, filled upwards, and the
second half in the row above, filled from the last row down — the
Archon's "top" is the start of its buffer, which the Archon GUI saves as
FITS row 1 and draws at the top of its window). Show the
frame on its own and press *Split Image*: the target **archon** gets a
layer per tap, named after it (e.g. `AM37L`), each holding the tap's
pixels in readout order (pixel (0, 0) read first) with the tap's
details in its header (`ARCHTAP`, `TAPGAIN`, `TAPOFFS`, `TAPBLOCK`, …).
The layers are placed where the taps were, so the detectors look as
recorded, or with *Flip taps to readout order* unflipped in the same
places. *Archon GUI orientation* turns the result upside down to match
the Archon GUI, which draws the first line of its buffer (FITS row 1) at
the top, where ds9, ginga and FVoyager draw row 1 at the bottom; only
the layers' placement changes, not their pixels or headers. Either way, CCD Regions with readout corner *Bottom left* finds
every tap's prescan and overscan (its table shows where that corner
ends up for each tap), and the Overscan panel then corrects each tap.
*Show taps as regions* outlines every tap: the layers of the split
result, or the tap blocks of an unsplit frame of the configuration's
size, where Regions ▸ *Show Only* views a single tap. HDR frames (`SAMPLEMODE` = 1: 32-bit words of a 16-bit value
and a 16-bit fraction) are rescaled to 16-bit units as float32 unless
*Rescale HDR* is unticked. A frame whose size does not match the
configuration is refused. Only [CONFIG] is read (the Archon GUI ignores
the [MODE_*] sections, which are camerad's). Python:
`viewer.archon(acf="deimos.acf", regions=True)`, `viewer.archon_split()`.
Each split is remembered with the file: with *Split again* ticked (the
default), a frame split before is split again with the same
configuration and options the first time it is shown after the file is
opened, and the panel says so; going back to the raw frame afterwards
shows it unsplit.
