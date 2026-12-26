"""Pulling from a server (tiles), analyses computed there, and files on its
disk: the requests a viewer uses to browse fvoyager-server, from Python."""

from pathlib import Path

import numpy as np
import pytest

import fvoyager as fv


@pytest.fixture
def viewer(server):
    v = fv.connect(runtime_dir=server, timeout=10)
    yield v
    v.close()


@pytest.fixture
def files(server):
    """The directory the test server serves (see conftest.py)."""
    return Path(server).parent / "files"


def ramp(rows, cols, dtype=np.float32):
    """Value = 1000 * row + column, row 0 at the bottom."""
    y, x = np.mgrid[0:rows, 0:cols]
    return (1000 * y + x).astype(dtype)


# --- geometry and tiles ------------------------------------------------------------


def test_level_sizes():
    assert fv.level_sizes(600, 300) == [(600, 300), (300, 150), (150, 75)]
    assert fv.level_sizes(256, 10) == [(256, 10)]
    assert fv.level_sizes(1000, 1) == [(1000, 1), (500, 1), (250, 1)]


def test_geometry(viewer):
    a = ramp(300, 600)
    t = viewer.show(a, "big", metadata={"OBJECT": "M31"})
    g = t.geometry()
    assert g.tile_size == 256
    layer = g.layer()
    assert layer.shape == (300, 600)
    assert layer.dtype == np.dtype("<f4")
    assert layer.shown == (0, 599, 0, 299)
    assert layer.levels == [(600, 300), (300, 150), (150, 75)]
    assert layer.tile_grid(0) == (3, 2) and layer.tile_grid(1) == (2, 1)
    assert ("OBJECT", "M31", "") in layer.metadata
    assert layer.transform == (1, 0, 0, 1, 0, 0) and layer.planes == 1


def test_tiles(viewer):
    a = ramp(300, 600)
    t = viewer.show(a, "big")
    got = t.tiles(0, [(0, 0), (2, 1)])
    np.testing.assert_array_equal(got[(0, 0)], a[0:256, 0:256])
    np.testing.assert_array_equal(got[(2, 1)], a[256:300, 512:600])   # an edge tile is smaller
    np.testing.assert_array_equal(t.pyramid_level(0), a)
    # Level 1 is the mean of 2 x 2 blocks, as float32.
    expected = a.astype(np.float64).reshape(150, 2, 300, 2).mean(axis=(1, 3))
    level1 = t.pyramid_level(1)
    assert level1.dtype == np.float32 and level1.shape == (150, 300)
    np.testing.assert_allclose(level1, expected, rtol=1e-6)
    with pytest.raises(ValueError, match="level must be"):
        t.pyramid_level(3)


def test_tiles_in_batches(viewer):
    """More tiles than one request carries (64) are fetched in batches."""
    a = (np.arange(2048 * 2304) % 251).astype(np.uint8).reshape(2048, 2304)   # 9 x 8 = 72 tiles
    t = viewer.show(a, "wide")
    assert t.geometry().layer().tile_grid(0) == (9, 8)
    np.testing.assert_array_equal(t.pyramid_level(0), a)


def test_tiles_of_layers_and_planes(viewer):
    cube = np.stack([ramp(40, 50) + 100000 * k for k in range(3)])
    t = viewer.show(cube, "cube")
    assert t.geometry().layer().planes == 3
    np.testing.assert_array_equal(t.tiles(0, [(0, 0)], plane=2)[(0, 0)], cube[2])

    m = viewer.show({"a": ramp(20, 30), "b": ramp(20, 30) + 5}, "mosaic", layout="grid")
    g = m.geometry()
    assert [l.name for l in g.layers] == ["a", "b"]
    with pytest.raises(ValueError, match="2 layers"):
        g.layer()
    np.testing.assert_array_equal(m.pyramid_level(0, layer="b"), ramp(20, 30) + 5)
    with pytest.raises(fv.FVoyagerError):
        m.tiles(0, [(0, 0)], layer="nope")


# --- analyses ------------------------------------------------------------------------


def test_histogram(viewer):
    a = np.arange(100, dtype=np.float64).reshape(10, 10)
    a[0, 0] = np.nan
    t = viewer.show(a, "h")
    h = t.histogram(bins=11)
    valid = a[np.isfinite(a)]
    counts, edges = np.histogram(valid, bins=11)
    np.testing.assert_array_equal(h.counts, counts)
    np.testing.assert_allclose(h.edges, edges)
    assert h.total == 99 and (h.low, h.high) == (1.0, 99.0)
    assert h.bin_rule == "count" and h.source == "image" and h.range == "data"

    h = t.histogram(bins="integer", area=(0, 4, 1, 1))   # pixels x 0..4 of row 1: 10..14
    assert h.total == 5 and h.source == "area"
    assert int(h.counts.sum()) == 5 and h.bin_rule == "integer"

    h = t.histogram(bin_width=10, low=0, high=100, cumulative=True)
    assert h.range == "manual" and h.cumulative and h.counts[-1] == 99
    np.testing.assert_allclose(np.diff(h.edges), 10)

    assert t.histogram().total == 99   # Freedman-Diaconis by default


def test_profile(viewer):
    a = ramp(20, 30, np.float64)
    t = viewer.show(a, "p")
    p = t.profile((0, 5), (29, 5))
    np.testing.assert_allclose(p.distance, np.arange(30))
    np.testing.assert_allclose(p.x, np.arange(30))
    np.testing.assert_allclose(p.value, a[5, :])
    assert (p.count == 1).all()
    wide = t.profile((0, 5), (29, 5), width=3, reduce="median")
    np.testing.assert_allclose(wide.value, a[5, :])   # median of rows 4..6
    assert (wide.count == 3).all()
    with pytest.raises(ValueError, match="reduce"):
        t.profile((0, 0), (1, 1), reduce="max")


def test_raster(viewer):
    a = ramp(20, 30, np.float64)
    t = viewer.show(a, "r")
    r = t.raster((2, 5, 1, 3))
    assert (r.x0, r.y0, r.valid) == (2, 1, 12)
    np.testing.assert_array_equal(r.data, a[1:4, 2:6])
    whole = t.raster()
    np.testing.assert_array_equal(whole.data, a)
    with pytest.raises(fv.FVoyagerError) as err:
        t.raster(max_pixels=100)
    assert err.value.code == "bad_request"


def test_psd_and_autocorrelation(viewer):
    a = np.random.default_rng(3).normal(50.0, 2.0, (60, 80))
    a[10, 12:15] = np.nan
    t = viewer.show(a, "noise")
    p = t.psd()
    assert (p.density.shape, p.segments, p.valid, p.area) == ((60, 80), 1, 60 * 80 - 3, (60, 80))
    assert p.variance == pytest.approx(np.nanvar(a))
    np.testing.assert_allclose(p.fx, np.fft.fftshift(np.fft.fftfreq(80)), atol=1e-15)
    # The periodogram of an area without gaps, by numpy.
    cut = a[20:52, 5:38]
    q = t.psd((5, 37, 20, 51))
    assert (q.x0, q.y0) == (5, 20)
    np.testing.assert_allclose(q.density, np.fft.fftshift(np.abs(np.fft.fft2(cut - cut.mean())) ** 2) / cut.size,
                               rtol=1e-9, atol=1e-9)
    # Side by side without a window (Bartlett's method), with a median: over the segments, over its bias.
    b = t.psd((0, 47, 28, 59), method="welch", average="median", segment=16, overlap=0, window="none")
    assert (b.density.shape, b.segments, b.window, b.overlap) == ((16, 16), 6, "none", 0.0)
    parts = [a[y:y + 16, x:x + 16] for y in (28, 44) for x in (0, 16, 32)]
    power = np.median([np.abs(np.fft.fft2(s - s.mean())) ** 2 / 256 for s in parts], axis=0)
    bias = 1 - 1 / 2 + 1 / 3 - 1 / 4 + 1 / 5
    np.testing.assert_allclose(b.density, np.fft.fftshift(power) / bias, rtol=1e-5, atol=1e-5)
    w = t.psd(method="welch", segment=32, window="hann", overlap=0.5)
    assert w.segments == 4 * 2 and w.window == "hann"

    c = t.autocorrelation()
    assert c.covariance.shape == (60, 80) and c.correlation[30, 40] == 1.0
    assert c.variance == pytest.approx(np.nanvar(a))
    d = a - np.nanmean(a)
    assert c.covariance[30, 41] == pytest.approx(np.nanmean(d[:, 1:] * d[:, :-1]))
    assert (c.lag_x[41], c.lag_y[30]) == (1.0, 0.0)
    for bad in ({"method": "x"}, {"average": "x"}, {"method": "welch", "overlap": 1.0}):
        with pytest.raises(fv.FVoyagerError) as err:
            t.psd(**bad)
        assert err.value.code == "bad_request"
    with pytest.raises(ValueError, match="segment"):
        t.psd(segment=1)


def test_area_stats(viewer):
    a = ramp(20, 30, np.float64)
    t = viewer.show(a, "s")
    s = t.area_stats((2, 5, 1, 3))
    cut = a[1:4, 2:6]
    assert s.count == cut.size
    assert s.mean == pytest.approx(cut.mean()) and s.median == pytest.approx(np.median(cut))
    roi = t.add_roi(2, 5, 1, 3, name="box")
    assert t.area_stats(roi) == roi.stats()      # an Roi works as the area too
    assert t.area_stats(fv.Region.from_pixels("", 2, 5, 1, 3)) == s


def test_visible_layers(viewer):
    m = viewer.show({"a": np.ones((10, 10)), "b": 2 * np.ones((10, 10))}, "two", layout="grid")
    assert m.histogram().total == 200
    assert m.histogram(visible=["a"]).total == 100
    h = m.histogram(visible=["b"])
    assert (h.low, h.high) == (1.5, 2.5)   # only 2s: a constant range grows by 0.5 each way
    r = m.raster(visible=["b"])   # covers only the visible layers: b, where the grid put it
    assert (r.x0, r.y0) == (m.geometry().layer("b").transform[4], 0)
    np.testing.assert_array_equal(r.data, 2 * np.ones((10, 10)))
    with pytest.raises(ValueError, match="no layers named"):
        m.histogram(visible=["c"])


# --- files on the server's disk --------------------------------------------------------


def test_files(viewer, files):
    night = files / "night1"
    night.mkdir()
    image = ramp(30, 40)
    np.save(night / "img.npy", image)
    (files / "notes.txt").write_bytes(b"not an image\n")   # 13 bytes (no \r\n on Windows)
    (files / ".hidden").write_bytes(b"x")

    roots = viewer.list_files()
    assert roots.path == "" and [Path(r) for r in roots.roots] == [files.resolve()]
    assert [e.directory for e in roots] == [True]

    listing = viewer.list_files(files)
    assert Path(listing.path) == files.resolve() and listing.parent == ""   # a root
    assert [(e.name, e.directory) for e in listing] == [("night1", True), ("notes.txt", False)]
    assert listing.entries[1].size == 13 and listing.entries[1].modified > 1_700_000_000
    sub = viewer.list_files(night)
    assert Path(sub.parent) == files.resolve() and [e.name for e in sub] == ["img.npy"]

    hdus = viewer.list_hdus(night / "img.npy")
    assert [h.kind for h in hdus] == ["image"] and hdus.hdus[0].axes == [40, 30]

    t = viewer.open_file(night / "img.npy")
    assert t.name == "img.npy"
    info = t.info()
    assert Path(info.source.removeprefix("file:")) == (night / "img.npy").resolve()
    np.testing.assert_array_equal(t.pyramid_level(0), image)
    assert t.histogram().total == image.size

    named = viewer.open_file(night / "img.npy", name="mine", hdu=0)
    assert named.name == "mine" and named.info().hdu == 0

    with pytest.raises(fv.FVoyagerError) as err:
        viewer.list_files(files.parent)      # outside the root
    assert err.value.code == "bad_request"
    with pytest.raises(fv.FVoyagerError):
        viewer.open_file(files / "notes.txt")


def _fits(path, extensions):
    """A minimal FITS file: an empty primary HDU, then 16-bit image
    extensions named as given ({name: 2-D array})."""
    def card(key, value=None):
        if value is None:
            return f"{key:<80}"
        if isinstance(value, bool):
            text = ("T" if value else "F").rjust(20)
        elif isinstance(value, str):
            text = f"'{value:<8}'"
        else:
            text = str(value).rjust(20)
        return f"{key:<8}= {text}".ljust(80)

    def block(cards):
        data = "".join(cards + [card("END")])
        return (data + " " * (-len(data) % 2880)).encode("ascii")

    out = block([card("SIMPLE", True), card("BITPIX", 16), card("NAXIS", 0), card("EXTEND", True),
                 card("INSTRUME", "TESTCAM")])
    for name, a in extensions.items():
        rows, cols = a.shape
        out += block([card("XTENSION", "IMAGE"), card("BITPIX", 16), card("NAXIS", 2), card("NAXIS1", cols),
                      card("NAXIS2", rows), card("PCOUNT", 0), card("GCOUNT", 1), card("EXTNAME", name)])
        raw = a.astype(">i2").tobytes()
        out += raw + b"\0" * (-len(raw) % 2880)
    path.write_bytes(out)


def test_entries_by_name(viewer, files):
    path = files / "mef.fits"
    _fits(path, {"AMPA": np.full((4, 5), 1, np.int16), "AMPB": np.full((4, 5), 2, np.int16)})
    hdus = viewer.list_hdus(path)
    assert [h.ext_name for h in hdus] == ["", "AMPA", "AMPB"]
    assert all(h.parent is None for h in hdus) and hdus.children() == hdus.hdus
    assert hdus["AMPB"].index == 2 and hdus["ampb"].index == 2 and hdus[1].ext_name == "AMPA"
    assert "AMPB" in hdus and "AMPX" not in hdus
    assert "AMPB" in str(hdus)
    t = viewer.open_file(path, name="b", hdu="AMPB")
    assert t.info().hdu == 2 and int(t.data()[0, 0]) == 2
    header = {k: v for k, v, _ in viewer.read_header(path, "AMPA")}
    assert header["EXTNAME"] == "AMPA" and header["NAXIS1"] == "5"
    primary = {k: v for k, v, _ in viewer.read_header(path)}
    assert primary["INSTRUME"] == "TESTCAM"
    with pytest.raises(fv.FVoyagerError, match="no entry named AMPX"):
        viewer.open_file(path, hdu="AMPX")
    with pytest.raises(fv.FVoyagerError):
        viewer.read_header(path, 7)


def test_table_only_file(viewer, files):
    """A catalogue: a target with no layers, on its first table."""
    def block(cards):
        return ("".join(c.ljust(80) for c in cards + ["END"])).encode().ljust(2880)

    def card(key, value):
        return f"{key:<8}= " + (f"'{value:<8}'" if isinstance(value, str) else f"{value:>20}")

    path = files / "cat.fits"
    path.write_bytes(
        block([f"{'SIMPLE':<8}= {'T':>20}", card("BITPIX", 8), card("NAXIS", 0)])
        + block([card("XTENSION", "BINTABLE"), card("BITPIX", 8), card("NAXIS", 2), card("NAXIS1", 4),
                 card("NAXIS2", 3), card("PCOUNT", 0), card("GCOUNT", 1), card("TFIELDS", 1),
                 card("TFORM1", "1J"), card("TTYPE1", "N"), card("EXTNAME", "CAT")])
        + np.arange(3, dtype=">i4").tobytes().ljust(2880, b"\0"))
    t = viewer.open_file(path)
    assert t.info().hdu == 1 and list(t.info().layers) == []
    assert viewer.open_file(path, hdu="CAT").info().hdu == 1
    header = {k: v for k, v, _ in viewer.read_header(path, 1)}
    assert header["EXTNAME"] == "CAT"
