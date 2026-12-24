# Keep View and memory

How the window carries settings between images while you page through them, and how
a file comes back as you left it.

## Keep View

View ▸ Keep View (Ctrl+K) carries the window's settings
along as you page HDUs, step mosaic layers or switch targets, for A/B
comparisons, instead of showing each as you last left it. View ▸ *Keep
View Parts* picks what is carried: *View (Centre and Zoom)* (only
between images of the same size), *Plane*, *Levels*, *Stretch and
Colour Map* (with its contrast and bias), *Layers Shown*, *Trims*, *Orientation* and *World
Coordinates*, or *All* / *None*. Trims, layers and flips go by region and layer name; a part
that does not fit the next image is left out, and the status bar says
what was kept. Image ▸ Swap with Previous (Ctrl+B) jumps back to the
previous HDU or target, so pressing it again blinks between the two.
Keep View and its parts are saved between runs.

## Memory

A file opened again comes back as you left it: each HDU and
its mosaic with their zoom and pan, plane, levels, stretch and colour
map (with its contrast and bias), layers shown, trims, flips and world coordinates. If the file has
changed since (another size or modification time), its trims, flips and
world coordinates still apply but the view and levels start afresh, and
the status bar says so. Files are recognised by their path, so a copy or
a moved file starts afresh too. File ▸ Settings ▸ *Memory* turns this off
(*Remember how files were shown*), shows how many files are remembered
and has *Forget All*. Up to 1000 files are kept, each for a year after it
was last shown. Targets from Python and files on a server are not
remembered.
