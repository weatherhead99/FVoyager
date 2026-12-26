"""End-to-end tests of the Python client against the C++ test server."""

import dataclasses
import threading
import time

import numpy as np
import pytest

import fvoyager as fv
from fvoyager.connection import ConnectionInfo, choose_viewer, parse_viewers


@pytest.fixture
def viewer(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    yield v
    v.close()


def test_discovery(server):
    viewers = fv.list_viewers(server)
    assert [v.name for v in viewers] == ["fvoyager"]
    assert viewers[0].key and viewers[0].command_port > 0
    with pytest.raises(ConnectionError, match="no viewer named"):
        fv.connect("nope", runtime_dir=server)
    with fv.connect("fvoyager", runtime_dir=server) as v:
        hello = v.hello()
    assert hello["viewer_name"] == "fvoyager"
    assert hello["protocol_version"] == 1


def test_no_viewer(tmp_path):
    with pytest.raises(ConnectionError, match="no FVoyager viewer"):
        fv.connect(runtime_dir=tmp_path)


def test_choose_newest():
    a = ConnectionInfo("a", "127.0.0.1", 1, 2, 3, "k", started=1.0)
    b = ConnectionInfo("b", "127.0.0.1", 1, 2, 3, "k", started=2.0)
    assert choose_viewer([b, a], None).name == "b"
    assert parse_viewers({"x": "not json"}, check_pid=False) == []


def test_choose_viewer_before_server():
    viewer = ConnectionInfo("v", "127.0.0.1", 1, 2, 3, "k", started=1.0)
    server = ConnectionInfo("s", "127.0.0.1", 1, 2, 3, "k", started=2.0, window=False)
    assert choose_viewer([server, viewer], None).name == "v"
    assert choose_viewer([server, viewer], "s").name == "s"
    assert choose_viewer([server], None).name == "s"


def test_wrong_key(server, viewer):
    bad = dataclasses.replace(viewer.info, key="wrong")
    with fv.Viewer(bad, timeout=5) as intruder:
        with pytest.raises(fv.FVoyagerError) as err:
            intruder.targets()
    assert err.value.code == "unauthorized"


@pytest.mark.parametrize("dtype", ["<u2", ">u2", "<f4", ">f8", "<i4", "|u1", "<c8"])
def test_round_trip_dtypes(viewer, dtype):
    a = (np.arange(12 * 7).reshape(12, 7) % 251).astype(dtype)
    t = viewer.show(a, "img")
    back = t.data()
    assert back.shape == (12, 7)
    assert back.dtype == np.dtype(dtype).newbyteorder("=")
    np.testing.assert_array_equal(back, a)
    back += 1   # writable


def test_bool_and_noncontiguous(viewer):
    a = np.zeros((6, 10), dtype=bool)
    a[2, 3] = True
    np.testing.assert_array_equal(viewer.show(a, "mask").data(), a)
    big = np.arange(200, dtype=np.float32).reshape(10, 20)
    view = big[::2, 1::3]
    np.testing.assert_array_equal(viewer.show(view, "view").data(), view)


def test_origin(viewer):
    a = np.arange(20, dtype=np.int16).reshape(4, 5)
    t = viewer.show(a, "up", origin="upper")
    np.testing.assert_array_equal(t.data(), a[::-1])            # lower-origin view
    np.testing.assert_array_equal(t.data(origin="upper"), a)


def test_mosaic_and_targets(viewer):
    a = np.ones((4, 6), np.float32)
    viewer.show({"A": a, "B": 2 * a, "C": 3 * a}, "mosaic")
    infos = {t.name: t for t in viewer.targets()}
    assert infos["mosaic"].layers == ["A", "B", "C"]
    assert infos["mosaic"].layout == "grid"
    assert infos["mosaic"].displayed
    data = viewer.frame("mosaic").data()
    assert sorted(data) == ["A", "B", "C"]
    assert data["C"][0, 0] == 3
    assert viewer.frame("mosaic").data(layer="B")[0, 0] == 2
    assert viewer.frame().info().name == "mosaic"   # displayed target


def test_explicit_layers(viewer):
    a = np.zeros((4, 4), np.uint8)
    layers = [
        fv.Layer(a, "left"),
        fv.Layer(a + 1, "right", transform=fv.translation(10, 0), crop=(0, 1, 0, 3)),
    ]
    t = viewer.show(layers, "placed")
    assert t.info().layout == "explicit"
    back = {l.name: l for l in t.layers()}
    assert back["right"].transform == (1, 0, 0, 1, 10, 0)
    assert back["right"].crop == (0, 1, 0, 3)
    assert back["left"].transform == (1, 0, 0, 1, 0, 0)


def test_layer_labels(viewer):
    a = np.zeros((4, 4), np.uint8)
    t = viewer.show({"DTU_DT-SCI_5 AMPE": a, "DTU_DT-SCI_5 AMPF": a + 1}, "labelled",
                    labels={"DTU_DT-SCI_5 AMPE": "5E"})
    back = {l.name: l.label for l in t.layers()}
    assert back == {"DTU_DT-SCI_5 AMPE": "5E", "DTU_DT-SCI_5 AMPF": ""}
    assert {l.name: l.label for l in t.geometry().layers}["DTU_DT-SCI_5 AMPE"] == "5E"
    # A Layer's own label works too; labels must name layers given.
    t = viewer.show([fv.Layer(a, "x", label="X"), fv.Layer(a, "y", transform=fv.translation(5, 0))], "own")
    assert [l.label for l in t.layers()] == ["X", ""]
    with pytest.raises(ValueError, match="not given"):
        viewer.show({"x": a, "y": a}, "bad", labels={"z": "Z"})


def test_detsec_from_metadata(viewer):
    a = np.zeros((6, 10), np.uint16)
    layers = [
        fv.Layer(a, "amp0", metadata=[("DETSEC", "[1:8,1:6]"), ("DATASEC", "[2:9,1:6]")]),
        fv.Layer(a, "amp1", metadata={"DETSEC": "[16:9,1:6]", "DATASEC": "[2:9,1:6]"}),
    ]
    t = viewer.show(layers, "ccd")
    assert t.info().layout == "DETSEC"
    names = {r.name for r in t.regions()}
    assert {"DATASEC", "DETSEC"} <= names
    md = {l.name: {k: v for k, v, _ in l.metadata} for l in t.layers()}
    assert md["amp1"]["DETSEC"] == "[16:9,1:6]"


def test_update_in_place(viewer):
    t = viewer.show(np.zeros((5, 5)), "dark")
    t.set_levels(0, 10)
    t.show(np.ones((5, 5)))
    assert t.data()[0, 0] == 1
    assert len([x for x in viewer.targets() if x.name == "dark"]) == 1


def test_colormaps(viewer):
    names = viewer.colormaps()
    assert names[:3] == ["grey", "viridis", "inferno"] and "bipolar" in names
    assert viewer.colormaps(own=True) == []   # the test server has no colour map folder
    t = viewer.show(np.zeros((5, 5)), "cm")
    for name in names:
        t.set_display(colormap=name)
        t.set_display(colormap=name + "_r")


def test_display_errors(viewer):
    t = viewer.show(np.zeros((5, 5)), "d")
    t.set_display(levels=(1, 2), stretch="asinh", colormap="viridis")
    t.set_display(auto_levels="minmax")
    t.set_display(colormap="grey_r")  # reversed preset
    t.set_display(auto_levels="zscale")
    t.set_display(auto_levels="zscale", contrast=0.5)
    t.set_display(auto_levels="sigma", sigma=2)
    t.set_display(auto_levels="percentile", percent=(1, 99))
    t.add_roi(1, 3, 1, 3, name="box")
    t.set_display(auto_levels="zscale", levels_roi="box")
    for kwargs in (
        {"stretch": "cubic"},
        {"colormap": "rainbow"},
        {"colormap": "rainbow_r"},
        {"levels": (5, 1)},
        {"auto_levels": "zz"},
        {"sigma": 2},  # a parameter without a method
        {"auto_levels": "zscale", "sigma": 2},  # another method's parameter
        {"auto_levels": "percentile", "percent": (60, 40)},
        {"auto_levels": "sigma", "sigma": 0},
        {"levels_roi": "box"},  # without auto_levels
        {"auto_levels": "minmax", "levels_roi": "nope"},  # no such ROI
    ):
        with pytest.raises(fv.FVoyagerError) as err:
            t.set_display(**kwargs)
        assert err.value.code == "bad_request"


def test_contrast_bias(viewer):
    t = viewer.show(np.zeros((5, 5)), "cb")
    t.set_display(color_contrast=2.5, color_bias=0.3)
    t.set_display(color_bias=0.7)  # contrast alone stays
    t.set_contrast_bias(1.8, 0.4)
    t.set_contrast_bias()  # reset
    for kwargs in (
        {"color_contrast": 0},
        {"color_contrast": -1},
        {"color_contrast": float("inf")},
        {"color_bias": float("nan")},
    ):
        with pytest.raises(fv.FVoyagerError) as err:
            t.set_display(**kwargs)
        assert err.value.code == "bad_request"


def test_regions(viewer):
    t = viewer.show(np.zeros((20, 20)), "r")
    t.add_regions(fv.Region.from_pixels("star", 3, 5, 7, 9, color=(255, 0, 0, 255)))
    t.add_regions([fv.Region("box", 0.5, 2.5, 0.5, 2.5, dashed=True)])
    regions = {r.name: r for r in t.regions()}
    assert regions["star"].bounds == (2.5, 5.5, 6.5, 9.5)
    assert regions["star"].pixels == (3, 5, 7, 9)
    assert regions["star"].color == (255, 0, 0, 255)
    assert regions["star"].source == "remote"
    assert regions["box"].dashed
    t.add_regions([], replace=True)
    assert t.regions() == []


def test_region_shapes(viewer):
    t = viewer.show(np.zeros((40, 40)), "shapes")
    t.add_regions([
        fv.Region.box("tilted", 10, 10, 8, 4, angle=30),
        fv.Region.circle("ring", 20, 20, 5),
        fv.Region.ellipse("oval", 20, 10, 6, 2, angle=90),
        fv.Region.polygon("tri", [(1, 1), (9, 1), (5, 7)]),
        fv.Region.point("star", 30, 30, marker="diamond"),
        fv.Region.line("cut", 0, 0, 10, 0, arrow_end=True),
        fv.Region.text("ghost", 25, 5, angle=45, size=14),
        fv.Region.vector("hot column", 30, 10, 5, 90),
    ])
    r = {region.name: region for region in t.regions()}
    assert r["tilted"].shape == "rectangle" and r["tilted"].angle == 30
    assert r["ring"].shape == "circle" and r["ring"].bounds == (15, 25, 15, 25)
    oval = r["oval"]   # turned upright: 2 wide, 6 tall
    assert oval.shape == "ellipse"
    assert np.allclose(oval.bounds, (18, 22, 4, 16), atol=0.01)
    assert r["tri"].points == [(1, 1), (9, 1), (5, 7)] and r["tri"].bounds == (1, 9, 1, 7)
    assert r["star"].marker == "diamond" and r["star"].marker_size == 11
    assert r["cut"].points == [(0, 0), (10, 0)] and r["cut"].arrow_end and not r["cut"].arrow_start
    assert r["ghost"].shape == "text" and r["ghost"].marker_size == 14 and (r["ghost"].cx, r["ghost"].cy) == (25, 5)
    vec = r["hot column"]
    assert vec.shape == "vector" and vec.arrow_end
    assert np.allclose(vec.bounds, (30, 30, 10, 15), atol=1e-9)
    # An unrotated rectangle, a circle or an ellipse can be an ROI.
    with pytest.raises(fv.FVoyagerError):
        t.set_roi(fv.Region.box("tilted roi", 10, 10, 4, 4, angle=10))
    with pytest.raises(fv.FVoyagerError):
        t.set_roi(fv.Region.polygon("poly roi", [(1, 1), (9, 1), (5, 7)]))
    with pytest.raises(ValueError):
        fv.Region.polygon("two", [(0, 0), (1, 1)])
    with pytest.raises(ValueError):
        fv.Region.point("p", 1, 1, marker="star")



def test_round_rois(viewer):
    data = np.arange(400, dtype=float).reshape(20, 20)
    t = viewer.show(data, "round")
    # Centre and radius snap to half pixels.
    c = t.set_roi(fv.Region.circle("", 10.2, 9.9, 2.6))
    region = c.region()
    assert region.shape == "circle" and (region.cx, region.cy, region.rx) == (10, 10, 2.5)
    assert c.pixels == (8, 12, 8, 12)
    inside = c.mask()
    cut = c.data()
    assert inside.shape == cut.shape == (5, 5)
    # Pixel centres within 2.5 of (10, 10): 21 of the 25.
    assert inside.sum() == 21 and not inside[0, 0] and inside[2, 2]
    stats = c.stats()
    assert stats.pixels == 21
    assert np.isclose(stats.mean, cut[inside].mean())
    with pytest.raises(ValueError):
        c.move_to(0, 1, 0, 1)
    # An ellipse turned upright: 1.5 wide, 3.5 tall.
    e = t.set_roi(fv.Region.ellipse("oval", 5, 5, 3.5, 1.5, angle=90))
    assert e.pixels == (4, 6, 2, 8)
    assert e.mask().sum() == fv.Region.ellipse("x", 5, 5, 3.5, 1.5, angle=90).contains(
        *np.meshgrid(np.arange(4, 7), np.arange(2, 9))).sum()
    upper = e.mask(origin="upper")
    assert np.array_equal(upper, e.mask()[::-1])
    # A rectangle's mask is all True.
    assert t.add_roi(1, 3, 1, 2).mask().all()


def test_region_contains():
    ring = fv.Region.circle("ring", 0, 0, 1)
    assert ring.contains(1, 0) and not ring.contains(1, 0.1)
    box = fv.Region.box("tilted", 0, 0, 4, 2, angle=90)   # 2 wide, 4 tall
    assert box.contains(0, 1.9) and not box.contains(1.9, 0)
    tri = fv.Region.polygon("tri", [(0, 0), (4, 0), (0, 4)])
    assert np.array_equal(tri.contains([1, 3], [1, 3]), [True, False])
    assert not fv.Region.point("p", 0, 0).contains(0, 0)

def test_region_files(viewer, tmp_path):
    t = viewer.show(np.zeros((40, 60)), "region files")
    reg = tmp_path / "in.reg"
    reg.write_text(
        "# Region file format: DS9 version 4.1\n"
        "global color=green width=1\n"
        "image\n"
        "circle(11,21,5) # text={ring}\n"
        "box(31,21,4,2,0) # color=red tag={amp}\n"
        "annulus(11,21,2,4)\n"
    )
    with pytest.warns(fv.RegionFileWarning, match="annulus"):
        assert viewer.load_regions(reg) == 2
    r = {region.name: region for region in t.regions()}
    assert r["ring"].shape == "circle" and (r["ring"].cx, r["ring"].cy, r["ring"].rx) == (10, 20, 5)
    assert r["amp"].bounds == (28, 32, 19, 21)   # ds9 counts pixels from 1
    text = viewer.save_regions()
    assert "\nimage\n" in text and "circle(11,21,5) # text={ring}" in text and "tag={amp} color=red" in text
    out = tmp_path / "out.reg"
    assert viewer.save_regions(out) is None and out.read_text() == text
    assert viewer.load_regions(out, replace=True) == 2   # the same two again, not four
    assert sorted(region.name for region in t.regions()) == ["amp", "ring"]
    with pytest.raises(ValueError):
        viewer.save_regions(system="galactic")

def test_rois(viewer):
    img = np.arange(6 * 8, dtype=np.float32).reshape(6, 8)  # rows y, columns x: value 8 y + x
    t = viewer.show(img, "roi")
    r = t.add_roi(1, 3, 2, 4)
    assert r.name == "roi1"
    assert r.pixels == (1, 3, 2, 4)
    assert r.bounds == (0.5, 3.5, 1.5, 4.5)
    assert r.size == (3, 3)
    reg = r.region()
    assert reg.source == "roi" and reg.center == (2.0, 3.0)
    assert reg.color == (255, 200, 0, 255)  # ROI default colour
    np.testing.assert_array_equal(r.data(), img[2:5, 1:4])
    np.testing.assert_array_equal(r.data(origin="upper"), img[2:5, 1:4][::-1])
    cut = r.layers()[0]
    assert cut.transform is not None
    s = r.stats()
    block = img[2:5, 1:4]
    assert (s.pixels, s.count) == (9, 9)
    assert s.mean == pytest.approx(block.mean())
    assert s.median == pytest.approx(np.median(block))
    assert s.std == pytest.approx(block.std())
    assert s.mad == pytest.approx(np.median(np.abs(block - np.median(block))))
    assert s.mad_std == pytest.approx(1.482602218505602 * s.mad)
    d = block - block.mean()
    m2 = (d**2).mean()
    assert s.skew == pytest.approx((d**3).mean() / m2**1.5, abs=1e-12)
    assert s.kurtosis == pytest.approx((d**4).mean() / m2**2 - 3)
    assert (s.min, s.max, s.sum) == (block.min(), block.max(), pytest.approx(block.sum()))

    # Edit: move keeps name and colour; set_roi with a Region; ROIs listed.
    r.move_to(0, 0, 0, 1)
    assert r.pixels == (0, 0, 0, 1)
    t.set_roi(fv.Region("free", 4.2, 6.9, 0.1, 0.4, color=(0, 0, 255, 255)))
    free = t.roi("free")
    assert free.pixels == (5, 6, 0, 0)  # edges snapped to the nearest pixel edges
    assert free.region().color == (0, 0, 255, 255)
    assert [x.name for x in t.rois()] == ["roi1", "free"]
    second = t.add_roi(0, 1, 0, 1)
    assert second.name == "roi2"
    assert second.region().color not in ((0, 255, 0, 255), r.region().color)  # its own colour

    # NaNs are excluded from the statistics but counted as pixels.
    img2 = img.copy()
    img2[0, 0] = np.nan
    viewer.show(img2, "roi")  # update in place keeps the ROIs
    s = r.stats()
    assert (s.pixels, s.count) == (2, 1)
    assert s.mean == 8.0

    with pytest.raises(fv.FVoyagerError) as err:
        r.stats(plane=3)
    assert err.value.code == "bad_request"
    with pytest.raises(fv.FVoyagerError):
        t.roi("nope").data()
    r.remove()
    assert [x.name for x in t.rois()] == ["free", "roi2"]
    with pytest.raises(ValueError):
        t.remove_roi("")
    t.clear_rois()
    assert t.rois() == []


def test_roi_style(viewer):
    t = viewer.show(np.zeros((6, 8), dtype=np.float32), "roistyle")
    r = t.add_roi(1, 3, 2, 4, line_style="dotted", line_width=3, fill=True, opacity=0.5)
    reg = r.region()
    assert (reg.line_style, reg.line_width) == ("dotted", 3.0)
    assert reg.fill == (255, 200, 0, 128)  # the ROI colour, half opaque
    # A move keeps the style; set_style changes only what it is given.
    r.move_to(0, 1, 0, 1)
    assert r.region().line_style == "dotted" and r.region().fill == (255, 200, 0, 128)
    r.set_style(fill=(0, 0, 255), line_style="dash-dot")
    reg = r.region()
    assert reg.fill == (0, 0, 255, 128) and reg.line_style == "dash-dot" and reg.line_width == 3.0
    r.set_style(opacity=0.1)
    assert r.region().fill == (0, 0, 255, 26)
    r.set_style(fill=False, line_style="solid")
    reg = r.region()
    assert reg.fill is None and reg.line_style == "solid"
    with pytest.raises(ValueError):
        r.set_style(line_style="wavy")
    with pytest.raises(ValueError):
        r.set_style(opacity=2)


def test_roi_across_layers(viewer):
    a = fv.Layer(np.full((4, 4), 1.0), name="A", transform=fv.translation(0, 0))
    b = fv.Layer(np.full((4, 4), 2.0), name="B", transform=fv.translation(4, 0))
    t = viewer.show([a, b], "two", layout="explicit")
    r = t.add_roi(2, 5, 0, 0)
    d = r.data()
    assert set(d) == {"A", "B"} and d["A"].shape == (1, 2) and d["B"].shape == (1, 2)
    assert r.stats().mean == pytest.approx(1.5)


def test_errors(viewer):
    with pytest.raises(fv.FVoyagerError) as err:
        viewer.frame("nope").data()
    assert err.value.code == "not_found"
    with pytest.raises(fv.FVoyagerError) as err:
        viewer.show(np.zeros(5), "line")
    assert err.value.code == "bad_request"
    with pytest.raises(TypeError):
        viewer.show(np.array(["a", "b"]), "text")
    with pytest.raises(ValueError):
        viewer.show(np.zeros((2, 2)), "")


def test_close_target(viewer):
    viewer.show(np.zeros((3, 3)), "tmp").close()
    assert "tmp" not in [t.name for t in viewer.targets()]


def test_events(viewer):
    seen = []
    got = threading.Event()

    def on_event(e):
        seen.append((e.kind, e.target))
        if e.kind == "regions":
            got.set()

    viewer.on("*", on_event)
    time.sleep(0.3)   # let the subscription connect
    t = viewer.show(np.zeros((3, 3)), "ev")
    t.add_regions(fv.Region("x", 0, 1, 0, 1))
    assert got.wait(5)
    assert ("added", "ev") in seen
    assert ("displayed", "ev") in seen
    with pytest.raises(ValueError):
        viewer.on("bogus", on_event)


def test_stream(viewer):
    for i in range(20):
        viewer.stream(np.full((16, 16), i, np.float32), "cam")
    deadline = time.time() + 5
    while time.time() < deadline:
        names = [t.name for t in viewer.targets()]
        if "cam" in names and viewer.frame("cam").data()[0, 0] == 19:
            break
        time.sleep(0.05)
    assert viewer.frame("cam").data()[0, 0] == 19   # the newest frame wins


def test_large_array(viewer):
    a = np.random.default_rng(1).normal(size=(2048, 2048)).astype(np.float32)
    np.testing.assert_array_equal(viewer.show(a, "big").data(), a)


def test_planes(viewer):
    cube = np.arange(4 * 3 * 5, dtype=np.float32).reshape(4, 3, 5)  # (planes, rows, columns)
    t = viewer.show(cube, "pycube")
    np.testing.assert_array_equal(t.data(), cube)
    np.testing.assert_array_equal(t.data(plane=2), cube[2])
    np.testing.assert_array_equal(t.data(plane=2, origin="upper"), cube[2][::-1])
    with pytest.raises(fv.FVoyagerError, match="out of range"):
        t.data(plane=4)
    with pytest.raises(ValueError):
        t.data(plane=-1)
    r = t.add_roi(1, 3, 0, 1)
    np.testing.assert_array_equal(r.data(plane=3), cube[3, 0:2, 1:4])
    assert r.data().shape == (4, 2, 3)


def test_view(viewer):
    viewer.show(np.zeros((40, 60)), "pyview")
    t = viewer.frame("pyview")
    v = t.view()
    assert v.target == "pyview" and v.shown and v.planes == 1 and v.plane == 0
    assert v.center == (29.5, 19.5)  # image centre
    v = t.set_view(center=(10, 5), zoom=4)
    assert v.center == (10.0, 5.0) and v.zoom == 4.0
    assert viewer.frame().view().zoom == 4.0  # "" = what the window shows
    v = t.set_view(fit=True)
    assert np.isnan(v.zoom) and v.center == (29.5, 19.5)
    with pytest.raises(fv.FVoyagerError, match="zoom"):
        t.set_view(zoom=0)
    with pytest.raises(fv.FVoyagerError, match="out of range"):
        t.set_view(plane=1)


def test_frame_settings(viewer):
    seen = []
    got = threading.Event()

    def on_settings(e):
        seen.append(e.target)
        got.set()

    viewer.on("settings", on_settings)
    time.sleep(0.3)   # let the subscription connect
    a = np.ones((6, 8), np.float32)
    t = viewer.show({"A": a, "B": a}, "pysettings")
    s = t.frame_settings()
    assert s.target == "pysettings" and s.shown
    assert s.trims is None and s.turns is None and s.world.settings is None
    assert s.world.source == "" and t.info().world_source == ""   # no header WCS
    v = t.view()
    assert v.keep_view is False and v.keep_parts == ()            # headless: no Keep View

    # World coordinates set by hand.
    w = t.set_world(fv.LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm", ("FX", "FY")))
    assert w.source == "manual" and [x.name for x in w.axes] == ["FX", "FY"] and w.axes[0].unit == "mm"
    assert w.settings.manual.offset == pytest.approx((-61.4, 30.2)) and w.settings.use_header
    assert t.world().source == "manual" and t.info().world_source == "manual"
    assert got.wait(5) and "pysettings" in seen

    # Trims; the other parts stay.
    s = t.set_trims([("without", "BIASSEC")])
    assert s.trims == [("without", "BIASSEC")] and s.world.source == "manual"
    assert t.trims() == [("without", "BIASSEC")]
    with pytest.raises(ValueError):
        t.set_trims([("keep", "DATASEC")])

    # Turns, composed step by step.
    assert t.orient("flip_h", ["A"]).turns == {"A": ((-1, 0), (0, 1))}
    t.orient("flip_h", ["A"])   # twice: back as it was
    assert t.orientation() == {}
    t.orient("left")            # every layer
    assert t.orientation() == {"A": ((0, -1), (1, 0)), "B": ((0, -1), (1, 0))}
    t.reset_orientation(["B"])
    assert list(t.orientation()) == ["A"]
    with pytest.raises(fv.FVoyagerError, match="flips and quarter turns"):
        t.set_turns({"A": ((2, 0), (0, 1))})
    with pytest.raises(ValueError):
        t.orient("sideways")

    # All three with show(); the header's WCS switched off.
    t2 = viewer.show(np.zeros((4, 4)), "pysettings2", trims=[("only", "DATASEC")], turns={"#0": "right"},
                     world=fv.WorldSettings(use_header=False, alt="B"))
    s = t2.frame_settings()
    assert s.trims == [("only", "DATASEC")] and s.turns == {"#0": ((0, 1), (-1, 0))}
    assert s.world.settings == fv.WorldSettings(None, False, "B") and s.world.source == ""
    with pytest.raises(fv.FVoyagerError):
        t2.set_world(alt="a")


def test_plugins(viewer):
    # The test server stands in for the application's plugins.
    ids = {p.id: p for p in viewer.plugins()}
    assert set(ids) == {"test", "histogram", "fft"} and ids["histogram"].methods == ["get", "models"]
    result, data = viewer.call_plugin("test", "echo", a=1, b=[1, 2], c="x")
    assert result == {"a": 1, "b": [1, 2], "c": "x"}
    np.testing.assert_array_equal(data["ramp"], [0.0, 1.0, 2.0])
    with pytest.raises(fv.FVoyagerError) as e:
        viewer.call_plugin("test", "missing")
    assert e.value.code == "not_found"


def test_histogram(viewer):
    h = viewer.histogram(bins=2)
    assert isinstance(h, fv.Histogram)
    np.testing.assert_array_equal(h.edges, [0.0, 1.0, 2.0])
    np.testing.assert_array_equal(h.counts, [3.0, 2.0])
    np.testing.assert_array_equal(h.centers, [0.5, 1.5])
    assert (h.source, h.plane, h.low, h.high, h.below, h.above, h.total) == ("image", 0, 0.0, 2.0, 1, 0, 6)
    assert h.log and not h.cumulative and h.error == ""
    assert h.bin_rule == "" and not h.widened and np.isnan(h.entropy_m)  # fields a viewer may leave out
    assert h.fit is None and h.fit_error == "" and not h.density
    np.testing.assert_allclose(h.densities, [3 / 6, 2 / 6])  # of all values, also those outside the bins


def test_histogram_fit(viewer):
    h = viewer.histogram(fit="gauss", fit_range=(0, 2), params={"sigma": {"value": 0.5, "fixed": True}})
    f = h.fit
    assert isinstance(f, fv.HistogramFit)
    assert f.model == "gauss" and f.names == ["area", "mu", "sigma"]
    assert f["mu"] == 0.9 and f.values["area"] == 5.0
    assert f.errors["area"] == 2.2 and np.isnan(f.errors["mu"]) and f.errors["sigma"] == 0.0  # null -> NaN
    assert f.fixed == {"area": False, "mu": False, "sigma": True}
    assert f.start["mu"] == 1.0 and f.derived == {"FWHM": 1.177}
    assert (f.statistic, f.statistic_value, f.ndf, f.bins, f.iterations, f.converged) == ("poisson", 0.4, 0, 2, 7, True)
    assert (f.low, f.high) == (0.0, 2.0) and np.isnan(f.reduced)  # no degrees of freedom left
    assert f.covariance.shape == (3, 3) and f.covariance[0, 0] == 4.0 and f.covariance[1, 1] == 0.01
    np.testing.assert_array_equal(f.x, [0.0, 1.0, 2.0])
    np.testing.assert_array_equal(f.y, [1.0, 4.0, 1.0])


def test_fit_models(viewer):
    models = viewer.fit_models()
    assert [m.id for m in models] == ["gauss"]
    g = models[0]
    assert isinstance(g, fv.FitModel) and g.name == "Gaussian"
    assert [p.name for p in g.parameters] == ["area", "mu", "sigma"]
    sigma = g.parameters[2]
    assert isinstance(sigma, fv.FitParameter)
    assert (sigma.label, sigma.unit, sigma.lower, sigma.upper) == ("σ", "data", 0.0, None)


def test_export_image(viewer, tmp_path):
    rgba = viewer.export_image(zoom=2, colorbar=True, axes=True, scale_bar=True)
    assert rgba.shape == (1, 2, 4) and rgba.dtype == np.uint8
    np.testing.assert_array_equal(rgba[0, 0], [255, 0, 0, 255])
    assert viewer.export_image(format="png") == b"\x89PNG"
    path = tmp_path / "view.png"
    assert viewer.export_image(path, area="image") is None
    assert path.read_bytes() == b"\x89PNG"
    with pytest.raises(ValueError):
        viewer.export_image(tmp_path / "view.xyz")
    with pytest.raises(ValueError):
        viewer.export_image(path, format="rgba")


def test_fft(viewer):
    s = viewer.fft(source="histogram")
    assert isinstance(s, fv.Spectrum)
    assert (s.kind, s.form, s.window) == ("1d", "polar", "none")
    assert (s.subtract_mean, s.spacing, s.x_label) == (True, 0.5, "value")
    np.testing.assert_array_equal(s.values, [0, 2, 0, 2])
    np.testing.assert_array_equal(s.frequency, [-1.0, -0.5, 0.0, 0.5])
    np.testing.assert_array_equal(s.magnitude, [0, 2, 0, 2])
    np.testing.assert_array_equal(s.phase, [0, 0, 0, 0])
    assert s.fx.size == 0 and s.targets == []


def test_psd_and_autocorrelation_of_the_panel(viewer):
    p = viewer.psd(source="histogram", method="welch", average="median")
    assert isinstance(p, fv.PowerSpectrum)
    assert (p.kind, p.method, p.average, p.segments, p.overlap, p.window) == ("1d", "welch", "median", 3, 0.5, "hann")
    np.testing.assert_array_equal(p.frequency, [-1.0, -0.5, 0.0, 0.5])
    assert p.variance == 2.5   # the sum, 5, times the step, 0.5
    a = viewer.autocorrelation(source="histogram")
    assert isinstance(a, fv.Autocorrelation)
    assert (a.variance, a.x_label) == (4.0, "value")
    np.testing.assert_array_equal(a.correlation, [0.25, -0.5, 1.0, -0.5])
    np.testing.assert_array_equal(a.lag, [-1.0, -0.5, 0.0, 0.5])


def test_table_from_reply():
    """Decoding a "table" plugin reply (no viewer needed): numeric arrays
    reshaped to (rows, *cell shape), masks for nulls, strings, variable-length
    cells, and empty arrays for zero rows."""
    col = lambda name, type_, shape=(), vla=False: {  # noqa: E731
        "name": name, "type": type_, "dtype": type_, "shape": list(shape), "variable_length": vla, "unit": "m"}
    reply = {
        "title": "cat.fits[1] CAT", "file": "cat.fits", "entry": 1, "entry_name": "CAT", "rows": 10,
        "first_row_number": 1, "start": 2, "stop": 4,
        "columns": [col("ID", "int"), col("VEC", "float", (2, 3)), col("NAME", "string"), col("VLA", "float", vla=True),
                    col("NUL", "int"), col("C", "complex", vla=True)],
        "names": ["ID", "VEC", "NAME", "VLA", "NUL", "C"],
        "strings": {"NAME": ["a", "b"]},
        "lists": {"VLA": [[], [1.5, None]], "C": [[[1, 2]], []]},
        "masked": ["NUL"],
    }
    arrays = {"ID": np.array([3, 4]), "VEC": np.arange(12.0).reshape(2, 6), "NUL": np.array([7, 8]),
              "mask/NUL": np.array([False, True])}
    t = fv.Table._from_reply(reply, arrays)
    assert len(t) == 2 and t.rows == 10 and t.names[:2] == ["ID", "VEC"]
    assert list(t["ID"]) == [3, 4]
    assert t["VEC"].shape == (2, 2, 3) and t["VEC"][1, 0, 0] == 6
    assert list(t["NAME"]) == ["a", "b"]
    assert len(t["VLA"][0]) == 0 and np.isnan(t["VLA"][1][1])
    assert np.ma.is_masked(t["NUL"][1]) and t["NUL"][0] == 7
    assert t["C"][0][0] == 1 + 2j
    assert t.column("VEC").shape == (2, 3) and t.column("ID").unit == "m"

    empty = fv.Table._from_reply({**reply, "start": 4, "stop": 4, "strings": {"NAME": []},
                                  "lists": {"VLA": [], "C": []}, "masked": []}, {})
    assert empty["VEC"].shape == (0, 2, 3) and empty["ID"].dtype == np.int64


def test_overscan_from_reply():
    """Decoding an "overscan" plugin reply (no viewer needed): one layer per
    entry, arrays by layer index, a layer left uncorrected."""
    reply = {
        "region": "auto", "region_used": "header:BIASSEC", "method": "polynomial", "statistic": "median",
        "axis": "auto", "skip": 2, "order": 1, "clip_sigma": 3.0, "title": "ccd.fits", "plane": 0,
        "target": "overscan.corrected", "error": "",
        "layers": [
            {"name": "AMP1", "region": "BIASSEC [5:6,1:3]", "corrected": True, "error": "", "per_row": True,
             "overscan": [4, 5, 0, 2], "used": [5, 5, 0, 2], "pixels": 3, "level": 10.5, "rms": 0.1,
             "coefficients": [10.5, 1.0], "domain": [0, 2]},
            {"name": "AMP2", "region": "BIASSEC ", "corrected": False, "error": "no BIASSEC in the header"},
        ],
    }
    arrays = {"corrected/0": np.ones((3, 6), np.float32), "model/0": np.array([9.5, 10.5, 11.5]),
              "lines/0": np.array([0.0, 1.0, 2.0]), "measured/0": np.array([9.4, 10.6, 30.0]),
              "rejected/0": np.array([0.0, 0.0, 1.0]), "corrected/1": np.zeros((3, 6), np.float32)}
    o = fv.Overscan._from_reply(reply, arrays)
    assert o.region_used == "header:BIASSEC" and o.skip == 2 and len(o.layers) == 2
    a, b = o.layers
    assert a.corrected and a.used == (5, 5, 0, 2) and a.coefficients.tolist() == [10.5, 1.0]
    assert a.rejected.dtype == bool and a.rejected.tolist() == [False, False, True]
    assert a.bias().shape == (3, 6) and a.bias()[2, 0] == 11.5
    assert not b.corrected and b.error and b.image.shape == (3, 6) and len(b.model) == 0
    try:
        _ = o.image
        raise AssertionError("two layers: image is ambiguous")
    except ValueError:
        pass

