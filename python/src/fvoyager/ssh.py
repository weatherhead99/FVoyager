"""Reaching a viewer on another machine through an SSH tunnel.

The viewer only listens on 127.0.0.1 there; we read its connection file
over SSH and forward its three ports to local ones (``ssh -N -L ...``).
Needs the OpenSSH client and key-based (non-interactive) login. The remote
machine must be Linux or macOS.
"""

from __future__ import annotations

import dataclasses
import shlex
import socket
import subprocess
import time
from pathlib import Path
from typing import Dict, List, Optional, Union

from .connection import ConnectionInfo, parse_viewers

_MARK = "@@FVOYAGER-CONNECTION-FILE "

# Mirrors fv::remote::defaultRuntimeDirectory(); skips viewers whose process
# is gone (their pid is checked on the remote machine).
_LIST_SCRIPT = r"""
if [ -n "$FV_DIR" ]; then d=$FV_DIR
elif [ -n "${FVOYAGER_RUNTIME_DIR:-}" ]; then d=$FVOYAGER_RUNTIME_DIR
elif [ -n "${XDG_RUNTIME_DIR:-}" ]; then d=$XDG_RUNTIME_DIR/fvoyager
elif [ "$(uname)" = Darwin ]; then d="$HOME/Library/Application Support/FVoyager/runtime"
else d=$HOME/.local/share/fvoyager/runtime
fi
for f in "$d"/viewer-*.json; do
  [ -f "$f" ] || continue
  pid=$(sed -n 's/.*"pid": *\([0-9][0-9]*\).*/\1/p' "$f")
  [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || continue
  printf '\n%s%s\n' "@@FVOYAGER-CONNECTION-FILE " "$f"
  cat "$f"
done
"""


def _ssh_base(host: str) -> List[str]:
    return ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", host]


def remote_viewers(host: str, runtime_dir: Optional[Union[str, Path]] = None) -> List[ConnectionInfo]:
    """Running viewers on `host`, most recently started first."""
    script = f"FV_DIR={shlex.quote(str(runtime_dir)) if runtime_dir else ''}\n{_LIST_SCRIPT}"
    proc = subprocess.run(
        [*_ssh_base(host), "sh -c " + shlex.quote(script)],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,   # reported below, with what ssh said
    )
    if proc.returncode != 0:
        raise ConnectionError(f"ssh {host} failed: {proc.stderr.strip() or proc.returncode}")
    files: Dict[str, str] = {}
    for chunk in proc.stdout.split("\n" + _MARK)[1:]:
        path, _, text = chunk.partition("\n")
        files[path] = text
    return parse_viewers(files, check_pid=False)


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _port_open(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.2):
            return True
    except OSError:
        return False


class SshTunnel:
    """Forwards a remote viewer's ports to local ones while alive."""

    def __init__(self, host: str, info: ConnectionInfo, timeout: float = 15.0):
        ports = {
            "command_port": _free_port(),
            "data_port": _free_port(),
            "event_port": _free_port(),
        }
        args = [*_ssh_base(host), "-N", "-o", "ExitOnForwardFailure=yes"]
        for field, local in ports.items():
            args += ["-L", f"127.0.0.1:{local}:127.0.0.1:{getattr(info, field)}"]
        self._process = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                         stderr=subprocess.PIPE)
        self.local_info = dataclasses.replace(info, host="127.0.0.1", **ports)

        deadline = time.monotonic() + timeout
        while not all(_port_open(p) for p in ports.values()):
            if self._process.poll() is not None:
                err = self._process.stderr.read().decode(errors="replace") if self._process.stderr else ""
                raise ConnectionError(f"ssh tunnel to {host} failed: {err.strip()}")
            if time.monotonic() > deadline:
                self.close()
                raise ConnectionError(f"ssh tunnel to {host} did not come up within {timeout} s")
            time.sleep(0.1)

    def close(self) -> None:
        if self._process.poll() is None:
            self._process.terminate()
            try:
                self._process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._process.kill()
