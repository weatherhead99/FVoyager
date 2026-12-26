# FFT

Press **F** (Tools ▸ FFT). Transforms the *Whole
image*, the *Visible area* or an ROI (2-D, on the frame's pixel grid;
gaps and NaN are filled with the mean), or a cut line's profile or the
histogram (1-D) — also from *FFT of …* in the Cut Lines list, the cut-line
and histogram plots' right-click menus. Shown as *Magnitude & phase*
(default; magnitude on a log stretch) or *Real & imaginary*, or as the
[power spectral density or autocorrelation](#power-spectral-density-and-autocorrelation), with zero
frequency in the centre of the 2-D images. Untick *Phase* (*Imaginary*) to hide
the second image or plot and give the magnitude the whole panel; the
choice is remembered. *Subtract mean* (default on)
and a Hann or Hamming *Window* reduce the zero-frequency spike and edge
leakage. An area over 64 million pixels (a large mosaic's *Whole image*)
is refused: the panel then says why in place of the spectrum; pick the
*Visible area* or an ROI, or show one layer. 2-D results are also targets `fft.magnitude` / `fft.phase` (or
`fft.real` / `fft.imag`), listed in Targets; *Show … in Viewer*
puts one in the main window with the usual levels, stretch and colour-map
tools. Their headers give the frequency axes (CRPIX/CDELT in cycles per
pixel). The panel's images pan and zoom like the main view and follow
its *Right drag* choice in the status bar. It follows the data, ROI or line as they change (*Auto update*).

1-D data has to be equally spaced, as cut lines, table columns and
histograms with bins of one width are. The panel says so if it is not,
in place of a spectrum that would be wrong.

## Power spectral density and autocorrelation

*Power spectral density* shows the noise power at each frequency, in the
data's units² per (cycle/pixel)² for an image, or per cycle per unit of the
x axis for a cut line, histogram or table column. It is two-sided and scaled
so that its integral over all frequencies is the variance, so regions of
different sizes can be compared. Pixels without data do not lower it.

*Autocorrelation* shows how alike pixels a given *lag* apart are, for
example the correlation between neighbouring pixels of a flat field. It is the
Fourier transform of the power spectral density, made so that opposite edges
of the area do not meet: each value is the mean over the pairs of pixels that
far apart, up to half the area's size. It is 1 at lag 0; untick *Divide by lag 0* for the
autocovariance in the data's units², whose value at lag 0 is the variance.
The image's levels leave lag 0 out, which would hide the rest.

One spectrum of the whole area is as noisy as it is detailed: a longer
one has more frequencies, not less noise. Averaging the spectra of shorter
segments trades the detail for less noise, in one dimension and in two:

| Method | Segments |
|---|---|
| *One periodogram* | None: one spectrum of everything |
| *Welch's method* | Overlapping (*Overlap*, 50 % at first), each with the *Window*; choosing it turns on a Hann window if there was none |

For Bartlett's method, which has segments side by side and no window, choose
Welch's method, then *No window* and an *Overlap* of 0 %.

*Segment length* is the number of samples along each axis: longer segments resolve
finer frequencies, shorter ones average more. What is left at the far edges
after the last whole segment is not used. *Subtract mean* removes each
segment's own mean, so slow gradients count less with shorter segments.
Averages have no limit on the size of the area; one autocorrelation takes up to
about 28 million pixels.

*Mean of segments* is the usual average. *Median of segments* is hardly moved
by a few segments with something bright in them, such as a cosmic ray or a
star. The power of noise scatters with a long tail to high values, so its
median is below its mean (0.69 of it with many segments); the median is
divided by the ratio expected for the number of segments, as SciPy's
`welch` does (Allen et al. 2012, *Phys. Rev. D* 85, 122006, Appendix B,
[arXiv:gr-qc/0509116](https://arxiv.org/abs/gr-qc/0509116)). This is right for noise. A steady
pattern, which has the same power in every segment, comes out up to 1.44
times too high. Segments with data in less than half their pixels are left out
of the median, which keeps every segment's spectrum in memory and refuses more than
1 GiB of them.

For a target on a server these are computed there, and only the result is sent.
The targets are `fft.psd` and `fft.autocorrelation`.
