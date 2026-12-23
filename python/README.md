# fvoyager — Python client

Shows numpy arrays in a running [FVoyager](../README.md) viewer and reads
data, regions and events back, over ZeroMQ (protocol: `proto/fvoyager/v1`).
The calls are described in [Using FVoyager from Python](../docs/python/guide.md)
and the [API reference](../docs/python/api.md).

```python
import fvoyager as fv
v = fv.connect()                 # newest viewer on this machine; or a name,
                                 # or ssh="user@host"
t = v.show(array, "dark")        # create or update target "dark"
t.set_display(levels=(0, 100), stretch="log", colormap="inferno")
t.regions(); t.data(); t.layers(); t.add_regions(...); t.close()
v.targets(); v.stream(frame, "cam"); v.on("*", callback)
```

Arrays are `(rows, columns)` (or `(planes, rows, columns)`), row 0 at the
bottom unless `origin="upper"`. A `{name: array}` dict or a list of
`fv.Layer(data, name, metadata=..., transform=..., crop=...)` makes a mosaic.

With a headless `fvoyager-server` on the host where the data is, pixels
can stay there: browse and open its files, pull pyramid tiles, and have
the server compute histograms, profiles, rasters and statistics.

```python
s = fv.connect(ssh="me@cluster")              # the server, through an SSH tunnel
s.list_files("/data/night1")                  # its --root directories ("" lists them)
s.list_hdus("/data/night1/ccd.fits")          # HDUs / datasets / variables
t = s.open_file("/data/night1/ccd.fits")      # a target; hdu=N for one entry
g = t.geometry().layer()                      # shape, dtype, header, pyramid levels
overview = t.pyramid_level(len(g.levels) - 1) # the coarsest level, one tile
tiles = t.tiles(0, [(0, 0), (1, 0)])          # {(tx, ty): array} at full resolution
t.histogram(bins="fd", area=(0, 99, 0, 99))   # area: pixels (x0, x1, y0, y1), a Region or an Roi
t.profile((0, 50), (999, 50), width=5)        # along a line
t.raster((0, 511, 0, 511)).data               # all visible layers on the frame grid
t.area_stats((10, 20, 10, 20))                # mean, median, std, mad, ...
```

The analyses take `plane=` for cubes and `visible=[layer names]` to count
only some layers of a mosaic.

`src/fvoyager/_proto/fvoyager_pb2.py` is generated and committed, so
installing the client needs no protoc. After changing the `.proto`, run
`python tools/generate_proto.py`: it uses the pinned protoc from
grpcio-tools (through `uv` if that version is not installed), and the
ctest `python.proto_current` fails until you do.

Tests run against the C++ `fvoyager-test-server` (built with the viewer):
`pytest tests` (set `FVOYAGER_TEST_SERVER` if it is not under `build/`).
