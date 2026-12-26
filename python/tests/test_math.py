"""Image Math through the remote API (Viewer.math, check_math), against the
headless test server's TargetStore."""

import numpy as np
import pytest

import fvoyager as fv


@pytest.fixture
def viewer(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    yield v
    v.close()


def test_math_new_target(viewer):
    viewer.show(np.arange(12, dtype=np.uint16).reshape(3, 4), "flat1")
    viewer.show(np.full((3, 4), 2, np.uint16), "flat2")
    t = viewer.math("flat1 - flat2")
    assert t.name == "math (flat1)"
    out = t.data()
    assert out.dtype == np.float32
    np.testing.assert_array_equal(out, np.arange(12).reshape(3, 4) - 2)
    info = t.info()
    assert info.source == "math:flat1 - flat2" and info.displayed
    # Inputs are untouched; one input gives a new target too.
    sq = viewer.math("flat2**2", "sq", float64=True)
    assert sq.data().dtype == np.float64 and float(sq.data()[0, 0]) == 4.0
    np.testing.assert_array_equal(viewer.frame("flat2").data(), np.full((3, 4), 2))
    # The same name again replaces the result.
    t = viewer.math("flat1 + flat2", "sq")
    assert float(t.data()[0, 0]) == 2.0 and t.info().source == "math:flat1 + flat2"


def test_math_bindings_and_reductions(viewer):
    viewer.show(np.array([[1.0, 2.0, 3.0], [10.0, 20.0, 30.0]]), "raw")
    t = viewer.math("A - mean(A, axis=1)", "rows", A="raw")
    np.testing.assert_allclose(t.data(), [[-1, 0, 1], [-10, 0, 10]])
    # Labels that clash with math()'s own parameters go in bindings.
    t = viewer.math("name * 2", "doubled", bindings={"name": "raw"})
    assert float(t.data()[1, 2]) == 60.0
    check = viewer.check_math("A + B", A="raw", B="rows")
    assert check.inputs == ["raw", "rows"] and check.summary == "3 × 2, float32"
    assert "check" not in [x.name for x in viewer.targets()]


def test_math_mosaic_settings_and_rois(viewer):
    a = np.zeros((4, 6), np.float32)
    layers = [
        fv.Layer(a + 10, "AMPE", metadata={"DATASEC": "[2:5,1:4]"}),
        fv.Layer(a + 20, "AMPF", metadata={"DATASEC": "[2:5,1:4]"}, transform=fv.translation(6, 0)),
    ]
    e1 = viewer.show(layers, "exp1")
    viewer.show({"AMPF": a + 2, "AMPE": a + 1}, "exp2")
    e1.set_trims([("only", "DATASEC")])
    e1.add_roi(1, 2, 1, 2, "box")
    t = viewer.math("exp1 - exp2")
    d = t.data()
    assert float(d["AMPE"][0, 0]) == 9.0 and float(d["AMPF"][0, 0]) == 18.0
    # The reference's placement, trims and ROIs come with it.
    assert t.frame_settings().trims == [("only", "DATASEC")]
    assert [r.name for r in t.rois()] == ["box"]
    assert {l.name: l.transform for l in t.layers()}["AMPF"] == fv.translation(6, 0)
    # Layers missing from an input are left out, with a warning.
    viewer.show({"AMPF": a, "AMPG": a, "AMPH": a}, "partial")
    with pytest.warns(fv.MathWarning, match="AMPE"):
        t = viewer.math("exp1 - partial", "part")
    assert [l.name for l in t.layers()] == ["AMPF"]


def test_math_bitwise_matches_numpy(viewer):
    raw = np.random.default_rng(3).integers(0, 65536, (40, 50), dtype=np.uint16)
    viewer.show(raw, name="raw")
    wide = raw.astype(np.int64)   # numpy would drop bits at 16
    for expression, expected in [
        ("raw << 3", wide << 3),
        ("raw >> 5", wide >> 5),
        ("raw - 30000 >> 2", wide - 30000 >> 2),
        ("bitwise_and(raw, 4080) >> 4", (wide & 4080) >> 4),
        ("bitwise_or(raw << 16, raw)", (wide << 16) | wide),
        ("bitwise_xor(raw, bitwise_not(raw >> 1))", wide ^ ~(wide >> 1)),
    ]:
        t = viewer.math(expression, "bits", float64=True)
        np.testing.assert_array_equal(t.data(), expected)


def test_math_errors(viewer):
    viewer.show(np.zeros((2, 2)), "img")
    # Never over one of its inputs.
    with pytest.raises(fv.FVoyagerError, match="cannot replace its input img"):
        viewer.math("img * 2", "img")
    # Errors mark the place.
    with pytest.raises(fv.FVoyagerError, match=r"no image called nope.*\n.*img \+ nope\n\s+\^\^\^\^"):
        viewer.math("img + nope")
    with pytest.raises(fv.FVoyagerError, match="unknown function"):
        viewer.check_math("foo(img)")
    with pytest.raises(fv.FVoyagerError, match="do not broadcast"):
        viewer.show(np.zeros((3, 3)), "other")
        viewer.math("img + other")


def test_math_recompute(viewer):
    viewer.show(np.full((3, 4), 10.0), "live")
    viewer.show(np.full((3, 4), 1.0), "dark")
    clean = viewer.math("live - dark", "clean", recompute=True)
    once = viewer.math("live - dark", "once")
    assert float(clean.data()[0, 0]) == 9.0
    # A new frame of the input: the result follows, the other does not.
    viewer.show(np.full((3, 4), 30.0), "live")
    assert float(clean.data()[0, 0]) == 29.0
    assert float(once.data()[0, 0]) == 9.0
    # A loop is refused.
    with pytest.raises(fv.FVoyagerError):
        viewer.math("clean + 1", "live", recompute=True)


def test_math_layer_selector(viewer):
    viewer.show({"AMPE": np.full((3, 4), 10.0), "AMPF": np.full((3, 4), 20.0)}, "exp", layout="grid")
    t = viewer.math("exp['AMPF'] - exp['AMPE']", "diff")
    assert t.layers() and len(t.layers()) == 1
    assert float(t.data()[0, 0]) == 10.0
    with pytest.raises(fv.FVoyagerError, match="its layers: AMPE, AMPF"):
        viewer.math("exp['AMPX'] * 2", "bad")
