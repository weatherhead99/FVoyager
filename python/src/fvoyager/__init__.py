"""Python client for the FVoyager image viewer.

The quick interface, for a console (see fvoyager.quick):

    import fvoyager as fv
    fv.show(a)                               # into the viewer (start=True starts one)
    a2 = fv.get()                            # what the current view shows, as numpy
    fv.open("/data/flat1.fits"); fv.header()["EXPTIME"]; fv.levels("zscale")

The full interface, through a Viewer object:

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
    t = v.frame("ccd")
    t.set_trims([("only", "DATASEC")])       # show only the data section of each layer
    t.orient("flip_h", ["amp1"])             # mirror a layer left-right
    t.set_world(fv.LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm"))   # focal plane in mm
    h = v.histogram(source="roi1", bins=200)  # the Histogram panel's data
    t = v.table(["RA", "DEC"], stop=1000)    # columns of the table in the Table panel

On a fvoyager-server, pixels stay where they are and the server computes:

    s = fv.connect(ssh="me@cluster")         # a server (or viewer) on another host
    s.list_files("/data/night1")             # browse its --root directories
    t = s.open_file("/data/night1/ztf.fits") # a target, pixels left on the server
    t.geometry().layer().levels              # pyramid level sizes
    overview = t.pyramid_level(4)            # a downsampled image of it
    t.histogram(bins="fd"), t.area_stats((0, 99, 0, 99))
    t.profile((0, 0), (500, 300)), t.raster((0, 255, 0, 255)).data
"""

from .arrays import Layer, translation
from .client import (
    Autocorrelation,
    Event,
    FileEntry,
    FileList,
    FitModel,
    FitParameter,
    FrameSettings,
    FVoyagerError,
    Geometry,
    HduInfo,
    HduList,
    Histogram,
    HistogramFit,
    LayerGeometry,
    LinearWorld,
    MathCheck,
    MathWarning,
    Overscan,
    OverscanLayer,
    PluginInfo,
    PowerSpectrum,
    Profile,
    Raster,
    Region,
    RegionFileWarning,
    Roi,
    RoiStats,
    Spectrum,
    Table,
    TableColumn,
    Target,
    TargetInfo,
    View,
    Viewer,
    WindowView,
    WindowViews,
    World,
    WorldAxis,
    WorldSettings,
    level_sizes,
)
from .connection import ConnectionInfo, list_viewers, runtime_dir
from .quick import (
    Header,
    close,
    connect,
    get,
    header,
    levels,
    open,  # noqa: F401 - fv.open(); not in __all__, so that "import *" leaves the builtin
    roi,
    rois,
    show,
    start,
    targets,
    use,
    viewer,
)

try:  # written by setuptools-scm at install time, from git tags
    from ._version import version as __version__
except ImportError:  # pragma: no cover - running from a bare source tree
    try:
        from importlib.metadata import version as _version

        __version__ = _version("fvoyager")
    except Exception:
        __version__ = "0.0.0"

__all__ = [
    "Autocorrelation",
    "ConnectionInfo",
    "Event",
    "FileEntry",
    "FileList",
    "FVoyagerError",
    "RegionFileWarning",
    "MathWarning",
    "MathCheck",
    "FrameSettings",
    "Geometry",
    "HduInfo",
    "HduList",
    "FitModel",
    "FitParameter",
    "Histogram",
    "HistogramFit",
    "Layer",
    "LayerGeometry",
    "LinearWorld",
    "PluginInfo",
    "PowerSpectrum",
    "Profile",
    "Raster",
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
    "WindowView",
    "WindowViews",
    "World",
    "WorldAxis",
    "WorldSettings",
    "connect",
    "level_sizes",
    "list_viewers",
    "runtime_dir",
    "translation",
    # the quick interface (fv.open too, left out here so that
    # `from fvoyager import *` keeps the builtin open)
    "Header",
    "close",
    "get",
    "header",
    "levels",
    "roi",
    "rois",
    "show",
    "start",
    "targets",
    "use",
    "viewer",
]
