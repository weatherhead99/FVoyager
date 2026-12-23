# FFT

Press **F** (Tools ▸ FFT). Transforms the *Whole
image*, the *Visible area* or an ROI (2-D, on the frame's pixel grid;
gaps and NaN are filled with the mean), or a cut line's profile or the
histogram (1-D) — also from *FFT of …* in the Cut Lines list, the cut-line
and histogram plots' right-click menus. Shown as *Magnitude & phase*
(default; magnitude on a log stretch) or *Real & imaginary*, with zero
frequency in the centre of the 2-D images. Untick *Phase* (*Imaginary*) to hide
the second image or plot and give the magnitude the whole panel; the
choice is remembered. *Subtract mean* (default on)
and a Hann or Hamming *Window* reduce the zero-frequency spike and edge
leakage. An area over 64 million pixels (a large mosaic's *Whole image*)
is refused: the panel then says why in place of the spectrum; pick the
*Visible area* or an ROI, or show one layer. 2-D results are also targets `fft.magnitude` / `fft.phase` (or
`fft.real` / `fft.imag`), listed in Remote Targets; *Show … in Viewer*
puts one in the main window with the usual levels, stretch and colour-map
tools. Their headers give the frequency axes (CRPIX/CDELT in cycles per
pixel). The panel's images pan and zoom like the main view and follow
its *Navigation* choice in the status bar. It follows the data, ROI or line as they change (*Auto update*).
