# Histogram

Press **H** (Tools ▸ Histogram). Count the
*Whole image*, the *Visible area* or an ROI. Bins: *Auto* by the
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
*Manual*; *Log* count axis; *Cumulative*. *Export…* saves CSV, *Copy* puts tab-separated text on the clipboard. It follows
the image, plane, levels, view and ROIs as they change.
