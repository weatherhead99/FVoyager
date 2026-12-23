# Colour maps

Drag the markers beside the gradient to move colour stops,
click the bar to add one, double-click a marker to change its colour,
right-click a marker to remove it, right-click elsewhere for presets
(grey, viridis, inferno, magma, plasma, thermal, flame, bipolar) and
*Reverse*. The **⇅** button below the bar also reverses the map, e.g.
for the astronomy convention of brighter values drawn darker (grey
reversed; `colormap="grey_r"` from Python, any map's name + `_r`).

## Your own colour maps

The same menu's *Load Colour Map…* reads ds9
(`.sao`, `.lut`), ImageJ (`.lut`, binary or text), GMT (`.cpt`, RGB),
ParaView (`.json`) files and plain tables of r g b (a) per line
(`.txt`, `.csv`: 0–1 or 0–255, as Crameri's Scientific colour maps,
colorcet and maps exported from matplotlib come), applies the map and
offers to keep it. *Save to My Colour Maps…* keeps the map shown, edits
included, under a name; *My Colour Maps* lists them, and they work by
name wherever presets do, from Python too. They are saved as ParaView
JSON files in a folder (*My Colour Maps ▸ Open Colour Map Folder*; on
Linux `~/.local/share/FVoyager/FVoyager/colormaps`). Files of any of
the formats above can also be copied there, and are named by their file
name (a ParaView file by its own `Name`); files added, edited or removed
show up straight away. *Export Colour Map…* saves the
map shown as a ParaView JSON file anywhere, which ParaView opens too.
Names of presets, and names ending in `_r`, cannot be used. Set
File ▸ Settings ▸ *Background* to the colour map's low end to have the
area around the image follow.
