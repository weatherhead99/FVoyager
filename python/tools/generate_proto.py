#!/usr/bin/env python3
"""Regenerates python/src/fvoyager/_proto/fvoyager_pb2.py from
proto/fvoyager/v1/fvoyager.proto. Run after changing the .proto:

    python python/tools/generate_proto.py [--protoc PATH]

The generated file is committed, so installing the client never needs
protoc. Its header names the protoc version; keep the protobuf requirement
in pyproject.toml at least that version.
"""

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROTO_DIR = ROOT / "proto"
PROTO = PROTO_DIR / "fvoyager" / "v1" / "fvoyager.proto"
OUT = ROOT / "python" / "src" / "fvoyager" / "_proto" / "fvoyager_pb2.py"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--protoc", default=shutil.which("protoc") or "protoc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([args.protoc, f"-I{PROTO_DIR}", f"--python_out={tmp}", str(PROTO)], check=True)
        generated = Path(tmp) / "fvoyager" / "v1" / "fvoyager_pb2.py"
        OUT.write_text(generated.read_text(encoding="utf-8"), encoding="utf-8")
    print(f"wrote {OUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
