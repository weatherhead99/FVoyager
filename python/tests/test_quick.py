"""The quick interface (fv.show, fv.get, ...) against the C++ test server."""

import os
import stat
import sys

import numpy as np
import pytest

import fvoyager as fv
from fvoyager import quick

from conftest import _find_server


@pytest.fixture(autouse=True)
def fresh(monkeypatch, tmp_path):
    """No current viewer, and no connection files but the test's own."""
    monkeypatch.setattr(quick, "_current", None)
    monkeypatch.setattr(quick, "_last_name", None)
    monkeypatch.setenv("FVOYAGER_RUNTIME_DIR", str(tmp_path / "none"))
    yield
    if quick._current is not None:
        quick._current.close()


def test_show_get_lazy_connect(server, monkeypatch):
    monkeypatch.setenv("FVOYAGER_RUNTIME_DIR", str(server))
    a = np.arange(12, dtype=np.float32).reshape(3, 4)
    assert fv.show(a) == "image"                 # connects on first use
    np.testing.assert_array_equal(fv.get("image"), a)
    assert fv.show(a * 2, "dark") == "dark"
    assert fv.show(a * 3) == "dark"              # the last name is reused
    np.testing.assert_array_equal(fv.get("dark"), a * 3)
    assert set(fv.targets()) >= {"image", "dark"}
    assert isinstance(fv.viewer(), fv.Viewer)
    fv.close("image")
    assert "image" not in fv.targets()


def test_connect_makes_current(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    assert fv.viewer() is v
    fv.show(np.zeros((2, 2)), "z")
    assert "z" in [t.name for t in v.targets()]


def test_mosaic_is_a_dict_and_header(server):
    fv.connect(runtime_dir=server, timeout=5)
    a = np.ones((4, 4), dtype=np.float32)
    fv.show([fv.Layer(a, "amp0", metadata=[("GAIN", "1.5", "e/ADU")]),
             fv.Layer(a * 2, "amp1", metadata={"GAIN": "1.7"})], "ccd")
    got = fv.get("ccd")
    assert isinstance(got, dict) and set(got) == {"amp0", "amp1"}
    np.testing.assert_array_equal(got["amp1"], a * 2)
    h = fv.header("ccd")
    assert set(h) == {"amp0", "amp1"}
    assert h["amp0"]["GAIN"] == "1.5" and "GAIN" in h["amp0"]
    one = fv.header("ccd", layer="amp1")
    assert one.get("GAIN") == "1.7" and one.get("NOPE", 0) == 0
    with pytest.raises(KeyError):
        one["NOPE"]


def test_levels_and_roi(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    a = np.arange(36, dtype=np.float32).reshape(6, 6)
    fv.show(a, "img")
    fv.levels(1, 20, "img")
    assert v.frame("img").frame_settings() is not None
    fv.levels("minmax", name="img")
    with pytest.raises(TypeError):
        fv.levels(1, name="img")
    with pytest.raises(fv.FVoyagerError, match="no ROI"):
        fv.roi(name="img")
    v.frame("img").add_roi(1, 3, 2, 4, name="box")
    assert fv.rois("img") == ["box"]
    np.testing.assert_array_equal(fv.roi(name="img"), a[2:5, 1:4])


def test_no_viewer_says_how_to_start():
    with pytest.raises(ConnectionError, match="start=True"):
        fv.show(np.zeros((2, 2)))


@pytest.mark.parametrize("server", [["--headless", "--name", "lab"]], indirect=True)
def test_server_only_by_name(server, monkeypatch):
    """Nothing would appear on screen: a headless server must be asked for."""
    monkeypatch.setenv("FVOYAGER_RUNTIME_DIR", str(server))
    assert [i.window for i in fv.list_viewers()] == [False]
    with pytest.raises(ConnectionError, match=r'start=True.*fv\.connect\("lab"\)'):
        fv.show(np.zeros((2, 2)))
    with pytest.raises(FileNotFoundError):       # start=True starts a viewer all the same
        monkeypatch.setenv("FVOYAGER", str(server / "no-such-program"))
        fv.show(np.zeros((2, 2)), start=True)
    fv.connect("lab")
    assert fv.show(np.zeros((2, 2)), "z") == "z"


@pytest.mark.skipif(sys.platform == "win32", reason="uses a shell script as the viewer")
def test_start_runs_the_viewer(tmp_path, monkeypatch):
    exe = _find_server()
    if exe is None or not exe.exists():
        pytest.skip("fvoyager-test-server not built")
    runtime = tmp_path / "rt"
    files = tmp_path / "files"
    files.mkdir()
    monkeypatch.setenv("FVOYAGER_RUNTIME_DIR", str(runtime))
    # A stand-in for fvoyager: the test server, kept alive by a held stdin
    # (it exits when stdin closes), under the script's own pid.
    script = tmp_path / "fake-fvoyager"
    script.write_text(f'#!/bin/bash\nexec "{exe}" --runtime-dir "{runtime}" --root "{files}" < <(sleep 30)\n')
    script.chmod(script.stat().st_mode | stat.S_IEXEC)
    try:
        assert fv.show(np.ones((2, 3)), "s", start=str(script)) == "s"
        assert fv.get("s").shape == (2, 3)
    finally:
        pid = quick._current.info.pid if quick._current else 0
        if pid:
            os.kill(pid, 15)


def test_open_on_a_server(server):
    fv.connect(runtime_dir=server, timeout=5)
    path = server.parent / "files" / "flat1.npy"
    np.save(path, np.full((3, 2), 7.0, dtype=np.float32))
    name = fv.open(path)                  # a server has no views: not shown, no error
    assert name in fv.targets()
    np.testing.assert_array_equal(fv.get(name), np.full((3, 2), 7.0))


def test_header_without_pixels(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    fv.show(fv.Layer(np.zeros((500, 400), dtype=np.float32), "big", metadata={"EXPTIME": "30"}), "big")
    assert v.frame("big").header() == [("EXPTIME", "30", "")]
    request = fv.client.pb.Request()
    request.get_data.target = "big"
    request.get_data.header_only = True
    reply, frames = v._call(request)
    assert [len(f.buffer) for f in frames] == [0]
    assert reply.data.arrays[0].dtype == "" and list(reply.data.arrays[0].shape) == []
    assert fv.header("big")["EXPTIME"] == "30"
