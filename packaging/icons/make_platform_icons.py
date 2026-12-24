#!/usr/bin/env python3
"""Pack data/icons/fvoyager-<size>.png into fvoyager.ico (Windows: the
executable and the installer) and fvoyager.icns (macOS: the app bundle),
beside this script.

Both formats can hold PNG images as they are, so nothing is redrawn or
resampled: rerun this after changing the PNGs. Standard library only.

    python3 packaging/icons/make_platform_icons.py
"""

import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
PNGS = HERE.parents[1] / "data" / "icons"


def png(size: int) -> bytes:
    data = (PNGS / f"fvoyager-{size}.png").read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"fvoyager-{size}.png is not a PNG")
    width, height = struct.unpack(">II", data[16:24])
    if (width, height) != (size, size):
        raise SystemExit(f"fvoyager-{size}.png is {width} x {height}, not {size} x {size}")
    return data


def ico(sizes) -> bytes:
    images = [png(s) for s in sizes]
    header = struct.pack("<HHH", 0, 1, len(images))   # reserved, type 1 = icon, count
    offset = len(header) + 16 * len(images)
    entries, blobs = b"", b""
    for size, data in zip(sizes, images):
        side = 0 if size >= 256 else size             # 0 means 256
        entries += struct.pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(data), offset)
        blobs += data
        offset += len(data)
    return header + entries + blobs


def icns(types) -> bytes:
    body = b""
    for kind, size in types:
        data = png(size)
        body += kind + struct.pack(">I", 8 + len(data)) + data
    return b"icns" + struct.pack(">I", 8 + len(body)) + body


def main() -> None:
    (HERE / "fvoyager.ico").write_bytes(ico([16, 32, 48, 64, 128, 256]))
    # PNG-based icns types: icp4/icp5/icp6 = 16/32/64, ic07/ic08/ic09 =
    # 128/256/512, and the Retina (@2x) ones ic11/ic12/ic13/ic14.
    (HERE / "fvoyager.icns").write_bytes(icns([
        (b"icp4", 16), (b"icp5", 32), (b"icp6", 64),
        (b"ic07", 128), (b"ic08", 256), (b"ic09", 512),
        (b"ic11", 32), (b"ic12", 64), (b"ic13", 256), (b"ic14", 512),
    ]))
    print("wrote fvoyager.ico and fvoyager.icns")


if __name__ == "__main__":
    main()
