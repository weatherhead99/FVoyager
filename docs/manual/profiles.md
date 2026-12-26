# Instrument profiles

A profile describes one instrument's files:
where each detector and output sits in the focal plane, so a mosaic is
placed and given focal-plane coordinates in mm. The one that best
matches the file's headers and name places its mosaic, and the status
bar names it ("placed by profile …"); if it does not fit the file, the
DETSEC or grid layout is used and the status bar says so. Image ▸
Profile lists the profiles that match the file shown and *Other
Profiles*, plus *Automatic* and *None*; a choice is remembered with the
file and lays the mosaic out again. A profile shows each output's
image area where it sits on the focal plane; untick Image ▸ Profile ▸
*Trim to Image Area* to see the outputs whole, prescans and overscans
too, still turned as on the focal plane but spread apart so none
overlaps. Spread out, the mosaic is no longer to scale, so it has no mm
coordinates. The choice is remembered with the file. The image area,
prescans and overscans of each output are listed in the Regions panel,
where the Overscan panel can use them. Profiles are TOML files: shipped
ones (DEIMOS DTU science CCDs, `deimos-dtu`) and your own in
`~/.local/share/FVoyager/FVoyager/profiles` on Linux (Image ▸ Profile ▸
*Open Profile Folder*), plus folders in `$FV_PROFILE_PATH`. Yours
replace shipped ones with the same `id`, and are read again when you
save them, laying the shown mosaic out again. Profiles that could not
be read are listed under Image ▸ Profile ▸ *Profile Problems*. The
format is described under [Writing a profile](#writing-a-profile), below.

A profile can also give **defaults**: trims, layer turns and hidden
layers, used the first time each HDU or mosaic of a file is shown.
Whatever you change is remembered with the file and wins from then on.

## Saving the current settings as a profile

Image ▸ Profile ▸ *Save Current Settings as Profile…* writes a profile to
your profile folder from what is shown, and chooses it for the open
file. You give it a name (the id, its file name, follows) and say which
files it is for: the same files as the profile in use, a header keyword
that names the instrument (`INSTRUME`, `INSTR` or `DETECTOR`, if the
file has one), a file-name glob made from the shown file's name, or none
(chosen by hand only). Then tick what it keeps:

- the layout, detector types and grouping of the profile in use, copied
  whole;
- the trims, layer turns and flips, and hidden layers shown, as
  `[defaults]`;
- world coordinates set by hand on a mosaic (Image ▸ World Coordinates…),
  as `[world]`'s `scale` and `offset`.

A preview shows the TOML it will write. Without a profile's layout to
copy, the file ends with a comment listing each image HDU's EXTNAME and
size, as a start on a `[layout]` of your own. Saving over an existing
file asks first.

## Writing a profile

A profile is a TOML file, one per instrument or mode, in your profile
folder (Image ▸ Profile ▸ *Open Profile Folder*). The shipped
`profiles/deimos-dtu.toml` is a complete example. Every section but the
first lines is optional.

Wherever a profile matches text, it uses **globs**: `*` matches any run
of characters, `?` one character, and case is ignored. There are no
regular expressions.

```toml
version = 1                      # required
id = "deimos-dtu"                # default: the file's name; yours replace shipped ones with the same id
name = "DEIMOS DTU (science CCD)"
description = "One science CCD per file"
```

### `[match]`: which files it is for

Every condition given must hold;
the best-scoring profile is chosen automatically (Image ▸ Profile can
override it). Without `[match]` a profile is only chosen by hand.

```toml
[match]
header = { INSTR = "DEIMOS_DTU", FPTYPE = "SCI" }   # glob, number or true/false; any header may hold it
file = "DTU_DT-*.fits"           # glob on the file name
hdus = [2, 16]                   # number of image HDUs, or [lowest, highest]
size = [1094, 4124]              # every image HDU's width and height
```

### `[detector_types.<name>]`: a detector design

Written once and used
by each detector of that design. Types can also live in their own files,
`detectors/<name>.toml` in a profile folder, and be shared by profiles.

```toml
[detector_types.deimos-sci]
size = [2048, 4104]              # imaging pixels (no prescan or overscan)
pitch_um = 15

[detector_types.deimos-sci.outputs]   # one HDU per output; leave out for one HDU per detector
F = { corner = "bottom-left",  columns = [0, 1023],    serial_prescan = 50 }
E = { corner = "bottom-right", columns = [1024, 2047], serial_prescan = 50 }
```

An output's `corner` is where its amplifier is, in the detector's own
frame; `columns` and `rows` (default: all) are the imaging pixels it
reads; `serial_prescan` and `parallel_prescan` (default 0) come before
them in its HDU. Whatever is left of the HDU is overscan.

`fast_axis` is the axis of the HDU along which successive pixels were
read: `"x"` (the default) or `"y"`. On a CCD that is the direction of the
serial register; on a CMOS detector, along the selected row. The serial
prescan is counted along it and the parallel prescan along the other. Give
it for the detector type, for all its outputs, or for one output.

### `[layout]`: which HDU is which, and where each detector goes


```toml
[layout]
detector = "{DTU_POS}"           # names the detector, from a header keyword
output = "{EXTNAME:AMP*}"        # names the output: the part of EXTNAME that * matches
exclude = ["ARCHON_RAW"]         # EXTNAME globs of HDUs that are not detector outputs
columns_reversed = "TAPLR"       # the HDU stores its lines backwards (prescan last)
rows_reversed = { keyword = "TOP_UP", is = false }   # ... or its rows backwards
pitch_um = 15                    # one frame pixel (default: the types' pitch)

[layout.detectors]               # lower-left corner in mm, and quarter turns anticlockwise
1 = { type = "deimos-sci", x_mm = -63.82, y_mm = 0.24, turns = 2 }
5 = { type = "deimos-sci", x_mm = 33.11, y_mm = -61.8, turns = 0 }
```

- **Templates** (`detector`, `output`, `key`) are text with
  placeholders: `{KEYWORD}` is a header keyword's value (the HDU's own
  header first, then the file's primary header), and `{KEYWORD:GLOB}` is
  the part of it the glob's `*` matches. `key = "{EXTNAME:CCD*_AMP*}"`
  names both the detector and the output at once, from two parts. A
  detector is found by its name in `[layout.detectors]`, or by number
  (`05` is `5`).
- **`columns_reversed` / `rows_reversed`** say an HDU is stored against
  readout order: `true`, `false`, a header keyword holding T or F, or
  `{ keyword, is, default }` (reversed when the keyword equals `is`;
  `default` when it is missing). They can also be given per output.
- If any HDU (not excluded) can't be named, or doesn't hold its output's
  pixels, the profile doesn't apply and the DETSEC or grid layout is
  used instead; the status bar says so.

### `[world]`: coordinates

A profile that places detectors gives
focal-plane coordinates in mm.

```toml
[world]
names = ["x", "y"]               # axis names
unit = "mm"                      # or "um"
use_header = false               # ignore the header's WCS
```

Or, with or without a layout, a map of your own for mosaics: world =
`scale` × frame pixel + `offset`, per axis, in any `unit`. It is what
*Save Current Settings as Profile* writes for coordinates set by hand.

```toml
[world]
scale = [0.015, 0.015]           # world units per pixel, x and y
offset = [-61.6, 0]
unit = "mm"
```

### `[sections]`: header sections to ignore

Some files have wrong values in the header keywords that describe parts
of the image, such as BIASSEC (the overscan) or DETSEC (the place on the
detector). List them and the viewer leaves them alone in matching files:

```toml
[sections]
ignore = ["DETSEC", "BIASSEC"]
```

They are not listed in the Regions panel or used for trimming, an ignored
DETSEC does not place a mosaic, and the Overscan panel does not detect
its overscan from them. The Header panel still shows the keywords, and
you can still pick one yourself in the Overscan panel.

### `[labels]`: short names for the layers

Layer names are the EXTNAME, after the part of the file name that tells
the files apart when several are shown ("5 AMPE"), which crowds the
canvas when 16 of them are drawn at once. `[labels]` gives each layer a short label from its headers, drawn in the
middle of its outline when the Regions panel's **Layers** row is ticked
(see [Layer outlines](regions-and-rois.md#layer-outlines)). It is a
template, as in `[layout]`: the layer's own header first, then its file's
primary header. A layer whose headers lack a keyword keeps its name.

```toml
[labels]
layer = "{DTU_POS}{EXTNAME:AMP*}"   # DTU_POS = 5, EXTNAME = AMPE: "5E"
```

The labels are used whether or not the profile's `[layout]` placed the
mosaic, so a profile with only `[match]` and `[labels]` is enough.

### `[defaults]`: how files start out

Trims, turns and hidden layers used the first time each HDU or mosaic of
a matching file is shown; what you change afterwards is remembered with
the file instead. Layers are named as in the Layers panel (`5 AMPE`, or
the EXTNAME for one file), with globs; where several patterns match a
layer, the longest wins.

```toml
[defaults]
trims = [{ only = "DATASEC" }, { without = "BIASSEC" }]   # in order, as Show Only / Trim Off
turns = { "*AMPE" = "flip_h", "5 AMPE" = ["left", "flip_v"] }   # flip_h, flip_v, left, right
hidden = ["ARCHON_RAW"]
```

### `[group]`: which files belong together

(File ▸ *Open Whole
Exposure*). The shown file's folder is searched for the other files of its
exposure: files whose names match `files` (a glob; default: any FITS
file) and whose primary headers agree with the shown file's on every
keyword in `same`. Only the matching files' primary headers are read.

```toml
[group]
files = "DTU_DT-SCI_*.fits"
same = ["SEQNUM"]
```
