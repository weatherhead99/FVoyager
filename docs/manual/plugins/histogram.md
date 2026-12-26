# Histogram

Press **H** (Tools ▸ Histogram). The list beside the plot has the
*Whole image*, the *Visible area* and every ROI. Tick those to plot, over one
another; at first it is the whole image. Bins: *Auto* by the
Freedman–Diaconis (default), Scott, Doane, Entropy, Sturges, Rice or √N
rule (hover over each for when it suits; *Entropy* follows Watts & Crow,
[arXiv:2210.02848](https://arxiv.org/abs/2210.02848), with bin width
e^h/n^(1/M) from the data's differential entropy h, in whole steps for
integer data; *M* is set beside it, default 2: below 2 Poisson noise
shows, above 3 the shape is lost), *One per integer* (a bin centred on
each integer, to inspect individual pixel values), a *Fixed count* or a
*Fixed width*. Integer and width bins are merged into whole multiples
if they would need more than 100,000 bins (the status line says so).
Range: *Data range*, the *Display levels* (marked by dashed lines) or
*Manual*; *Log* count axis; *Cumulative*; *Density* (see [below](#density)). *Export…* saves the histograms
plotted as CSV, *Copy* puts them on the clipboard as tab-separated text. They
follow the image, plane, levels, view and ROIs as they change.

## The list of histograms

- **Select** one to have it described below the plot and fitted; Python and
  the FFT's *Selected histogram* use it too. One that is selected but not
  ticked is described, but not plotted. For several at once and *Grey Others*,
  see [Selecting curves](index.md#selecting-curves).
- **Colour:** an ROI's histogram has the colour the ROI is drawn in.
  Double-click a name, or right-click ▸ *Colour…*, to change both. The whole
  image and the visible area have colours of their own.
- **Delete** takes the selected ROIs' histograms off the list. The ROIs
  themselves stay; right-click ▸ *List Deleted ROIs* brings their histograms
  back. The whole image and the visible area are always listed.
- **Bins** are chosen by the same rule for each histogram, but from its own
  pixels, so the automatic rules give a small ROI wider bins, and more counts
  in each, than the whole image has. To compare histograms, tick *Density*.

## Histograms of other targets

The histograms follow the view at first: they are of the image it shows. To
keep one on an image, or to compare several, select it and tick the targets in
*On: …* above the plot. Each ticked target gets a histogram of its own in the
list, whatever the view shows; the *Measured On* column names its target.
Ticking the first one takes the histogram that follows the view off the plot;
tick that again to have both.

- **An ROI** keeps its pixel coordinates in every target. It still belongs to
  the target it was drawn on, and is outlined only there. Moving it changes
  all its histograms.
- **New pixels** in a target change its histogram, even if no view shows it.
- **A closed target** leaves its last histogram, marked *(closed)*.
- **Delete**, or unticking the target, takes one off the list.

## Density

Tick *Density* to compare areas of different sizes. Each histogram is divided
by its number of pixels and by its bin width, so areas with the same
distribution of values have the same height, whatever their size and bins. The
pixels outside the range are counted too, so changing the range does not
change the height. With *Cumulative*, the curve is the fraction of pixels up
to each value, ending at 1 if none lie above the range.

A fit is still made to the counts, and its curve is drawn to match. *Copy* and
*Export…* add the densities beside the counts. The Plot and FFT panels get what
is plotted: densities while this is ticked.

## Fitting

*Fit…* opens the Fit dialog, which fits a model to the selected histogram: for
example a Gaussian to a bias frame, whose σ is the read noise in ADU (or
σ/√2 of a bias difference).

- **Model:** Gaussian, Gaussian on a constant or a sloped background, two
  Gaussians, Poisson (for whole-number data), Poisson ⊗ Gaussian (photon
  counting: offset, gain per photon, read noise and mean photons),
  gamma, log-normal and Lorentzian. A peak's *area* is the number of
  pixels under it.
- **Statistic:** *Poisson likelihood* (the default, right for any counts,
  including the few in a peak's tails) or *Least squares (χ²)*.
  *Integrate bins* integrates the model over each bin, which matters when
  bins are wide compared with the peak.
- **Range:** type it, or click *Pick Range* and then click either side of
  the peak, on the dialog's plot or the panel's (Escape or a right click
  cancels). Drag the range's edges to adjust it. *Levels* uses the
  display levels; *All* (or empty fields) fits every bin.
- **Parameters:** for each one, a *Start* value (empty: guessed from the
  data), *Fixed* to hold it there, and *Lower* and *Upper* bounds (empty:
  the model's own, such as σ > 0). *Guess* fills the start values from the
  data, *Use Results* copies the last fit's results into them to refine
  it, *Reset* clears them.
- **Fit** fits; *Auto refit* fits again whenever the histogram or the
  settings change, for example as an ROI is moved or another HDU shown.
  The dialog's plot shows the bins around the range, the start (dashed)
  and the fit, with the residuals (n − m)/√m below. The residuals follow
  the plot's zoom sideways; on their own, right-drag up and down (or the
  wheel) zooms them vertically, left-drag scrolls, and a double-click goes
  back to the automatic scale, symmetric about 0. Drag the divider to
  give them more room.
- **Results:** each parameter's value and 1σ error, the statistic per
  degree of freedom (D/ndf for the Poisson likelihood, χ²/ndf, both near 1
  for a good fit), the iterations and derived values such as the FWHM.
  *Copy* puts them on the clipboard as tab-separated text; *Export…*
  saves a CSV that adds each bin's count, model and residual.

The fit is drawn in red on the panel's plot, with its range shaded, and
summarised below it, until *Clear Fit*. From Python,
`viewer.histogram(fit="gauss", fit_range=(lo, hi), params=...)` fits and
returns the result, and `viewer.fit_models()` lists the models (see the
Python guide). The model, statistic and options
are kept as preferences; the range and parameters are also remembered with
each file.
