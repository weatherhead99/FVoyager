# Overscan

Press **O** (Tools ▸ Overscan). Subtracts the
bias measured in the overscan from every layer of the image shown. The
overscan is *Detected* from each layer's header (BIASSEC, else the CCD
Regions panel's *serial overscan*, else another overscan-like `*SEC`
section; keywords the file's
[instrument profile](../profiles.md) ignores are passed over), a header section or CCD region picked by name, or an ROI
drawn over it. *One value*, *Per row/column*, or *Polynomial* (a
Chebyshev fit of the chosen *Degree* to the per-row values, leaving out
rows more than *Clip* robust σ off the fit); *Median* or *Mean*. *Skip*
ignores that many overscan columns (rows, for a per-column model) next
to the data, where CTI trails spill into the overscan; the side is taken
from DATASEC (else the image centre), so prescans and amplifiers read
out the other way skip the right edge. *Auto* models per row when the
overscan is taller than wide. The plot shows the per-row overscan level,
rejected rows and the model subtracted; the corrected image is the target
`overscan.corrected` (*Show Corrected*), placed like the original and
with BIASSUB/BIASLVL added to its headers. The profile is also a data
series for the FFT panel.
