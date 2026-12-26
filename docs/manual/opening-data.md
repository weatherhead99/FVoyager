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

### From the command line

```bash
fvoyager flat.fits                 # its default image
fvoyager 'flat.fits[2]'            # one entry, as ds9 and ginga take it: by index,
fvoyager 'flat.fits[AMPE]'         # by EXTNAME,
fvoyager 'run.h5[/entry/data]'     # or by HDF5 path
fvoyager a.fits b.fits             # one target each, the last shown
fvoyager --mosaic *.fits           # all of them as one mosaic
```

Files opened from the window (File ▸ Open, Open as Targets, dropped,
or given on the command line) are read in the background, as are
switching HDUs, to the mosaic (Ctrl+M), Add Files as Layers and Open
Whole Exposure: the status bar says *Loading …* and the window stays
usable meanwhile. Pressing Ctrl+PgDn several times quickly goes straight
to the last HDU asked for; of several files dropped one after another to
replace the one shown, the last one stays; and of several files given at
once, the view ends on the last one. Some things still read while the
window waits: a file opened from Python (`open_file()`), *Show in New
View* from the HDU list, and Open Whole Exposure's search for the
exposure's other files (it reads their first headers; the files
themselves then load in the background).
While something is read, a ring turns over the image (after about a third
of a second, so not for quick loads). For a mosaic filling in it stands in
the middle, fills as the images arrive and counts them ("14 of 60"). For
other files it only turns: in the middle of an empty view, or small in the
top right corner of one that still shows its previous image. You can zoom,
pan and click through it.

A large mosaic (from 32 MB of pixels) is shown placed, with its
outlines, as soon as its headers are read, and its layers are drawn one
by one as their pixels arrive; the automatic levels follow until every
layer is there, and the histograms beside the image are made from fewer
pixels meanwhile. Asking Python for its pixels meanwhile reads the rest at
once rather than giving only some of the layers. *Show in New View* on an
HDU, and `open_file()` from Python, still read the file while the window
waits.

An image too big to hold comfortably in memory (by default above 20 %
of the computer's memory, see [Settings](settings.md)) is not read
whole: it is read in parts from disk as you look at it, and the status
bar says so. Zoomed out, you first see a quick sample (every so many
pixels), replaced by properly averaged tiles in the background; zoomed
in, only the tiles on screen are read. Histograms, ROI statistics, ROI
cut-outs and cut lines work by reading only what they need (the
histogram of the whole image streams through the file), and so do
Python's `tiles()` and `pyramid_level()`. The FFT plugin reads the area
it transforms. Python's `data()` and Image Math need every pixel at once
and read the image whole, up to a second limit (50 % of memory by
default); beyond it, they are refused with a message saying how big the
image is. The Overscan plugin leaves layers read in parts out of its
correction. This works for plain and tile-compressed FITS and for
HDF5 datasets, also in mosaics; gzipped FITS, MAT-files, `.npy` and Archon frames are
always read whole.

Quote names with brackets, as the shell would otherwise read them as a
pattern. A file whose name really ends in brackets still opens as itself.
When a viewer is already running, the files open there (each file as
its own target, the last one shown) and the command returns at once, without waiting
for them to load, so double-clicking files in a file manager fills one
window. A file that does not exist is reported in the terminal; one that
cannot be read is reported in the viewer's window. `--new-window` starts another viewer
instead, and `--name NAME` picks which running viewer gets them.
`fvoyager --help` lists the options, and the
[configuration keys](settings.md#configuration-file-variables-and-options)
that `--set KEY=VALUE` and `FVOYAGER_*` variables change. The same `[entry]` suffix works in
Python's `open_file()` and `fv.open()`.

A file that is already open is not opened twice: its target shows what you
asked for instead. With `flat.fits` open, `fvoyager 'flat.fits[AMPE]'`
switches the `flat` target to AMPE rather than adding a second one; with
several entries of one file in one command, the last one named is shown. Each
entry keeps its own zoom, levels and ROIs, so they are back when you switch
back. To see two entries of one file at once, use
**Image ▸ Duplicate Target** (Ctrl+Shift+T) and pick the other entry in the
copy, or open them from Python: `open_file("/data/flat.fits[AMPE]")` adds a
target of its own, `flat[AMPE]`.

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
[Keep View](keep-view-and-memory.md#keep-view). Right-click an image entry
▸ *Show in New View* to see it beside the one shown, as its own target
in a [new view](views.md).

## Mosaics

File ▸ Open Mosaic… (Ctrl+Shift+O), or Image ▸ Show All HDUs
as Mosaic (Ctrl+M) for the file shown, places all its image HDUs on one
canvas; select several files there to place all their HDUs together,
or add files to the shown file's mosaic with File ▸ *Add Files as
Layers…*. File ▸ *Open Whole Exposure* adds the other files of the shown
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

Every opened file is a **target**, listed in the **Targets** panel
(Ctrl+T) under its file name without extensions (`flat_001`); click one
to show it. Images sent from Python and [Image Math](image-math.md)
results are targets too, so two flats and two biases, say, can sit side
by side there while you open other files.

- **File ▸ Open…** and **Open Mosaic…** have a checkbox, *Open as a new
  target, keeping what is open*. Unchecked (the default), the new file
  replaces the file shown in the current view, which is closed unless
  another view shows it, so memory stays as it was. Checked, the file
  (or, for Open Mosaic, the files as one mosaic) becomes a new target
  beside the others. The box remembers its last state. To show it, the
  dialog is Qt's own rather than the desktop's. Opening a file that is
  already open shows its target again.
- **Dropping files** replaces the file shown, unless File ▸ Settings ▸
  *Dropped files* says *Add to targets*. Hold Ctrl while dropping to do
  the other one for that drop.
- **File ▸ Open as Targets…** opens one or more files, each as its own
  target, the way the window would show it (its image or, with several
  image HDUs, its mosaic, placed by its [profile](profiles.md)); the last
  one is shown.
- A file target knows its file, or all its files for a whole exposure.
  The HDU list shows its entries, Ctrl+M switches between the mosaic and
  one HDU, and *Open Whole Exposure* and *Add Files as Layers…* add files
  to its mosaic. Each entry keeps its own zoom, levels, colour map, flips,
  trims, ROIs and regions, remembered with the file between runs, as
  described under [HDUs](#hdus). A file with no image (only tables)
  becomes a target with an empty canvas, its header and the Table plugin,
  however it is opened. From a server it shows its HDU list and headers;
  its tables' rows are not shown yet.
- **Image ▸ Duplicate Target** (Ctrl+Shift+T) adds a copy of what the
  current target shows under a new name, leaving the original as it was:
  a file target switched to one HDU gives `flat_001[AMPE]`. The copy
  keeps the file, so its HDU list and Ctrl+M still work. Use it to see
  two HDUs of one file side by side in [several views](views.md).
- **Layers panel ▸ right-click ▸ Add Layer to Targets** makes one layer
  of a mosaic its own target, with no need to switch to it first. A
  file's HDU is named `flat_001[AMPE]` and linked to its file; with
  several layers selected, each becomes a target. The layer keeps its
  place in the mosaic's coordinates, so its ROIs still fit.
- Right-click a target ▸ **Rename…** to give it a short name such as
  `flat1`, which is how Python (`v.frame("flat1")`) and Image Math know
  it. The tooltip says which file it came from, and the Targets panel
  how many files and layers a mosaic has. Right-click ▸ *Close Target*
  frees one. Targets are not reopened in the next run, but a file's
  entries remember their settings.

From Python, `v.open_file("/data/flat1.fits", name="flat1")` does the
same as *Open as Targets…* (see the [Python guide](../python/guide.md)).
Targets can be combined with [Image Math](image-math.md), as in
`flat1 - flat2`.

## Servers

For data on another computer: run `fvoyager-server` on the
computer where the data is, e.g. in `tmux` or with `nohup`. Where FVoyager
is not installed, such as a cluster node, copy the portable
`fvoyager-server` (one file, for Linux x86_64 from Ubuntu 22.04, Debian 12
and RHEL 8 on; it reads no world coordinates from FITS headers) there and
run it from wherever it is. `fvoyager-server --self-test` checks that it
works on that computer. Then, for example,
`fvoyager-server --name lab --root /data` (`--root` may be given more
than once; the default is your home folder; `--open-files N` and
`--open-files-memory MB` set how many files it keeps open, as the
viewer's [settings](settings.md) do). Each option is also a key of
`server.toml`, found where the viewer's `fvoyager.toml` is (system-wide
and your own), and an environment variable `FVOYAGER_SERVER_…`, in the
same order of precedence as the [viewer's](settings.md#configuration-file-variables-and-options):

```toml
# ~/.config/fvoyager/server.toml (or /etc/fvoyager/server.toml for everyone)
name = "lab"
roots = ["/data", "/scratch/night1"]
[files]
open = 32
memory_mb = 8192
```

`FVOYAGER_SERVER_ROOTS=/data:/scratch` (`;` on Windows) or
`fvoyager-server --set files.memory_mb=8192` do the same for one run;
`fvoyager-server --help` lists the keys, and `--print-config` shows the
values in effect and where each came from. In the viewer, File ▸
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
