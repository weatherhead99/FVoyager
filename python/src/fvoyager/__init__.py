"""Python client for the FVoyager image viewer.

    import fvoyager as fv
    v = fv.connect()                         # the viewer on this machine
    v.show(image, "dark")                    # create or update target "dark"
    v.show({"amp0": a0, "amp1": a1}, "ccd")  # several layers: a mosaic
    for r in v.frame("dark").regions():
        print(r.name, r.bounds)
    arr = v.frame("dark").data()             # numpy array back
    r = v.frame("dark").add_roi(10, 40, 20, 50)   # an ROI over pixels x 10..40, y 20..50
    r.stats().mean, r.data(), r.pixels
    v.frame("dark").set_view(center=(100, 200), zoom=4)   # pan and zoom the window
    v.frame("cube").data(plane=3)            # one plane of a cube
    h = v.histogram(source="roi1", bins=200)  # the Histogram panel's data
    t = v.table(["RA", "DEC"], stop=1000)    # columns of the table in the Table panel
"""

from .arrays import Layer, translation
from .client import (
    Event,
    FVoyagerError,
    Histogram,
    PluginInfo,
    Region,
    Roi,
    RoiStats,
    Overscan,
    OverscanLayer,
    Spectrum,
    Table,
    TableColumn,
    Target,
    TargetInfo,
    View,
    Viewer,
    connect,
)
from .connection import ConnectionInfo, list_viewers, runtime_dir

__version__ = "0.1.0"

__all__ = [
    "ConnectionInfo",
    "Event",
    "FVoyagerError",
    "Histogram",
    "Layer",
    "PluginInfo",
    "Region",
    "Roi",
    "RoiStats",
    "Overscan",
    "OverscanLayer",
    "Spectrum",
    "Table",
    "TableColumn",
    "Target",
    "TargetInfo",
    "View",
    "Viewer",
    "connect",
    "list_viewers",
    "runtime_dir",
    "translation",
]
