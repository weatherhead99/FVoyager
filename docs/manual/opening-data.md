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

An HDF5 file is listed in the **HDUs** panel as a tree: the file itself
(`/`), its groups and its datasets, each under its group, with the full
path (`/entry/data`) in the tooltip. Numeric datasets are images
(oriented as `.npy` files); click the root or a group to see its
attributes in the Header panel, and other datasets (strings, references,
records) likewise show only their attributes. The header panel lists the dataset's type, shape,
chunking and compression filters, then its attributes; a numeric
`_FillValue` attribute marks no-data pixels. Datasets using filters
outside the HDF5 library (Blosc, LZ4, bitshuffle) need the filter plugin
and `HDF5_PLUGIN_PATH`. MATLAB MAT-files saved with `-v7.3` are HDF5
inside and open the same way, with variables shown as `imagesc(A)`
shows them (columns along x, row 1 at the top); `logical` arrays are
masks, struct fields are listed as `/s/field`, and `char`, `cell` and
sparse variables are listed without an image; a struct is a group in
the tree, with its fields under it. Older (v5/v7) MAT-files
are not HDF5 and are refused with a hint to re-save them with `-v7.3`.

## HDUs

Files with several HDUs open the **HDUs** panel (View ▸ Panels ▸ HDU List,
Ctrl+E) listing every HDU with its EXTNAME, kind, size and pixel type.
Click a row (or use the arrow keys) to display it; Ctrl+PgDown/Ctrl+PgUp
step through the image HDUs. HDUs without pixels (tables, empty
extensions, HDF5 groups) show their header instead, also for a target
made from a file and for a file on a server. Entries are numbered in the
order the list shows them, and what each one remembers is kept under its
name (EXTNAME or HDF5 path) when the file has just one of that name, so
it survives a file whose entries are renumbered. Each HDU is shown as you last
left it (zoom and pan, levels, colour map, flips, trims); one not shown
before keeps the zoom and pan of a same-sized HDU, with its own levels.
To carry the current settings along instead, use
[Keep View](keep-view-and-memory.md#keep-view).

## Mosaics

File ▸ Open Mosaic… (Ctrl+Shift+O), or Image ▸ Show All HDUs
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
back); with one layer shown, Image ▸ Next/Previous Image HDU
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

## Several files at once: targets

The window has one open file, but it can hold any number of images as
**targets**, listed in the **Targets** panel (Ctrl+T); click one to show
it. Two flats and two biases, say, can sit side by side there while you
open other files.

- **Image ▸ Add to Targets** (Ctrl+Shift+T, or right-click the file's
  entry in the Targets panel) keeps what is on screen, the HDU shown or
  the mosaic, as a target, with its trims, turns, world coordinates,
  levels, view, ROIs and regions. The file stays open underneath, so you
  can pick another HDU and add that too. The pixels are shared, not
  copied, but stay in memory until the target is closed. With a target
  on screen it adds a copy of what that target shows under a new name:
  a file target switched to one HDU gives `flat_001[AMPE]` beside the
  original, which is left as it was. The copy keeps the file, so its HDU
  list and Ctrl+M still work.
- **Layers panel ▸ right-click ▸ Add Layer to Targets** makes one layer
  of a mosaic (the open file's or a target's) its own target, with no
  need to switch to it first. A file's HDU is named `flat_001[AMPE]` and
  linked to its file; with several layers selected, each becomes a
  target. The layer keeps its place in the mosaic's coordinates, so its
  ROIs still fit.
- **File ▸ Open…** and **Open Mosaic…** have a checkbox, *Open as a new
  target, keeping what is open*. Checked, the file (or, for Open Mosaic,
  the files as one mosaic) becomes a new target shown in the current
  view, and the open file and other targets stay; unchecked, it replaces
  the open file as before. The box remembers its last state. To show it,
  the dialog is Qt's own rather than the desktop's.
- **File ▸ Open as Targets…** opens one or more files, each as its own
  target, the way the window would show it (its image or, with several
  image HDUs, its mosaic, placed by its [profile](profiles.md)). The open
  file doesn't change; the last one is shown.
- **Dropping files** opens them, replacing the open file, unless File ▸
  Settings ▸ *Dropped files* says *Add to targets*. Hold Ctrl while
  dropping to do the other one for that drop.
- A target is named after its file, without extensions (`flat_001`),
  plus the extension name for one HDU of several (`flat_001[AMPE]`).
  Adding the same file and HDU again replaces its target. Right-click a
  target ▸ **Rename…** to give it a short name such as `flat1`, which is
  how Python (`v.frame("flat1")`) knows it. The tooltip says which file
  it came from.
- A target made from a file still knows its file, or all its files for
  a whole exposure. The HDU list shows the file's entries, Ctrl+M switches
  between the mosaic and one HDU (the layer shown alone, else the first),
  and *Open Whole Exposure* and *Add Files as Layers…* add files to the
  target's mosaic. Each reloads the target from disk under the same name,
  keeping its trims, turns, levels, ROIs and regions, though not the
  zoom. The Targets panel says how many files and layers a mosaic has.
- Closing or replacing the open file leaves its targets alone;
  right-click ▸ *Close Target* frees one. Targets are not remembered
  between runs.

From Python, `v.open_file("/data/flat1.fits", name="flat1")` does the
same as *Open as Targets…* (see the [Python guide](../python/guide.md)).
Targets can be combined with [Image Math](image-math.md), as in
`flat1 - flat2`.

## Servers

For data on another computer: run `fvoyager-server` on the
computer where the data is, e.g. in `tmux` or with `nohup`:
`fvoyager-server --name lab --root /data` (`--root` may be given more
than once; the default is your home folder). In the viewer, File ▸
Connect to Server… takes a *Host* as `ssh` knows it (`user@host`, or a
Host from `~/.ssh/config`, jump hosts included; key or agent login is
needed), *Find Servers* lists what runs there, and *Connect* opens the
**Servers** panel (View ▸ Panels ▸ Servers). It lists the server's targets and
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
