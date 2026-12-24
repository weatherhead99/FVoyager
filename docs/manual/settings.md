# Settings and files

File ▸ Settings… (Ctrl+,). *Live panning* (on by default)
redraws the image while you drag; turn it off if panning very large
zoomed-out images feels sluggish, and the view is moved as a snapshot and
redrawn on release instead. *Background* is what shows around the image
and through NaN / blank pixels: a chosen *Colour* (black by default) or
the *Colour map's low end* (so reversed grey gives a white canvas); it
applies to plugin panels such as FFT too. *Colour the stretched
histogram with the colour map* (on by default) fills the histogram
beside each colour bar with the colours it maps to. *Memory* is
described under [Memory](keep-view-and-memory.md#memory). *Dropped files*
says what dropping files on the window does: *Open, replacing the open
file* (the default; several files become one mosaic) or *Add to
targets* (each becomes its own target, see [Several files at
once](opening-data.md#several-files-at-once-targets)); holding Ctrl
while dropping does the other one. Settings are saved between runs.

## Where things are kept

On Linux, under `~/.local/share/FVoyager/FVoyager/` (other systems use
their usual application-data folder):

| Folder | What | Open it with |
|---|---|---|
| `colormaps/` | Your own colour maps | Gradient menu ▸ *My Colour Maps* ▸ *Open Colour Map Folder* |
| `profiles/` | Your own instrument profiles | Image ▸ Profile ▸ *Open Profile Folder* |

Settings and the memory of how files were shown are kept with the other
settings of the system (on Linux, under `~/.config/FVoyager/`).

Environment variables:

| Variable | Use |
|---|---|
| `FV_PLUGIN_PATH` | More folders to load plugins from |
| `FV_PROFILE_PATH` | More folders of instrument profiles |
| `FV_SPNAV_SOCKET` | spacenavd's socket, if not `/var/run/spnav.sock` |
| `HDF5_PLUGIN_PATH` | HDF5 filter plugins (Blosc, LZ4, bitshuffle) |
