# Plugins

The analysis tools are plugins: libraries loaded at start-up, each adding a panel,
menu items, canvas tools and methods for Python. These ship with FVoyager.

Help ▸ Plugins… lists the plugins found, their versions and
any loading errors. Extra plugin directories go in `FV_PLUGIN_PATH`.

## Zooming the plots

Plots in the plugin panels (cut lines, histogram, FFT, overscan, plot): the
wheel zooms about the mouse, as on the image; hold Ctrl to zoom only the x
axis, Shift only the y axis. Right-drag zooms
about the point you pressed (drag right / up to zoom in on the x / y
axis, left / down to zoom out), left-drag scrolls; double-click, or
right-click without dragging ▸ *Reset Zoom*, shows everything again. A
zoomed plot keeps its range as the data update. Prefer drawing a box?
Right-click ▸ *Rubber-Band Zoom*: then left-drag a box to zoom into it (a
thin box zooms one axis), right-drag scrolls, and right-click ▸ *Zoom
Back* undoes a box. The choice applies to all these plots and is saved.

(selecting-curves)=
## Selecting curves

Beside the plot, the Cut Lines, Histogram and Plot panels list their curves.
Click one to select it; Shift+click and Ctrl+click select several, to change
their colour or delete them together (Delete). A selected curve is drawn
thicker and above the others. To make it plainer still, press *Grey Others*
(also in the plot's right-click menu): every curve that is not selected is
then grey. The choice applies to all three panels and is saved.

*Grey Others* works on the image too: while the Histogram panel can be seen,
the ROIs not selected in its list are drawn in grey, and while the Cut Lines
panel can be seen, the lines not selected are. A panel floating in a window of
its own counts; one that is closed or behind another tab does not. The ROIs
and lines keep their colours for when it is switched off.

```{toctree}
:maxdepth: 1

cut-lines
histogram
fft
overscan
ccd-regions
archon
table
plot
spacenav
```
