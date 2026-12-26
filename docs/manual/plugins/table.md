# Table

Tables open in the **Table** panel: FITS ASCII and binary table HDUs and
HDF5 compound datasets. Pick a table in the **HDUs** panel to show it.
The panel pages through large tables, filters columns, copies cells,
exports CSV, plots columns in the [Plot panel](plot.md) (*Plot…*) and sends a
column to the [FFT panel](fft.md). From Python,
`viewer.table(["RA", "DEC"], stop=1000)` returns columns of the table shown.
