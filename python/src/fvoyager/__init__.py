"""Python client for the FVoyager image viewer.

    import fvoyager as fv
    v = fv.connect()                         # the viewer on this machine
    v.show(image, "dark")                    # create or update target "dark"
    v.show({"amp0": a0, "amp1": a1}, "ccd")  # several layers: a mosaic
    for r in v.frame("dark").regions():
        print(r.name, r.bounds)
    arr = v.frame("dark").data()             # numpy array back
"""

from .arrays import Layer, translation
from .client import Event, FVoyagerError, Region, Target, TargetInfo, Viewer, connect
from .connection import ConnectionInfo, list_viewers, runtime_dir

__version__ = "0.1.0"

__all__ = [
    "ConnectionInfo",
    "Event",
    "FVoyagerError",
    "Layer",
    "Region",
    "Target",
    "TargetInfo",
    "Viewer",
    "connect",
    "list_viewers",
    "runtime_dir",
    "translation",
]
