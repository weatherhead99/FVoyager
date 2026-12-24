# Opening data

What FVoyager opens and how: single files, the HDUs or datasets inside them, mosaics of
many HDUs and files, and data that lives on another computer.

## Files

File ▸ Open, drag a file onto the window, or pass it on the
command line. The first image HDU with 2-D data is shown. NumPy `.npy`
files (`numpy.save`) open the same way and look as they do with
`fv.show(a)`: the last axis is x, row 0 is at the bottom
(`origin="lower"`), and further axes are planes. Any plain dtype works
(bool, integers, float32/64, complex; either byte order, C or Fortran
order); the header panel shows the dtype and shape. Archon GUI `.raw`
frames (`name_WxH_N.raw`: no header, the size only in the name) open
as uint16, or uint32 for HDR frames, oriented like the GUI's FITS files,
so the Archon plugin splits them the same way.

## HDF5 and MATLAB

Every dataset of an HDF5 file is listed in the
**HDUs** panel by its path (`/entry/data`); numeric ones are images
(oriented as `.npy` files), others (strings, references, records) show
only their attributes. The header panel lists the dataset's type, shape,
chunking and compression filters, then its attributes; a numeric
`_FillValue` attribute marks no-data pixels. Datasets using filters
outside the HDF5 library (Blosc, LZ4, bitshuffle) need the filter plugin
and `HDF5_PLUGIN_PATH`. MATLAB MAT-files saved with `-v7.3` are HDF5
inside and open the same way, with variables shown as `imagesc(A)`
shows them (columns along x, row 1 at the top); `logical` arrays are
masks, struct fields are listed as `/s/field`, and `char`, `cell` and
sparse variables are listed without an image. Older (v5/v7) MAT-files
are not HDF5 and are refused with a hint to re-save them with `-v7.3`.

## HDUs

Files with several HDUs open the **HDUs** panel (View ▸ HDU List,
Ctrl+E) listing every HDU with its EXTNAME, kind, size and pixel type.
Click a row (or use the arrow keys) to display it; Ctrl+PgDown/Ctrl+PgUp
step through the image HDUs. HDUs without pixels (tables, empty
extensions) show their header instead. Each HDU is shown as you last
left it (zoom and pan, levels, colour map, flips, trims); one not shown
before keeps the zoom and pan of a same-sized HDU, with its own levels.
To carry the current settings along instead, use
[Keep View](keep-view-and-memory.md#keep-view).

## Mosaics

File ▸ Open Mosaic… (Ctrl+Shift+O), or View ▸ Show All HDUs
as Mosaic (Ctrl+M) for the open file, places all its image HDUs on one
canvas; select several files there to place all their HDUs together,
or add files to the open file's mosaic with File ▸ *Add Files as
Layers…*. File ▸ *Open Whole Exposure* adds the other files of the open
file's exposure, found in its folder by its
[profile's `[group]`](profiles.md#group-which-files-belong-together). Layers
from several files are named by what tells the files apart ("5 AMPE").
Dropping several files on the window opens them as one mosaic too.
Symlinks (e.g. into a git-annex store) keep their own names and folder,
whether opened from the dialog or dropped from a file manager.
Placement uses the DETSEC keywords (showing each HDU's DATASEC,
flipped as needed); files without them are laid out as a grid. The
**Layers** panel (Ctrl+L) shows the layout used and has a checkbox per
layer; select a layer, or click it on the image, to see its header, and
double-click it to open that HDU on its own. Right-click ▸ *Show Only
Selected Layers* hides the others (and *Show All Layers* brings them
back); with one layer shown, View ▸ Next/Previous Image HDU
(Ctrl+PgDn/PgUp) steps through the layers (keeping the zoom and pan
with Keep View on, when the layers are the same size). For a mosaic that is not a
file's, such as a split Archon frame, double-clicking a layer shows it
alone. A hidden layer's regions (header sections, CCD regions, Archon
taps) are hidden with it. Levels are shared across
layers unless *Auto levels per layer* is ticked. The status bar names the
layer under the cursor, and the Regions panel's *Layers* row outlines
every layer with its name, or a short label from an instrument profile
(see [Layer outlines](regions-and-rois.md#layer-outlines)). Ctrl+M again
returns to single-HDU view.

## Servers

For data on another computer: run `fvoyager-server` on the
computer where the data is, e.g. in `tmux` or with `nohup`:
`fvoyager-server --name lab --root /data` (`--root` may be given more
than once; the default is your home folder). In the viewer, File ▸
Connect to Server… takes a *Host* as `ssh` knows it (`user@host`, or a
Host from `~/.ssh/config`, jump hosts included; key or agent login is
needed), *Find Servers* lists what runs there, and *Connect* opens the
**Servers** panel (View ▸ Servers). It lists the server's targets and
the files under its roots: double-click a target to show it, a file to
open it there (or one HDU of it). Only the tiles you look at are sent,
at the resolution shown. Scripts on that computer use `fv.connect()` as
with a local viewer, and their targets appear in the panel. Trims, flips
and world coordinates of a server's target are kept in step both ways:
set them from a script there or in the viewer. If the connection drops
(sleep, a network change), the panel shows *(reconnecting…)* and the
viewer reconnects by itself, also to a server that was restarted with
the same name; images that did not change stay drawn. Several servers
can be connected at once.
