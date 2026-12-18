#!/usr/bin/env python3
"""Regenerates python/src/fvoyager/_proto/fvoyager_pb2.py from
proto/fvoyager/v1/fvoyager.proto. Run after changing the .proto:

    python python/tools/generate_proto.py

The generated file is committed, so installing the client never needs
protoc. It is always made by the same protoc, the one in grpcio-tools
GRPCIO_TOOLS below, so that the code does not depend on whichever protoc
happens to be installed: Python protobuf refuses generated code newer than
the installed runtime, and pyproject.toml's protobuf requirement must be at
least the version named in the generated file's header (checked here).

protoc is taken, in this order, from grpcio-tools in this interpreter (if it
is that exact version), from `uv run --with grpcio-tools==...` (if uv is on
PATH), or from --protoc (a standalone protoc of exactly PROTOC_VERSION).

The ctest `python.proto_current` fails when the committed file no longer
matches the .proto.
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# The pinned generator. grpcio-tools 1.69-1.71 bundle protoc 29.0, whose
# Python code needs protobuf >= 5.29.0; later releases need protobuf 6.
GRPCIO_TOOLS = "1.71.0"
PROTOC_VERSION = "29.0"

ROOT = Path(__file__).resolve().parents[2]
PROTO_DIR = ROOT / "proto"
PROTO = PROTO_DIR / "fvoyager" / "v1" / "fvoyager.proto"
OUT = ROOT / "python" / "src" / "fvoyager" / "_proto" / "fvoyager_pb2.py"
PYPROJECT = ROOT / "python" / "pyproject.toml"


def protoc_command(explicit: "str | None") -> "list[str]":
    if explicit:
        return [explicit]
    try:
        from importlib.metadata import version

        if version("grpcio-tools") == GRPCIO_TOOLS:
            return [sys.executable, "-m", "grpc_tools.protoc"]
    except Exception:
        pass
    uv = shutil.which("uv")
    if uv:
        return [uv, "run", "--no-project", "--quiet", "--with", f"grpcio-tools=={GRPCIO_TOOLS}",
                "python", "-m", "grpc_tools.protoc"]
    sys.exit(f"need protoc {PROTOC_VERSION}: install uv, or run\n"
             f"    pip install grpcio-tools=={GRPCIO_TOOLS}\n"
             f"and run this script with that Python, or pass --protoc")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--protoc", help=f"a standalone protoc, version {PROTOC_VERSION} exactly")
    args = parser.parse_args()
    protoc = protoc_command(args.protoc)

    reported = subprocess.run(protoc + ["--version"], check=True, capture_output=True, text=True).stdout.strip()
    if reported != f"libprotoc {PROTOC_VERSION}":
        sys.exit(f"{' '.join(protoc)} is '{reported}', not libprotoc {PROTOC_VERSION}")

    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(protoc + [f"-I{PROTO_DIR}", f"--python_out={tmp}", str(PROTO)], check=True)
        generated = (Path(tmp) / "fvoyager" / "v1" / "fvoyager_pb2.py").read_text(encoding="utf-8")

    gencode = re.search(r"^# Protobuf Python Version: (\S+)$", generated, re.M).group(1)
    floor = re.search(r'"protobuf>=([^"]+)"', PYPROJECT.read_text(encoding="utf-8"))
    if not floor or [int(x) for x in floor.group(1).split(".")] < [int(x) for x in gencode.split(".")]:
        sys.exit(f"pyproject.toml must require protobuf>={gencode} (the generated code's version)")

    OUT.write_text(generated, encoding="utf-8", newline="\n")
    print(f"wrote {OUT.relative_to(ROOT)} (protoc {PROTOC_VERSION}, needs protobuf>={gencode})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
