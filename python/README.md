# fvoyager — Python client

Shows numpy arrays in a running [FVoyager](../README.md) viewer and reads
data, regions and events back, over ZeroMQ (protocol: `proto/fvoyager/v1`).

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

`src/fvoyager/_proto/fvoyager_pb2.py` is generated and committed, so
installing the client needs no protoc. After changing the `.proto`, run
`python tools/generate_proto.py`: it uses the pinned protoc from
grpcio-tools (through `uv` if that version is not installed), and the
ctest `python.proto_current` fails until you do.

Tests run against the C++ `fvoyager-test-server` (built with the viewer):
`pytest tests` (set `FVOYAGER_TEST_SERVER` if it is not under `build/`).
