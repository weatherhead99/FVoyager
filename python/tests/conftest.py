"""Starts the headless C++ test server (tests/remote_test_server.cpp).

The binary is taken from $FVOYAGER_TEST_SERVER, or searched for in the
repository's build directories; tests needing it are skipped otherwise.
"""

import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
EXE = "fvoyager-test-server" + (".exe" if sys.platform == "win32" else "")


def _find_server():
    env = os.environ.get("FVOYAGER_TEST_SERVER")
    if env:
        return Path(env)
    candidates = sorted((ROOT / "build").glob(f"**/{EXE}"), key=lambda p: p.stat().st_mtime, reverse=True)
    return candidates[0] if candidates else None


@pytest.fixture
def server(request, tmp_path):
    """A running test server; yields its runtime directory. It serves the
    files under tmp_path / "files" (list_files, open_file). Parametrize it
    (indirect) with extra arguments, e.g. ["--headless"]."""
    exe = _find_server()
    if exe is None or not exe.exists():
        pytest.skip(f"{EXE} not built (set FVOYAGER_TEST_SERVER)")
    runtime = tmp_path / "runtime"
    files = tmp_path / "files"
    files.mkdir()
    proc = subprocess.Popen(
        [str(exe), "--runtime-dir", str(runtime), "--root", str(files), *getattr(request, "param", [])],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    )
    line = proc.stdout.readline().strip()
    if not line:
        proc.kill()
        pytest.fail("test server did not start")
    try:
        yield runtime
    finally:
        proc.stdin.close()   # the server exits when stdin closes
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
