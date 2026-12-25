"""Finding running viewers: connection files (docs/DESIGN.md §8).

Each viewer writes ``<runtime dir>/viewer-<name>.json`` on start and removes
it on exit. The runtime directory matches the C++ side
(``fv::remote::defaultRuntimeDirectory``).
"""

from __future__ import annotations

import json
import os
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import List, Optional

PROTOCOL_VERSION = 1
DEFAULT_VIEWER_NAME = "fvoyager"


@dataclass
class ConnectionInfo:
    name: str
    host: str
    command_port: int
    data_port: int
    event_port: int
    key: str
    pid: int = 0
    protocol_version: int = PROTOCOL_VERSION
    transport: str = "tcp"
    server: str = ""
    window: bool = True         # False: a headless fvoyager-server
    started: float = 0.0
    path: Optional[Path] = None

    def endpoint(self, port: int) -> str:
        return f"{self.transport}://{self.host}:{port}"

    @classmethod
    def from_json(cls, text: str, path: Optional[Path] = None) -> "ConnectionInfo":
        d = json.loads(text)
        return cls(
            name=str(d["name"]),
            host=str(d.get("host", "127.0.0.1")),
            command_port=int(d["command_port"]),
            data_port=int(d["data_port"]),
            event_port=int(d["event_port"]),
            key=str(d["key"]),
            pid=int(d.get("pid", 0)),
            protocol_version=int(d.get("protocol_version", PROTOCOL_VERSION)),
            transport=str(d.get("transport", "tcp")),
            server=str(d.get("server", "")),
            window=bool(d.get("window", True)),
            started=float(d.get("started", 0.0)),
            path=path,
        )


def runtime_dir() -> Path:
    """Where connection files live on this machine."""
    env = os.environ.get("FVOYAGER_RUNTIME_DIR")
    if env:
        return Path(env)
    if sys.platform == "win32":
        local = os.environ.get("LOCALAPPDATA")
        base = Path(local) if local else Path(os.environ.get("TEMP", "."))
        return base / "FVoyager" / "runtime"
    xdg = os.environ.get("XDG_RUNTIME_DIR")
    if xdg:
        return Path(xdg) / "fvoyager"
    home = Path.home()
    if sys.platform == "darwin":
        return home / "Library" / "Application Support" / "FVoyager" / "runtime"
    return home / ".local" / "share" / "fvoyager" / "runtime"


def process_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if sys.platform == "win32":
        import ctypes

        PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
        STILL_ACTIVE = 259
        kernel32 = ctypes.windll.kernel32  # type: ignore[attr-defined]
        handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not handle:
            return kernel32.GetLastError() == 5  # access denied: exists
        code = ctypes.c_ulong()
        ok = kernel32.GetExitCodeProcess(handle, ctypes.byref(code))
        kernel32.CloseHandle(handle)
        return bool(ok) and code.value == STILL_ACTIVE
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def parse_viewers(files: "dict[str, str]", check_pid: bool) -> List[ConnectionInfo]:
    """Connection infos from {path: json text}, newest first."""
    out = []
    for path, text in files.items():
        try:
            info = ConnectionInfo.from_json(text, Path(path))
        except (ValueError, KeyError, TypeError):
            continue
        if check_pid and not process_alive(info.pid):
            continue
        out.append(info)
    out.sort(key=lambda i: i.started, reverse=True)
    return out


def list_viewers(directory: Optional[Path] = None) -> List[ConnectionInfo]:
    """Running viewers and servers on this machine, most recently started
    first; `window` is False for a headless `fvoyager-server`."""
    d = Path(directory) if directory else runtime_dir()
    files = {}
    try:
        for p in d.glob("viewer-*.json"):
            try:
                files[str(p)] = p.read_text(encoding="utf-8")
            except OSError:
                continue
    except OSError:
        return []
    return parse_viewers(files, check_pid=True)


def choose_viewer(viewers: List[ConnectionInfo], name: Optional[str]) -> ConnectionInfo:
    """The one called `name`; without a name the newest viewer, or the
    newest headless server if no viewer runs. `viewers` is newest first."""
    if not viewers:
        raise ConnectionError("no FVoyager viewer is running (no connection file found)")
    if name is None:
        return next((v for v in viewers if v.window), viewers[0])
    for v in viewers:
        if v.name == name:
            return v
    names = ", ".join(v.name for v in viewers)
    raise ConnectionError(f"no viewer named {name!r} is running (running: {names})")
