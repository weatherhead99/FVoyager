"""ZeroMQ client of a running FVoyager viewer (docs/DESIGN.md §8, §9)."""

from __future__ import annotations

import dataclasses
import itertools
import json
import math
import threading
import time
import traceback
import warnings
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Dict, List, Mapping, Optional, Sequence, Tuple, Union

import numpy as np
import zmq

from . import arrays
from ._proto import fvoyager_pb2 as pb
from .arrays import Layer, MetadataLike, PixelRect, Transform
from .connection import PROTOCOL_VERSION, ConnectionInfo, choose_viewer, list_viewers

__all__ = [
    "FVoyagerError",
    "Region",
    "Roi",
    "RoiStats",
    "TargetInfo",
    "View",
    "Event",
    "LinearWorld",
    "WorldSettings",
    "WorldAxis",
    "World",
    "FrameSettings",
    "Histogram",
    "HistogramFit",
    "FitModel",
    "FitParameter",
    "PluginInfo",
    "Table",
    "TableColumn",
    "Geometry",
    "LayerGeometry",
    "Profile",
    "Raster",
    "FileEntry",
    "FileList",
    "HduInfo",
    "HduList",
    "level_sizes",
    "Viewer",
    "Target",
    "connect",
]

_ERROR_NAMES = {
    pb.Error.INTERNAL: "internal",
    pb.Error.UNAUTHORIZED: "unauthorized",
    pb.Error.BAD_REQUEST: "bad_request",
    pb.Error.NOT_FOUND: "not_found",
    pb.Error.UNSUPPORTED: "unsupported",
}

_EVENT_KINDS = {
    pb.TargetChanged.UPDATED: "updated",
    pb.TargetChanged.ADDED: "added",
    pb.TargetChanged.REMOVED: "removed",
    pb.TargetChanged.DISPLAYED: "displayed",
    pb.TargetChanged.SETTINGS: "settings",
}


class FVoyagerError(Exception):
    """An error reported by the viewer. `code` is e.g. "not_found"."""

    def __init__(self, code: str, message: str):
        super().__init__(f"{message} ({code})")
        self.code = code
        self.message = message


class RegionFileWarning(UserWarning):
    """Lines of a ds9 region file that load_regions() skipped, or regions
    save_regions() left out."""


class MathWarning(UserWarning):
    """What Viewer.math() noted, e.g. layers left out of the result because
    an input lacks them."""


_LINE_STYLES = {"": "", "default": "", "solid": "solid", "dashed": "dashed", "dash": "dashed",
                "dotted": "dotted", "dot": "dotted", "dash-dot": "dash-dot", "dashdot": "dash-dot"}


def _line_style(name: str) -> str:
    """The protocol's name for a line style; ValueError if unknown."""
    key = (name or "").strip().lower().replace("_", "-").replace(" ", "-")
    if key not in _LINE_STYLES:
        raise ValueError(f"line_style must be solid, dashed, dotted or dash-dot, not {name!r}")
    return _LINE_STYLES[key]


@dataclass
class Region:
    """A region in frame coordinates (pixel centres at integers, so pixel
    (i, j) covers [i - 0.5, i + 0.5] x [j - 0.5, j + 0.5]).

    `shape` is one of ds9's: "rectangle" (x_min..y_max, turned by `angle`
    degrees about its centre), "circle", "ellipse", "polygon", "point",
    "line", "text" or "vector"; make them with the class methods (box,
    circle, ellipse, polygon, point, line, text, vector). An unrotated
    rectangle, a circle or an ellipse can be an ROI; the other shapes are
    drawn and listed, not measured. A pixel is inside a region when its
    centre is (see `contains`). For shapes other than a rectangle
    x_min..y_max are the bounding box, as the viewer reports it. `cx`, `cy`
    are a centre, anchor or start; `rx`, `ry` a radius, semi-axes or length;
    `points` a polygon's vertices or a line's ends;
    `marker` and `marker_size` a point's look (screen pixels) or a text's
    font size (points, 0 = default); a text region writes its `name`.

    Style: `color` of the outline; `line_style` "solid", "dashed",
    "dotted" or "dash-dot" ("" = default: dashed if `dashed`, which marks a
    region in another coordinate frame, else solid); `line_width` in screen
    pixels (0 = default); `fill` (r, g, b, a) shades the inside, `a` being
    the opacity (None = no fill). Updating an ROI keeps its line style,
    width and fill where these are left at their defaults; to remove a fill,
    give one with a = 0."""

    name: str
    x_min: float
    x_max: float
    y_min: float
    y_max: float
    source: str = "remote"
    description: str = ""
    layer: str = ""
    color: Tuple[int, int, int, int] = (0, 255, 0, 255)
    visible: bool = True
    dashed: bool = False
    line_style: str = ""
    line_width: float = 0.0
    fill: Optional[Tuple[int, int, int, int]] = None
    shape: str = "rectangle"
    cx: float = 0.0
    cy: float = 0.0
    rx: float = 0.0
    ry: float = 0.0
    angle: float = 0.0
    points: List[Tuple[float, float]] = field(default_factory=list)
    marker: str = "circle"
    marker_size: float = 0.0
    arrow_start: bool = False
    arrow_end: bool = False

    _SHAPES = ("rectangle", "circle", "ellipse", "polygon", "point", "line", "text", "vector")
    _MARKERS = ("circle", "box", "diamond", "cross", "x", "arrow", "boxcircle")

    @classmethod
    def _shaped(cls, shape: str, name: str, outline: Sequence[Tuple[float, float]], **kwargs: Any) -> "Region":
        """A region of `shape` whose bounds enclose `outline`."""
        xs = [float(p[0]) for p in outline]
        ys = [float(p[1]) for p in outline]
        return cls(name, min(xs), max(xs), min(ys), max(ys), shape=shape, **kwargs)

    @classmethod
    def box(cls, name: str, cx: float, cy: float, width: float, height: float, angle: float = 0.0,
            **kwargs: Any) -> "Region":
        """ds9's box: centre, full width and height, turned by `angle` degrees."""
        w, h = abs(width) / 2, abs(height) / 2
        return cls(name, cx - w, cx + w, cy - h, cy + h, cx=cx, cy=cy, angle=angle, **kwargs)

    @classmethod
    def circle(cls, name: str, cx: float, cy: float, radius: float, **kwargs: Any) -> "Region":
        r = abs(radius)
        return cls._shaped("circle", name, [(cx - r, cy - r), (cx + r, cy + r)], cx=cx, cy=cy, rx=r, ry=r, **kwargs)

    @classmethod
    def ellipse(cls, name: str, cx: float, cy: float, rx: float, ry: float, angle: float = 0.0,
                **kwargs: Any) -> "Region":
        """Semi-axes `rx` along `angle` (degrees from +x) and `ry` across it."""
        t = math.radians(angle)
        hx = math.hypot(rx * math.cos(t), ry * math.sin(t))
        hy = math.hypot(rx * math.sin(t), ry * math.cos(t))
        return cls._shaped("ellipse", name, [(cx - hx, cy - hy), (cx + hx, cy + hy)], cx=cx, cy=cy,
                           rx=abs(rx), ry=abs(ry), angle=angle, **kwargs)

    @classmethod
    def polygon(cls, name: str, points: Sequence[Tuple[float, float]], **kwargs: Any) -> "Region":
        pts = [(float(x), float(y)) for x, y in points]
        if len(pts) < 3:
            raise ValueError("a polygon needs at least 3 points")
        return cls._shaped("polygon", name, pts, points=pts, **kwargs)

    @classmethod
    def point(cls, name: str, x: float, y: float, marker: str = "circle", size: float = 11.0,
              **kwargs: Any) -> "Region":
        """A marker `size` screen pixels across: circle, box, diamond, cross, x,
        arrow or boxcircle."""
        if marker not in cls._MARKERS:
            raise ValueError(f"marker must be one of {', '.join(cls._MARKERS)}, not {marker!r}")
        return cls._shaped("point", name, [(x, y)], cx=x, cy=y, marker=marker, marker_size=size, **kwargs)

    @classmethod
    def line(cls, name: str, x0: float, y0: float, x1: float, y1: float, arrow_start: bool = False,
             arrow_end: bool = False, **kwargs: Any) -> "Region":
        pts = [(float(x0), float(y0)), (float(x1), float(y1))]
        return cls._shaped("line", name, pts, points=pts, arrow_start=arrow_start, arrow_end=arrow_end, **kwargs)

    @classmethod
    def text(cls, text: str, x: float, y: float, angle: float = 0.0, size: float = 0.0, **kwargs: Any) -> "Region":
        """`text` written at (x, y), turned by `angle` degrees; `size` in points
        (0 = the viewer's default). The text is the region's name."""
        return cls._shaped("text", text, [(x, y)], cx=x, cy=y, angle=angle, marker_size=size, **kwargs)

    @classmethod
    def vector(cls, name: str, x: float, y: float, length: float, angle: float, arrow: bool = True,
               **kwargs: Any) -> "Region":
        """From (x, y), `length` long towards `angle` degrees from +x, with an
        arrowhead at the end (e.g. to point at a hot column or a ghost)."""
        t = math.radians(angle)
        end = (x + abs(length) * math.cos(t), y + abs(length) * math.sin(t))
        return cls._shaped("vector", name, [(x, y), end], cx=x, cy=y, rx=abs(length), angle=angle,
                           arrow_end=arrow, **kwargs)

    @property
    def bounds(self) -> Tuple[float, float, float, float]:
        return (self.x_min, self.x_max, self.y_min, self.y_max)

    @property
    def size(self) -> Tuple[float, float]:
        """(width, height): a rectangle ROI's in whole pixels (its edges are
        snapped to pixels); other shapes' bounding box."""
        return (self.x_max - self.x_min, self.y_max - self.y_min)

    @property
    def center(self) -> Tuple[float, float]:
        return (0.5 * (self.x_min + self.x_max), 0.5 * (self.y_min + self.y_max))

    @property
    def pixels(self) -> Tuple[int, int, int, int]:
        """Whole pixels covered: (x0, x1, y0, y1), inclusive. For a circle,
        ellipse or polygon, the range of the pixels whose centres are inside
        (the bounding box's, if none are)."""
        box = (
            int(np.ceil(self.x_min + 0.5 - 1e-9)),
            int(np.floor(self.x_max - 0.5 + 1e-9)),
            int(np.ceil(self.y_min + 0.5 - 1e-9)),
            int(np.floor(self.y_max - 0.5 + 1e-9)),
        )
        if self.shape not in ("circle", "ellipse", "polygon") or box[0] > box[1] or box[2] > box[3]:
            return box
        y, x = np.mgrid[box[2]:box[3] + 1, box[0]:box[1] + 1]
        inside = self.contains(x, y)
        if not inside.any():
            return box
        xs, ys = x[inside], y[inside]
        return (int(xs.min()), int(xs.max()), int(ys.min()), int(ys.max()))

    def contains(self, x: Any, y: Any) -> Any:
        """Whether frame points (x, y) are inside: a bool, or a bool array
        for arrays. Rectangles (turned by `angle`), circles, ellipses and
        polygons (even-odd) have an inside; points, lines, texts and
        vectors have none. Edges count as inside."""
        x = np.asarray(x, dtype=float)
        y = np.asarray(y, dtype=float)
        eps = 1e-9
        if self.shape == "rectangle":
            cx, cy = 0.5 * (self.x_min + self.x_max), 0.5 * (self.y_min + self.y_max)
            hw, hh = 0.5 * (self.x_max - self.x_min), 0.5 * (self.y_max - self.y_min)
            t = math.radians(self.angle)
            dx, dy = x - cx, y - cy
            u = math.cos(t) * dx + math.sin(t) * dy
            v = -math.sin(t) * dx + math.cos(t) * dy
            out = (np.abs(u) <= hw + eps) & (np.abs(v) <= hh + eps)
        elif self.shape in ("circle", "ellipse"):
            rx = self.rx
            ry = self.rx if self.shape == "circle" else self.ry
            t = math.radians(self.angle if self.shape == "ellipse" else 0.0)
            dx, dy = x - self.cx, y - self.cy
            u = math.cos(t) * dx + math.sin(t) * dy
            v = -math.sin(t) * dx + math.cos(t) * dy
            if rx > 0 and ry > 0:
                out = (u / rx) ** 2 + (v / ry) ** 2 <= 1.0 + eps
            else:
                out = np.zeros(np.broadcast(x, y).shape, dtype=bool)
        elif self.shape == "polygon" and len(self.points) >= 3:
            out = np.zeros(np.broadcast(x, y).shape, dtype=bool)
            pts = self.points
            for (xa, ya), (xb, yb) in zip(pts, pts[1:] + pts[:1]):
                crosses = (ya > y) != (yb > y)
                with np.errstate(divide="ignore", invalid="ignore"):
                    xi = xa + (y - ya) * (xb - xa) / (yb - ya)
                out ^= crosses & (x < xi)
        else:
            out = np.zeros(np.broadcast(x, y).shape, dtype=bool)
        return bool(out) if out.ndim == 0 else out

    @classmethod
    def from_pixels(cls, name: str, x0: int, x1: int, y0: int, y1: int, **kwargs: Any) -> "Region":
        """Rectangle covering pixels [x0, x1] x [y0, y1] (inclusive)."""
        xa, xb = sorted((x0, x1))
        ya, yb = sorted((y0, y1))
        return cls(name, xa - 0.5, xb + 0.5, ya - 0.5, yb + 0.5, **kwargs)

    def _to_pb(self, out: "pb.Region") -> None:
        r, g, b, a = (int(v) & 0xFF for v in self.color)
        out.name = self.name
        out.source = self.source
        out.description = self.description
        out.layer = self.layer
        out.x_min, out.x_max, out.y_min, out.y_max = self.x_min, self.x_max, self.y_min, self.y_max
        out.rgba = (r << 24) | (g << 16) | (b << 8) | a
        out.visible = self.visible
        out.dashed = self.dashed
        out.line_style = _line_style(self.line_style)
        out.line_width = float(self.line_width)
        if self.fill is not None:
            fr, fg, fb, fa = (int(v) & 0xFF for v in self.fill)
            # A fill with no opacity says "remove it"; 0 itself would mean "keep".
            out.fill_rgba = ((fr << 24) | (fg << 16) | (fb << 8) | fa) or 0x00000100
        if self.shape not in self._SHAPES:
            raise ValueError(f"shape must be one of {', '.join(self._SHAPES)}, not {self.shape!r}")
        out.shape = self.shape
        out.cx, out.cy, out.rx, out.ry = float(self.cx), float(self.cy), float(self.rx), float(self.ry)
        out.angle = float(self.angle)
        for x, y in self.points:
            out.points.extend((float(x), float(y)))
        if self.shape == "point":
            out.marker = self.marker
        out.marker_size = float(self.marker_size)
        out.arrow_start = bool(self.arrow_start)
        out.arrow_end = bool(self.arrow_end)

    @classmethod
    def _from_pb(cls, r: "pb.Region") -> "Region":
        v = r.rgba
        color = ((v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF)
        f = r.fill_rgba
        fill = ((f >> 24) & 0xFF, (f >> 16) & 0xFF, (f >> 8) & 0xFF, f & 0xFF) if f & 0xFF else None
        return cls(
            name=r.name,
            x_min=r.x_min,
            x_max=r.x_max,
            y_min=r.y_min,
            y_max=r.y_max,
            source=r.source,
            description=r.description,
            layer=r.layer,
            color=color,
            visible=r.visible,
            dashed=r.dashed,
            line_style=r.line_style,
            line_width=r.line_width,
            fill=fill,
            shape=r.shape or "rectangle",
            cx=r.cx,
            cy=r.cy,
            rx=r.rx,
            ry=r.ry,
            angle=r.angle,
            points=[(r.points[i], r.points[i + 1]) for i in range(0, len(r.points) - 1, 2)],
            marker=r.marker or "circle",
            marker_size=r.marker_size,
            arrow_start=r.arrow_start,
            arrow_end=r.arrow_end,
        )


@dataclass
class RoiStats:
    """Statistics of the valid pixels (not NaN, Inf or BLANK) inside an ROI on
    one plane, as shown in the viewer's ROI panel. `pixels` counts all pixels
    inside; the rest are NaN when `count` is 0. `std` is the population
    standard deviation (numpy's default, ddof=0); `mad` the median absolute
    deviation from the median, unscaled, and `mad_std` the same times 1.4826,
    a robust estimate of the standard deviation of Gaussian noise (the ROI
    panel's σ MAD). `skew` is the population skewness and `kurtosis` the
    excess kurtosis (0 for Gaussian noise; scipy.stats' defaults); both are
    NaN when every value is the same, or from an older server."""

    pixels: int
    count: int
    sum: float
    mean: float
    median: float
    std: float
    min: float
    max: float
    mad: float
    mad_std: float = math.nan
    skew: float = math.nan
    kurtosis: float = math.nan

    @classmethod
    def _from_pb(cls, s: "pb.RoiStats") -> "RoiStats":
        return cls(int(s.pixels), int(s.count), s.sum, s.mean, s.median, s.stddev, s.min, s.max, s.mad,
                   s.mad * 1.482602218505602,
                   s.skewness if s.HasField("skewness") else math.nan,
                   s.kurtosis if s.HasField("kurtosis") else math.nan)


@dataclass
class WindowView:
    """One of the viewer window's views (Window > New View): its name, the
    target it shows ("" for nothing), whether it is the current one (the
    panels follow it) and whether it is detached into a window of its
    own."""

    name: str
    target: str
    current: bool
    detached: bool


@dataclass
class WindowViews:
    """The viewer window's views and how they are arranged: `arrangement`
    is "tiled" or "tabs", `tiling` (for tiled) "grid", "row" or
    "column"; `locks` what they keep in step (Window > Lock: "pan" is "",
    "pixels" or "world"; "crosshair", "levels", "colors", "plane" and
    "same_target" are True or False); `blinking` whether Blink is stepping through them."""

    views: List[WindowView]
    arrangement: str
    tiling: str
    locks: Dict[str, Any]
    blinking: bool
    blink_interval: float

    @property
    def current(self) -> WindowView:
        return next(v for v in self.views if v.current)

    def __getitem__(self, name: str) -> WindowView:
        for v in self.views:
            if v.name == name:
                return v
        raise KeyError(name)

    def __len__(self) -> int:
        return len(self.views)

    @classmethod
    def _from_reply(cls, r: Any) -> "WindowViews":
        locks = {
            "pan": r.locks.pan,
            "crosshair": r.locks.crosshair,
            "levels": r.locks.levels,
            "colors": r.locks.colors,
            "plane": r.locks.plane,
            "same_target": r.locks.same_target if r.locks.HasField("same_target") else True,
        }
        return cls(
            [WindowView(v.name, v.target, v.current, v.detached) for v in r.views],
            r.arrangement,
            r.tiling,
            locks,
            r.blinking,
            r.blink_interval,
        )


@dataclass
class View:
    """The viewer's view of a target. Coordinates are 0-based pixel indices
    with y = 0 the bottom row (pixel centres at integers). `zoom` is screen
    pixels per image pixel. When the target is not on screen (`shown` is
    False), this is the view kept for when it is shown: NaN zoom means it
    will be fitted, and `bounds` are NaN.

    `keep_view` is the viewer's View ▸ Keep View: when on, moving to another
    target carries the window's `keep_parts` over, so settings sent to a
    target not on screen give way to the window's when it is shown.
    `keep_parts` lists the checked parts ("view", "plane", "levels",
    "stretch_color", "layers", "trims", "orientation", "world") whether or
    not Keep View is on; a headless server reports it off with none."""

    target: str
    shown: bool
    center: Tuple[float, float]
    zoom: float
    bounds: Tuple[float, float, float, float]  # (x_min, x_max, y_min, y_max): visible pixel edges
    plane: int
    planes: int
    keep_view: bool = False
    keep_parts: Tuple[str, ...] = ()

    @classmethod
    def _from_pb(cls, v: "pb.ViewReply") -> "View":
        return cls(
            v.target,
            v.shown,
            (v.center_x, v.center_y),
            v.zoom,
            (v.x_min, v.x_max, v.y_min, v.y_max),
            int(v.plane),
            int(v.planes),
            v.keep_view,
            tuple(v.keep_parts),
        )


@dataclass
class Histogram:
    """The histogram plotted in the viewer's Histogram panel (plugin
    "histogram", Viewer.histogram()), or computed by a server for a target
    (Target.histogram(): `source` is "image" or "area"). `counts[i]` is the
    number of values in [edges[i], edges[i+1]) (the last bin includes its
    upper edge); with `cumulative`, the running total including `below`."""

    edges: np.ndarray
    counts: np.ndarray
    source: str          # "image", "view" or "roi:<name>"
    target: str          # what the window shows
    plane: int
    low: float
    high: float
    range: str           # "data", "levels" or "manual"
    log: bool            # the plot's count axis (the counts are not logged)
    cumulative: bool
    below: int           # values < low
    above: int           # values > high
    total: int           # all values counted, below and above included
    error: str = ""      # why it is empty, e.g. no ROI of that name
    bin_rule: str = ""   # how the bins were chosen (see Viewer.histogram)
    bin_width: float = float("nan")
    widened: bool = False  # integer/width bins merged to stay within 100000 bins
    entropy_m: float = float("nan")  # M of the "entropy" rule (set even when another rule is used)
    fit: Optional["HistogramFit"] = None  # the fit shown on the panel, if any
    fit_error: str = ""  # why the fit shown failed, e.g. no bins in the range
    density: bool = False  # the panel plots densities (`counts` are counts all the same)

    @property
    def densities(self) -> np.ndarray:
        """The counts as fractions of `total` per unit of value, to compare
        histograms of different numbers of pixels or bin widths; with
        `cumulative`, the fractions."""
        if self.cumulative:
            return self.counts / max(self.total, 1)
        return self.counts / (max(self.total, 1) * np.diff(self.edges))

    @property
    def centers(self) -> np.ndarray:
        return 0.5 * (self.edges[:-1] + self.edges[1:])


def _number(value: Any) -> float:
    """A JSON number, NaN for null (JSON has no NaN)."""
    return float("nan") if value is None else float(value)


@dataclass
class HistogramFit:
    """A model fitted to the Histogram panel's bins (Viewer.histogram(fit=...)).
    Values, errors (1 sigma; 0 when fixed, NaN when not known) and start
    values are by parameter name; ``fit["sigma"]`` is the value. `x`, `y`
    are the fitted curve as counts per bin, across the range."""

    model: str
    names: List[str]
    values: Dict[str, float]
    errors: Dict[str, float]
    fixed: Dict[str, bool]
    start: Dict[str, float]
    derived: Dict[str, float]  # e.g. {"FWHM": 9.7}
    statistic: str             # "poisson" (deviance) or "least_squares" (chi^2)
    statistic_value: float
    ndf: int                   # bins in range minus free parameters
    bins: int                  # bins in range
    low: float                 # the range fitted
    high: float
    iterations: int
    converged: bool
    message: str = ""          # why it did not converge
    covariance: np.ndarray = field(default_factory=lambda: np.empty((0, 0)))  # in `names` order
    x: np.ndarray = field(default_factory=lambda: np.empty(0))
    y: np.ndarray = field(default_factory=lambda: np.empty(0))

    def __getitem__(self, name: str) -> float:
        return self.values[name]

    @property
    def reduced(self) -> float:
        """The statistic per degree of freedom (near 1 for a good fit)."""
        return self.statistic_value / self.ndf if self.ndf > 0 else float("nan")

    @classmethod
    def _from_reply(cls, fit: Dict[str, Any], data: Dict[str, np.ndarray]) -> "HistogramFit":
        names = list(fit.get("names", []))
        covariance = data.get("fit_covariance", np.empty(0))
        n = len(names)
        covariance = covariance.reshape(n, n) if covariance.size == n * n and n else np.empty((0, 0))
        return cls(
            model=fit["model"],
            names=names,
            values={k: _number(v) for k, v in fit.get("values", {}).items()},
            errors={k: _number(v) for k, v in fit.get("errors", {}).items()},
            fixed={k: bool(v) for k, v in fit.get("fixed", {}).items()},
            start={k: _number(v) for k, v in fit.get("start", {}).items()},
            derived={k: _number(v) for k, v in fit.get("derived", {}).items()},
            statistic=fit.get("statistic", ""),
            statistic_value=_number(fit.get("statistic_value")),
            ndf=int(fit.get("ndf", 0)),
            bins=int(fit.get("bins", 0)),
            low=_number(fit.get("low")),
            high=_number(fit.get("high")),
            iterations=int(fit.get("iterations", 0)),
            converged=bool(fit.get("converged", False)),
            message=fit.get("message", ""),
            covariance=covariance,
            x=data.get("fit_x", np.empty(0)),
            y=data.get("fit_y", np.empty(0)),
        )


@dataclass
class FitParameter:
    """One parameter of a fit model (Viewer.fit_models())."""

    name: str                # e.g. "sigma", as used in params=
    label: str               # e.g. "σ"
    unit: str                # "counts", "data", "per_data", "per_data2" or "none"
    description: str
    lower: Optional[float]   # the model's own bounds
    upper: Optional[float]


@dataclass
class FitModel:
    """A model the Histogram panel can fit (Viewer.fit_models())."""

    id: str                  # e.g. "gauss", as used in fit=
    name: str
    description: str
    parameters: List[FitParameter]


@dataclass
class OverscanLayer:
    """One layer's overscan correction (see Viewer.overscan()). Pixel
    rectangles are (x0, x1, y0, y1), 0-based and inclusive, in the layer's
    own pixels."""

    name: str
    region: str             # e.g. "BIASSEC [1025:1088,1:800]" or "ROI roi1"
    corrected: bool         # False: left as it is (see `error`)
    error: str
    image: np.ndarray       # the corrected plane, (rows, columns); float32 or float64
    per_row: bool = True    # the model varies along y (one value per row), else along x
    overscan: Tuple[int, int, int, int] = (0, -1, 0, -1)
    used: Tuple[int, int, int, int] = (0, -1, 0, -1)   # after skipping next to the data
    pixels: int = 0         # valid overscan pixels used
    level: float = float("nan")   # mean value subtracted over the overscan's lines
    rms: float = float("nan")     # of measured - model over the lines kept
    coefficients: np.ndarray = field(default_factory=lambda: np.empty(0))   # Chebyshev, polynomial method
    domain: Tuple[float, float] = (0.0, 0.0)   # line indices mapped to -1 and +1
    lines: np.ndarray = field(default_factory=lambda: np.empty(0))      # overscan rows (or columns)
    measured: np.ndarray = field(default_factory=lambda: np.empty(0))   # statistic per line
    rejected: np.ndarray = field(default_factory=lambda: np.empty(0, dtype=bool))
    model: np.ndarray = field(default_factory=lambda: np.empty(0))      # subtracted, per image row (or column)

    def bias(self) -> np.ndarray:
        """The value subtracted at every pixel, shaped like `image`."""
        rows, cols = self.image.shape
        return np.broadcast_to(self.model[:, None] if self.per_row else self.model[None, :], (rows, cols))


@dataclass
class Overscan:
    """Overscan (bias) subtraction from the viewer's Overscan panel
    (plugin "overscan"): one entry per layer of the image shown."""

    layers: List[OverscanLayer]
    region: str             # the setting: "auto", "header:<KEYWORD>", "region:<name>" or "roi:<name>"
    region_used: str        # "auto" resolved, e.g. "header:BIASSEC"
    method: str             # "constant", "line" or "polynomial"
    statistic: str          # "median" or "mean"
    axis: str               # "auto", "rows" or "columns"
    skip: int
    order: int
    clip_sigma: float
    title: str
    plane: int
    target: str             # the viewer target holding the corrected image
    error: str = ""

    @property
    def image(self) -> np.ndarray:
        """The corrected image of a single-layer frame."""
        if len(self.layers) != 1:
            raise ValueError(f"{len(self.layers)} layers: use layers[i].image")
        return self.layers[0].image

    @classmethod
    def _from_reply(cls, result: Dict[str, Any], data: Dict[str, np.ndarray]) -> "Overscan":
        def rect(v: Any) -> Tuple[int, int, int, int]:
            return tuple(int(x) for x in v) if v else (0, -1, 0, -1)  # type: ignore[return-value]

        layers = []
        for i, l in enumerate(result.get("layers", [])):
            n = f"/{i}"
            lines = data.get("lines" + n, np.empty(0))
            ok = bool(l.get("corrected", False))
            layers.append(
                OverscanLayer(
                    name=l.get("name", ""),
                    region=l.get("region", ""),
                    corrected=ok,
                    error=l.get("error", ""),
                    image=data.get("corrected" + n, np.empty((0, 0))),
                    per_row=bool(l.get("per_row", True)),
                    overscan=rect(l.get("overscan")),
                    used=rect(l.get("used")),
                    pixels=int(l.get("pixels", 0)),
                    level=float(l.get("level", float("nan"))),
                    rms=float(l.get("rms", float("nan"))),
                    coefficients=np.asarray(l.get("coefficients", []), dtype=float),
                    domain=tuple(l.get("domain", (0.0, 0.0))),  # type: ignore[arg-type]
                    lines=lines,
                    measured=data.get("measured" + n, np.empty(0)),
                    rejected=np.asarray(data.get("rejected" + n, np.empty(0))).astype(bool)[: len(lines)],
                    model=data.get("model" + n, np.empty(0)),
                )
            )
        return cls(
            layers=layers,
            region=result.get("region", ""),
            region_used=result.get("region_used", ""),
            method=result.get("method", ""),
            statistic=result.get("statistic", ""),
            axis=result.get("axis", ""),
            skip=int(result.get("skip", 0)),
            order=int(result.get("order", 0)),
            clip_sigma=float(result.get("clip_sigma", 0.0)),
            title=result.get("title", ""),
            plane=int(result.get("plane", 0)),
            target=result.get("target", ""),
            error=result.get("error", ""),
        )


@dataclass
class Spectrum:
    """A Fourier transform from the viewer's FFT panel (plugin "fft"):
    unnormalised, with zero frequency at index n // 2 of each axis.

    2-D (`kind == "2d"`, the image, the visible area or an ROI): `values`
    has shape (rows, columns) and `fx`, `fy` are the frequencies of its
    columns and rows in cycles per image pixel. The transformed area starts
    at frame pixel (x0, y0); `valid` of its pixels had data (the rest were
    filled with the mean). The panel's results are also viewer targets
    (`targets`).

    1-D (`kind == "1d"`, a cut line or the histogram): `frequency` is in
    cycles per unit of the series' x axis (`x_label`), whose samples are
    `spacing` apart."""

    values: np.ndarray   # complex
    source: str
    title: str
    kind: str            # "2d" or "1d"
    form: str            # the panel's display: "polar" or "cartesian"
    window: str          # "none", "hann" or "hamming"
    subtract_mean: bool
    error: str = ""
    fx: np.ndarray = field(default_factory=lambda: np.empty(0))
    fy: np.ndarray = field(default_factory=lambda: np.empty(0))
    x0: int = 0
    y0: int = 0
    valid: int = 0
    targets: List[str] = field(default_factory=list)
    frequency: np.ndarray = field(default_factory=lambda: np.empty(0))
    spacing: float = float("nan")
    x_label: str = ""

    @property
    def real(self) -> np.ndarray:
        return self.values.real

    @property
    def imag(self) -> np.ndarray:
        return self.values.imag

    @property
    def magnitude(self) -> np.ndarray:
        return np.abs(self.values)

    @property
    def phase(self) -> np.ndarray:
        return np.angle(self.values)


@dataclass
class PowerSpectrum:
    """A power spectral density (Viewer.psd(), Target.psd()): two-sided, in
    data units² per unit of frequency, zero frequency at index n // 2 of each
    axis. Its sum times the frequency step is the variance.

    2-D (`kind == "2d"`): `density` has shape (rows, columns); `fx`, `fy` are
    the frequencies of its columns and rows in cycles per pixel. The
    segments cover `area` (rows, columns) pixels from frame pixel (x0, y0),
    `valid` of them with data.

    1-D (`kind == "1d"`): `frequency` is in cycles per unit of the series' x
    axis (`x_label`), whose samples are `spacing` apart.

    `segments` spectra were averaged (1 for a plain periodogram)."""

    density: np.ndarray
    kind: str            # "2d" or "1d"
    method: str          # "periodogram" or "welch"
    average: str         # of the segments: "mean" or "median"
    segments: int
    overlap: float       # of neighbouring segments, 0 to 1
    window: str          # the one used
    subtract_mean: bool
    source: str = ""
    title: str = ""
    error: str = ""
    fx: np.ndarray = field(default_factory=lambda: np.empty(0))
    fy: np.ndarray = field(default_factory=lambda: np.empty(0))
    x0: int = 0
    y0: int = 0
    valid: int = 0
    area: Tuple[int, ...] = ()
    targets: List[str] = field(default_factory=list)
    frequency: np.ndarray = field(default_factory=lambda: np.empty(0))
    spacing: float = 1.0
    x_label: str = ""

    @property
    def variance(self) -> float:
        """The integral over all frequencies."""
        return float(self.density.sum() / (self.density.size * self.spacing)) if self.density.size else float("nan")


@dataclass
class Autocorrelation:
    """An autocorrelation (Viewer.autocorrelation(),
    Target.autocorrelation()) against lag, lag 0 at index n // 2 of each axis.
    `covariance` is in data units², the variance at lag 0; `correlation` is
    that divided by the variance. Each value is the mean over the pairs of
    samples that far apart, up to half a segment (NaN if none has data).

    2-D: `covariance` has shape (rows, columns); `lag_x`, `lag_y` are the
    lags of its columns and rows in pixels. 1-D: `lag`, in units of the
    series' x axis. The other fields are as in PowerSpectrum."""

    covariance: np.ndarray
    kind: str
    method: str
    average: str
    segments: int
    overlap: float
    window: str
    subtract_mean: bool
    source: str = ""
    title: str = ""
    error: str = ""
    lag_x: np.ndarray = field(default_factory=lambda: np.empty(0))
    lag_y: np.ndarray = field(default_factory=lambda: np.empty(0))
    x0: int = 0
    y0: int = 0
    valid: int = 0
    area: Tuple[int, ...] = ()
    targets: List[str] = field(default_factory=list)
    lag: np.ndarray = field(default_factory=lambda: np.empty(0))
    spacing: float = 1.0
    x_label: str = ""

    @property
    def variance(self) -> float:
        """The autocovariance at lag 0."""
        if not self.covariance.size:
            return float("nan")
        return float(self.covariance[tuple(n // 2 for n in self.covariance.shape)])

    @property
    def correlation(self) -> np.ndarray:
        return self.covariance / self.variance


@dataclass
class TableColumn:
    """A column of a table in a file the viewer shows. `shape` is the shape
    of each cell (numpy order; () for one value per row); `dtype` the type
    stored in the file (values arrive as int64, uint64, float64,
    complex128, bool or str)."""

    name: str
    unit: str = ""
    type: str = "float"      # "bool", "int", "uint", "float", "complex", "string" or "other" (not readable)
    dtype: str = ""          # e.g. "int16", "float32", "string[12]", "bit"
    shape: Tuple[int, ...] = ()
    variable_length: bool = False
    description: str = ""    # e.g. FITS TFORM/TDISP/TCOMM, HDF5 type
    null: Optional[int] = None   # FITS TNULLn


_TABLE_DTYPES = {"bool": np.bool_, "int": np.int64, "uint": np.uint64, "float": np.float64, "complex": np.complex128}


def _table_cell(values: Sequence[Any], dtype: Any) -> np.ndarray:
    """A variable-length cell; nulls (None) become NaN in a float array."""
    if any(v is None for v in values):
        return np.array([np.nan if v is None else v for v in values], dtype=np.float64)
    return np.array(values, dtype=dtype)


@dataclass
class Table:
    """A table of the file the viewer shows (plugin "table"): a FITS ASCII or
    binary table HDU or an HDF5 compound dataset. `rows` counts the whole
    table; `data` holds the columns read (rows start..stop-1, 0-based):
    numpy arrays of shape `(rows, *column.shape)` - masked arrays where the
    file marks nulls - and, for variable-length columns, lists of arrays.
    `first_row_number` is the number the viewer shows for row 0 (1 for
    FITS)."""

    title: str
    file: str
    entry: int
    entry_name: str
    rows: int
    first_row_number: int
    columns: List[TableColumn]
    start: int = 0
    stop: int = 0
    data: Dict[str, Any] = field(default_factory=dict)
    skipped: List[str] = field(default_factory=list)   # requested columns that cannot be read

    def __getitem__(self, name: str) -> Any:
        return self.data[name]

    def __len__(self) -> int:
        return self.stop - self.start

    @property
    def names(self) -> List[str]:
        """All column names (data may hold fewer)."""
        return [c.name for c in self.columns]

    def column(self, name: str) -> TableColumn:
        for c in self.columns:
            if c.name == name:
                return c
        raise KeyError(name)

    @classmethod
    def _from_reply(cls, result: Dict[str, Any], arrays_: Mapping[str, np.ndarray]) -> "Table":
        columns = [
            TableColumn(
                name=c["name"],
                unit=c.get("unit", ""),
                type=c.get("type", "float"),
                dtype=c.get("dtype", ""),
                shape=tuple(int(n) for n in c.get("shape", [])),
                variable_length=bool(c.get("variable_length", False)),
                description=c.get("description", ""),
                null=c.get("null"),
            )
            for c in result.get("columns", [])
        ]
        table = cls(
            title=result.get("title", ""),
            file=result.get("file", ""),
            entry=int(result.get("entry", -1)),
            entry_name=result.get("entry_name", ""),
            rows=int(result.get("rows", 0)),
            first_row_number=int(result.get("first_row_number", 0)),
            columns=columns,
            start=int(result.get("start", 0)),
            stop=int(result.get("stop", 0)),
            skipped=list(result.get("skipped", [])),
        )
        info = {c.name: c for c in columns}
        n = table.stop - table.start
        strings, lists, masked = result.get("strings", {}), result.get("lists", {}), set(result.get("masked", []))
        for name in result.get("names", []):
            c = info[name]
            if c.variable_length:
                cells = strings.get(name) if c.type == "string" else lists.get(name, [])
                if c.type == "complex":
                    table.data[name] = [np.array([complex(*v) for v in cell], dtype=np.complex128) for cell in cells]
                elif c.type == "string":
                    table.data[name] = list(cells)
                else:
                    table.data[name] = [_table_cell(cell, _TABLE_DTYPES.get(c.type, np.float64)) for cell in cells]
            elif c.type == "string":
                table.data[name] = np.array(strings.get(name, []), dtype=str).reshape((n,) + c.shape)
            elif name in arrays_:
                a = np.asarray(arrays_[name]).reshape((n,) + c.shape)
                if name in masked:
                    a = np.ma.masked_array(a, mask=np.asarray(arrays_["mask/" + name]).reshape(a.shape))
                table.data[name] = a
            else:   # no rows: the viewer sends no array
                table.data[name] = np.empty((n,) + c.shape, dtype=_TABLE_DTYPES.get(c.type, np.float64))
        return table


@dataclass
class PluginInfo:
    id: str
    name: str
    methods: List[str]


@dataclass
class TargetInfo:
    """`source` is "remote" (shown from a script), "file:<path>" (a file
    opened in the viewer or with Viewer.open_file()) or "math:<expression>"
    (computed by Image Math); for a file, `hdu` is the entry shown (None:
    several as one frame).
    `world_source` says where its world coordinates come from: "manual",
    "profile", "header" or "" (none)."""

    name: str
    layers: List[str] = field(default_factory=list)
    layout: str = ""
    displayed: bool = False
    source: str = ""
    hdu: Optional[int] = None
    world_source: str = ""

    @classmethod
    def _from_pb(cls, t: "pb.TargetInfo") -> "TargetInfo":
        hdu = int(t.hdu) if t.HasField("hdu") else None
        return cls(t.name, list(t.layers), t.layout, t.displayed, t.source, hdu, t.world_source)


@dataclass
class Event:
    """`kind` is "added", "updated", "removed", "displayed", "settings" (a
    target's trims, turns or world settings changed; target events) or
    "regions" (regions changed). `view`: for "displayed" in a viewer, the
    name of the view that now shows the target (the current view)."""

    kind: str
    target: str
    view: str = ""


# --- trims, turns and world settings (docs/DESIGN.md §8, Target settings) -----

# A layer's turn is the linear part ((a, b), (c, d)) of x' = a x + b y,
# y' = c x + d y in frame coordinates (y up): flips and quarter turns only.
Turn = Tuple[Tuple[int, int], Tuple[int, int]]

_IDENTITY: Turn = ((1, 0), (0, 1))
_STEPS: Dict[str, Turn] = {
    "flip_h": ((-1, 0), (0, 1)),   # mirror left-right
    "flip_v": ((1, 0), (0, -1)),   # mirror top-bottom
    "left": ((0, -1), (1, 0)),     # a quarter turn anticlockwise
    "right": ((0, 1), (-1, 0)),    # a quarter turn clockwise
}
_TRIM_MODES = {"only": pb.Trim.SHOW_ONLY, "without": pb.Trim.REMOVE}
_TRIM_NAMES = {v: k for k, v in _TRIM_MODES.items()}


def _turn(value: Union[str, Sequence[Sequence[int]]]) -> Turn:
    if isinstance(value, str):
        try:
            return _STEPS[value]
        except KeyError:
            raise ValueError(f"unknown turn {value!r}: use one of {', '.join(_STEPS)}") from None
    (a, b), (c, d) = value
    return ((int(a), int(b)), (int(c), int(d)))


def _compose(m: Turn, n: Turn) -> Turn:
    """m after n."""
    (a, b), (c, d) = m
    (e, f), (g, h) = n
    return ((a * e + b * g, a * f + b * h), (c * e + d * g, c * f + d * h))


@dataclass
class LinearWorld:
    """World coordinates set by hand: world = scale * frame pixel + offset,
    per axis, with frame pixel centres at integers (0-based, y up).
    LinearWorld.at() takes them as the World Coordinates dialog does."""

    scale: Tuple[float, float] = (1.0, 1.0)
    offset: Tuple[float, float] = (0.0, 0.0)
    unit: str = ""
    names: Tuple[str, str] = ("x", "y")

    @classmethod
    def at(
        cls,
        pixel: Tuple[float, float],
        world: Tuple[float, float],
        scale: Union[float, Tuple[float, float]],
        unit: str = "",
        names: Tuple[str, str] = ("x", "y"),
    ) -> "LinearWorld":
        """Frame pixel `pixel` is at `world`, and one frame pixel is `scale`
        world units (one number for both axes; negative to run backwards),
        e.g. LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm")."""
        sx, sy = (scale, scale) if isinstance(scale, (int, float)) else scale
        sx, sy = float(sx), float(sy)
        return cls((sx, sy), (world[0] - sx * pixel[0], world[1] - sy * pixel[1]), unit, tuple(names))

    def _to_pb(self, out: "pb.LinearWorld") -> None:
        out.scale_x, out.scale_y = (float(v) for v in self.scale)
        out.offset_x, out.offset_y = (float(v) for v in self.offset)
        out.unit = self.unit
        out.name_x, out.name_y = self.names

    @classmethod
    def _from_pb(cls, m: "pb.LinearWorld") -> "LinearWorld":
        return cls((m.scale_x, m.scale_y), (m.offset_x, m.offset_y), m.unit, (m.name_x or "x", m.name_y or "y"))


@dataclass
class WorldSettings:
    """Where a target's world coordinates come from: `manual` (set by hand)
    wins; otherwise the header's WCS if `use_header`, description `alt`
    ("" for the primary one, or "A".."Z")."""

    manual: Optional[LinearWorld] = None
    use_header: bool = True
    alt: str = ""

    def _to_pb(self, out: "pb.WorldSettings") -> None:
        out.SetInParent()
        if self.manual is not None:
            self.manual._to_pb(out.manual)
        out.ignore_header = not self.use_header
        out.header_alt = self.alt.strip()

    @classmethod
    def _from_pb(cls, w: "pb.WorldSettings") -> "WorldSettings":
        manual = LinearWorld._from_pb(w.manual) if w.HasField("manual") else None
        return cls(manual, not w.ignore_header, w.header_alt)


@dataclass
class WorldAxis:
    name: str   # "x", "RA", "FOCX", ...
    unit: str   # "mm", "deg", ""


@dataclass
class World:
    """A target's world coordinates: `source` is "manual", "profile",
    "header" or "" (none); `notes` say why other sources were passed over.
    `settings` is what they were worked out from (None: never set, the
    viewer's own apply)."""

    source: str
    description: str
    notes: List[str]
    axes: List[WorldAxis]
    settings: Optional[WorldSettings]


@dataclass
class FrameSettings:
    """A target's trims, layer turns and world settings (Target.frame_settings()).
    None means never set: the viewer keeps its own when it shows the target.
    `trims` are ("only" | "without", region name) steps in order; `turns`
    map layer names ("#<index>" for an unnamed layer) to turns."""

    target: str
    shown: bool
    trims: Optional[List[Tuple[str, str]]]
    turns: Optional[Dict[str, Turn]]
    world: World
    trim_notes: List[str]   # steps that could not be applied

    @classmethod
    def _from_pb(cls, r: "pb.FrameSettingsReply") -> "FrameSettings":
        s = r.settings
        trims = [(_TRIM_NAMES[t.mode], t.region) for t in s.trims.trims] if s.HasField("trims") else None
        turns = (
            {t.layer: ((t.a, t.b), (t.c, t.d)) for t in s.turns.turns} if s.HasField("turns") else None
        )
        settings = WorldSettings._from_pb(s.world) if s.HasField("world") else None
        world = World(
            r.world_source,
            r.world_description,
            list(r.world_notes),
            [WorldAxis(a.name, a.unit) for a in r.world_axes],
            settings,
        )
        return cls(r.target, r.shown, trims, turns, world, list(r.trim_notes))


# --- pulling from a server: geometry and tiles (docs/DESIGN.md §8) ------------


def level_sizes(width: int, height: int, tile_size: int = 256) -> List[Tuple[int, int]]:
    """(width, height) of each pyramid level: level 0 is full resolution and
    each level halves the one below, rounding up, until one tile holds it."""
    sizes = [(int(width), int(height))]
    w, h = sizes[0]
    while max(w, h) > tile_size:
        w, h = (w + 1) // 2, (h + 1) // 2
        sizes.append((w, h))
    return sizes


@dataclass
class LayerGeometry:
    """A layer of a target without its pixels (Target.geometry()). `shape`
    and `dtype` are those of the displayed values (the modulus for complex
    data). The pyramid's tiles cover `shown`, the pixels drawn (the crop
    clipped to the image): (x0, x1, y0, y1), 0-based and inclusive."""

    name: str
    shape: Tuple[int, ...]
    dtype: np.dtype
    metadata: List[Tuple[str, str, str]]
    transform: Transform
    crop: Optional[PixelRect]
    shown: PixelRect
    blank: Optional[float]   # no-data value of level-0 tiles, if any
    tile_size: int
    label: str = ""          # drawn in the layer's outline; "" = the name

    @property
    def planes(self) -> int:
        return int(self.shape[0]) if len(self.shape) == 3 else 1

    @property
    def levels(self) -> List[Tuple[int, int]]:
        """(width, height) of each pyramid level over `shown`."""
        x0, x1, y0, y1 = self.shown
        return level_sizes(x1 - x0 + 1, y1 - y0 + 1, self.tile_size)

    def tile_grid(self, level: int) -> Tuple[int, int]:
        """(columns, rows) of tiles at `level`."""
        w, h = self.levels[level]
        return (-(-w // self.tile_size), -(-h // self.tile_size))

    @classmethod
    def _from_pb(cls, g: "pb.LayerGeometry", tile_size: int) -> "LayerGeometry":
        h = g.header
        t = h.transform
        crop = (h.crop.x0, h.crop.x1, h.crop.y0, h.crop.y1) if h.HasField("crop") else None
        s = g.shown
        return cls(
            name=h.name,
            shape=tuple(int(n) for n in h.shape),
            dtype=np.dtype(h.dtype),
            metadata=[(m.key, m.value, m.comment) for m in h.metadata],
            transform=(t.a, t.b, t.c, t.d, t.tx, t.ty),
            crop=crop,
            shown=(s.x0, s.x1, s.y0, s.y1),
            blank=g.blank if g.HasField("blank") else None,
            tile_size=int(tile_size),
            label=h.label,
        )


@dataclass
class Geometry:
    """The layers of a target as a server describes them, for pulling tiles."""

    tile_size: int
    layers: List[LayerGeometry]

    def layer(self, name: str = "") -> LayerGeometry:
        """The layer `name`; empty: the only one."""
        if not name:
            if len(self.layers) != 1:
                raise ValueError(f"the target has {len(self.layers)} layers: name one of "
                                 f"{[l.name for l in self.layers]}")
            return self.layers[0]
        for l in self.layers:
            if l.name == name:
                return l
        raise FVoyagerError("not_found", f"no layer named {name!r}")


# --- analyses computed by the server ------------------------------------------


@dataclass
class Profile:
    """Values sampled at unit steps along a line (Target.profile()): `x`, `y`
    are frame coordinates, `distance` from the start; `value` reduces
    `count` valid pixels across the line (NaN where there are none)."""

    distance: np.ndarray
    x: np.ndarray
    y: np.ndarray
    value: np.ndarray
    count: np.ndarray


@dataclass
class Raster:
    """The visible layers' pixels resampled on the frame's pixel grid
    (Target.raster()), the topmost layer winning, NaN where none: float64,
    row 0 at the bottom. Element [0, 0] is frame pixel (x0, y0)."""

    data: np.ndarray
    x0: int
    y0: int
    valid: int   # pixels with data


_SPECTRAL_TIMEOUT = 120.0   # seconds: averages over a large mosaic take a while


def _centred(n: int) -> np.ndarray:
    """0 at index n // 2, one apart."""
    return np.arange(n, dtype=np.float64) - n // 2


# --- files on a server's disk (fvoyager-server --root) ------------------------


@dataclass
class FileEntry:
    name: str        # in the directory; the full path for a root
    directory: bool
    size: int        # bytes (files)
    modified: int    # seconds since the epoch


@dataclass
class FileList:
    """A directory on the server (Viewer.list_files()): directories first,
    then files, by name, dot-files left out. `path` is resolved ("" for the
    list of roots); `parent` is "" at a root."""

    path: str
    parent: str
    entries: List[FileEntry]
    roots: List[str]
    truncated: bool   # more entries than were sent

    def __iter__(self):
        return iter(self.entries)


_HDU_KINDS = {
    pb.HduInfo.IMAGE: "image",
    pb.HduInfo.ASCII_TABLE: "ascii_table",
    pb.HduInfo.BINARY_TABLE: "binary_table",
    pb.HduInfo.OTHER: "other",
}


@dataclass
class MathCheck:
    """What Viewer.check_math() worked out, without computing: the target
    each input is bound to (in order of first use), the target whose
    layers, placement and settings the result has, notes, and a summary
    such as "2 layers, 2048 × 4096, float32"."""

    inputs: List[str]
    reference: str
    notes: List[str]
    summary: str

    @classmethod
    def _from_pb(cls, m: Any) -> "MathCheck":
        return cls(list(m.inputs), m.reference, list(m.notes), m.summary)


@dataclass
class HduInfo:
    """An entry of a file (Viewer.list_hdus()): a FITS HDU, an HDF5 dataset
    or group (the root "/" too), a MAT variable or an .npy array. `index` or
    `ext_name` is what open_file(hdu=...) and read_header(hdu=...) take;
    `axes` are in FITS order (x first). `parent` is the index of the group
    it is in (None at the top; always None for FITS)."""

    index: int
    kind: str          # "image", "ascii_table", "binary_table" or "other"
    ext_name: str      # EXTNAME, dataset path or variable name
    axes: List[int]
    bitpix: int = 0          # FITS images: as stored
    equiv_bitpix: int = 0    # FITS images: after BSCALE/BZERO
    compressed: bool = False
    pixel_type: str = ""     # other formats, e.g. "float32"
    kind_name: str = ""      # other formats, e.g. "dataset"
    table_rows: Optional[int] = None
    table_columns: int = 0
    parent: Optional[int] = None

    @property
    def name(self) -> str:
        """Its own name: the last part of an HDF5 path, else ext_name."""
        if self.ext_name.startswith("/") and self.ext_name != "/":
            return self.ext_name.rsplit("/", 1)[1]
        return self.ext_name

    @classmethod
    def _from_pb(cls, h: "pb.HduInfo") -> "HduInfo":
        return cls(
            index=int(h.index),
            kind=_HDU_KINDS.get(h.kind, "other"),
            ext_name=h.ext_name,
            axes=[int(n) for n in h.axes],
            bitpix=int(h.bitpix),
            equiv_bitpix=int(h.equiv_bitpix),
            compressed=h.compressed,
            pixel_type=h.pixel_type,
            kind_name=h.kind_name,
            table_rows=int(h.table_rows) if h.table_rows >= 0 else None,
            table_columns=int(h.table_columns),
            parent=int(h.parent) if h.HasField("parent") else None,
        )


@dataclass
class HduList:
    """A file's entries, in tree order (a group before what it holds);
    `mosaic` lists those open_file() without `hdu` places as one frame
    (empty if fewer than two).

        hdus = v.list_hdus("/data/run.h5")
        print(hdus)                          # the tree
        hdus["/exposure/ccd5"]               # by name (or hdus[3] by index)
        hdus.children(hdus["/exposure"])     # what a group holds
    """

    path: str
    hdus: List[HduInfo]
    mosaic: List[int]

    def __iter__(self):
        return iter(self.hdus)

    def __len__(self) -> int:
        return len(self.hdus)

    def __getitem__(self, key: Union[int, str]) -> HduInfo:
        """An entry by index, or by name (EXTNAME or HDF5 path; exact, else
        ignoring case). Raises KeyError."""
        if isinstance(key, int):
            for h in self.hdus:
                if h.index == key:
                    return h
            raise KeyError(key)
        for h in self.hdus:
            if h.ext_name == key:
                return h
        for h in self.hdus:
            if h.ext_name.lower() == str(key).lower():
                return h
        raise KeyError(key)

    def __contains__(self, key: object) -> bool:
        try:
            self[key]  # type: ignore[index]
            return True
        except KeyError:
            return False

    def children(self, entry: Optional[Union[HduInfo, int, str]] = None) -> List[HduInfo]:
        """The entries directly inside `entry` (a group); None: the top level."""
        parent = None if entry is None else (entry if isinstance(entry, HduInfo) else self[entry]).index
        return [h for h in self.hdus if h.parent == parent]

    def __str__(self) -> str:
        depth: Dict[int, int] = {}
        lines = [self.path]
        for h in self.hdus:
            d = depth.get(h.parent, -1) + 1 if h.parent is not None else 0
            depth[h.index] = d
            size = " x ".join(str(n) for n in h.axes)
            kind = h.kind_name or h.kind
            what = "  ".join(x for x in (kind, size, h.pixel_type) if x)
            lines.append(f"{h.index:>4}  {'  ' * d}{h.name or '(unnamed)'}  [{what}]")
        return "\n".join(lines)


AreaLike = Union[Region, "Roi", Tuple[int, int, int, int]]


ArrayLike = Any
ShowData = Union[ArrayLike, Mapping[str, ArrayLike], Sequence[Layer]]
EventCallback = Callable[[Event], None]


def _with_labels(layers: List[Layer], labels: Optional[Mapping[str, str]]) -> List[Layer]:
    """The layers, those named in `labels` given that label."""
    if not labels:
        return layers
    unknown = set(labels) - {l.name for l in layers}
    if unknown:
        raise ValueError(f"labels name layers that are not given: {', '.join(sorted(unknown))}")
    return [dataclasses.replace(l, label=str(labels[l.name])) if l.name in labels else l for l in layers]


def _layers_from(data: ShowData, origin: str, metadata: MetadataLike) -> List[Layer]:
    if isinstance(data, Layer):
        return [data]
    if isinstance(data, Mapping):
        return [Layer(data=v, name=str(k), origin=origin) for k, v in data.items()]
    if isinstance(data, (list, tuple)) and data and all(isinstance(x, Layer) for x in data):
        return list(data)
    return [Layer(data=data, origin=origin, metadata=arrays.normalize_metadata(metadata))]


class Viewer:
    """A connection to one viewer. Thread-safe for requests; event callbacks
    run on a background thread."""

    def __init__(self, info: ConnectionInfo, timeout: float = 10.0, _tunnel: Any = None):
        self.info = info
        self.timeout = timeout
        self._tunnel = _tunnel
        self._context = zmq.Context()
        self._lock = threading.Lock()
        self._ids = itertools.count(1)
        self._dealer = self._context.socket(zmq.DEALER)
        self._dealer.setsockopt(zmq.LINGER, 0)
        self._dealer.connect(info.endpoint(info.command_port))
        self._push: Optional[zmq.Socket] = None
        self._listeners: Dict[str, List[EventCallback]] = {}
        self._event_thread: Optional[threading.Thread] = None
        self._stop_events = threading.Event()
        self._closed = False

    # --- lifecycle ------------------------------------------------------------

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        self._stop_events.set()
        if self._event_thread is not None:
            self._event_thread.join(timeout=2.0)
        with self._lock:
            self._dealer.close(0)
            if self._push is not None:
                self._push.close(1000)
        self._context.term()
        if self._tunnel is not None:
            self._tunnel.close()

    def __enter__(self) -> "Viewer":
        return self

    def __exit__(self, *exc: Any) -> None:
        self.close()

    def __repr__(self) -> str:
        return f"<fvoyager.Viewer {self.info.name!r} at {self.info.host}:{self.info.command_port}>"

    # --- transport ------------------------------------------------------------

    def _call(
        self, request: "pb.Request", buffers: Sequence[Any] = (), timeout: Optional[float] = None
    ) -> Tuple["pb.Reply", List[zmq.Frame]]:
        if self._closed:
            raise RuntimeError("viewer connection is closed")
        with self._lock:
            request.key = self.info.key
            request.id = next(self._ids)
            self._dealer.send_multipart([request.SerializeToString(), *buffers], copy=False)
            poller = zmq.Poller()
            poller.register(self._dealer, zmq.POLLIN)
            wait = self.timeout if timeout is None else timeout
            deadline = time.monotonic() + wait
            while True:
                left = deadline - time.monotonic()
                if left <= 0 or not poller.poll(int(left * 1000)):
                    raise TimeoutError(f"no reply from viewer {self.info.name!r} within {wait} s")
                frames = self._dealer.recv_multipart(copy=False)
                reply = pb.Reply()
                reply.ParseFromString(frames[0].bytes)
                if reply.id != request.id:
                    continue  # late reply to an earlier, timed-out request
                if reply.HasField("error"):
                    raise FVoyagerError(_ERROR_NAMES.get(reply.error.code, "internal"), reply.error.message)
                return reply, list(frames[1:])

    @staticmethod
    def _show_request(
        target: str, layers: List[Layer], layout: Optional[str], reset_view: bool, reset_levels: bool
    ) -> Tuple["pb.Request", List[np.ndarray]]:
        if not target:
            raise ValueError("a target name is required")
        request = pb.Request()
        show = request.show
        show.target = target
        show.layout = layout or ""
        show.reset_view = reset_view
        show.reset_levels = reset_levels
        buffers = [arrays.encode(layer, show.arrays.add()) for layer in layers]
        return request, buffers

    # --- requests ---------------------------------------------------------------

    def hello(self) -> Dict[str, Any]:
        request = pb.Request()
        request.hello.protocol_version = PROTOCOL_VERSION
        request.hello.client = "fvoyager-python"
        reply, _ = self._call(request)
        return {
            "protocol_version": reply.hello.protocol_version,
            "server": reply.hello.server,
            "viewer_name": reply.hello.viewer_name,
        }

    def show(
        self,
        data: ShowData,
        name: str = "image",
        *,
        origin: str = "lower",
        metadata: MetadataLike = None,
        layout: Optional[str] = None,
        reset_view: bool = False,
        reset_levels: bool = False,
        world: Union[None, LinearWorld, WorldSettings] = None,
        trims: Optional[Sequence[Tuple[str, str]]] = None,
        turns: Optional[Mapping[str, Union[str, Sequence[Sequence[int]]]]] = None,
        labels: Optional[Mapping[str, str]] = None,
        view: Optional[str] = None,
    ) -> "Target":
        """Shows an array, or several as a mosaic, as target `name`.
        `view`: show it in that view of the window (see views()), which
        becomes current; None or "": the current view. A viewer only.

        `data` is an array, a {layer name: array} mapping, or a list of
        `Layer` objects (with transforms/crops). An existing target is
        updated in place, keeping view and levels unless reset.
        `labels` {layer name: label} gives layers short labels, drawn in
        their outlines (Regions panel ▸ Layers) instead of their names; a
        Layer's own `label` does the same.
        `layout`: None/"auto", "grid", "detsec" or "explicit".
        `world`, `trims` and `turns`, if given, are then set as with
        Target.set_world(), set_trims() and set_turns().
        """
        layers = _with_labels(_layers_from(data, origin, metadata), labels)
        request, buffers = self._show_request(name, layers, layout, reset_view, reset_levels)
        if view:   # that view first: the window shows a target in the current view
            self.set_current_view(view)
        self._call(request, buffers)
        target = Target(self, name)
        if world is not None or trims is not None or turns is not None:
            target._set_frame_settings(world=world, trims=trims, turns=turns)
        return target

    def stream(self, data: ShowData, name: str = "stream", *, origin: str = "lower", metadata: MetadataLike = None,
               layout: Optional[str] = None, labels: Optional[Mapping[str, str]] = None) -> None:
        """Like show(), but fire-and-forget over the data socket: if frames
        come faster than the viewer shows them, older ones are dropped."""
        layers = _with_labels(_layers_from(data, origin, metadata), labels)
        request, buffers = self._show_request(name, layers, layout, False, False)
        with self._lock:
            if self._push is None:
                self._push = self._context.socket(zmq.PUSH)
                self._push.setsockopt(zmq.LINGER, 1000)
                self._push.connect(self.info.endpoint(self.info.data_port))
            request.key = self.info.key
            request.id = next(self._ids)
            self._push.send_multipart([request.SerializeToString(), *buffers], copy=False)

    def targets(self) -> List[TargetInfo]:
        request = pb.Request()
        request.list_targets.SetInParent()
        reply, _ = self._call(request)
        return [TargetInfo._from_pb(t) for t in reply.targets.targets]

    def frame(self, name: str = "") -> "Target":
        """A handle on target `name`. Empty: whatever the window shows.
        Files opened in the viewer are targets too, named after the file
        (targets() lists the names; the Targets panel renames them)."""
        return Target(self, name)

    def colormaps(self, own: bool = False) -> List[str]:
        """The colour map names set_display(colormap=...) takes: the presets,
        then your own (from the colour map folder of the computer the viewer
        or server runs on); with own=True, only your own. Each also works
        with "_r", reversed."""
        request = pb.Request()
        request.list_color_maps.SetInParent()
        reply, _ = self._call(request)
        maps = reply.color_maps
        return list(maps.own) if own else list(maps.presets) + list(maps.own)

    # --- files on a server's disk (fvoyager-server --root) ----------------------

    def list_files(self, path: Union[str, Path] = "") -> FileList:
        """A directory under the server's roots; "" lists the roots. Only
        fvoyager-server started with roots answers (others: "unsupported");
        paths outside the roots are refused ("bad_request")."""
        request = pb.Request()
        request.list_files.path = str(path)
        reply, _ = self._call(request)
        f = reply.files
        entries = [FileEntry(e.name, e.directory, int(e.size), int(e.modified)) for e in f.entries]
        return FileList(f.path, f.parent, entries, list(f.roots), f.truncated)

    # --- the window's views (docs/DESIGN.md §5) ---------------------------

    def _views(self, action: int, **fields: Any) -> WindowViews:
        request = pb.Request()
        v = request.views
        v.action = action
        for key, value in fields.items():
            if key == "locks":
                for k, x in value.items():
                    setattr(v.locks, k, x)
            elif value is not None:
                setattr(v, key, value)
        reply, _ = self._call(request)
        return WindowViews._from_reply(reply.views)

    def views(self) -> WindowViews:
        """The viewer window's views, their arrangement and locks. A
        headless server has no window: FVoyagerError("unsupported")."""
        return self._views(pb.ViewsRequest.LIST)

    def new_view(self, target: Optional[Union[str, "Target"]] = None) -> WindowView:
        """A new view in the window, made current, showing `target` (a
        target or its name) or nothing. Returns it."""
        name = target.name if isinstance(target, Target) else (target or "")
        state = self._views(pb.ViewsRequest.NEW, target=name)
        return state.current

    def close_view(self, view: str = "") -> WindowViews:
        """Closes a view ("" : the current one); what it shows stays a
        target. The last view cannot be closed."""
        return self._views(pb.ViewsRequest.CLOSE, view=view)

    def show_in(self, view: str, target: Union[str, "Target"]) -> WindowViews:
        """Shows `target` in view `view` ("" : the current one), which
        becomes current."""
        name = target.name if isinstance(target, Target) else target
        return self._views(pb.ViewsRequest.SHOW, view=view, target=name)

    def set_current_view(self, view: str) -> WindowViews:
        """Makes `view` the current view: the panels follow it."""
        return self._views(pb.ViewsRequest.CURRENT, view=view)

    def arrange(self, arrangement: Optional[str] = None, tiling: Optional[str] = None) -> WindowViews:
        """Arranges the views: "tiled" (all at once; `tiling` "grid", "row"
        or "column") or "tabs" (one at a time, a tab each). With one view in
        the main window both show just it."""
        return self._views(pb.ViewsRequest.ARRANGE, arrangement=arrangement or "", tiling=tiling or "")

    def detach(self, view: str = "", on: bool = True) -> WindowViews:
        """Moves a view into a window of its own (`on`), or back into the
        main window, which keeps at least one view."""
        return self._views(pb.ViewsRequest.DETACH, view=view, on=on)

    def rename_view(self, view: str, name: str) -> WindowViews:
        return self._views(pb.ViewsRequest.RENAME, view=view, name=name)

    def lock(
        self,
        pan: Optional[str] = None,
        crosshair: Optional[bool] = None,
        levels: Optional[bool] = None,
        colors: Optional[bool] = None,
        plane: Optional[bool] = None,
        same_target: Optional[bool] = None,
    ) -> Dict[str, Any]:
        """What the views keep in step, as Window > Lock: `pan` "" (off),
        "pixels" or "world" (pan and zoom), and the crosshair, levels,
        colours (map, stretch, contrast/bias) and cube plane. `same_target`
        (on by default): views showing the same target share its levels
        and colours; off, each keeps its own. Arguments left None keep
        their setting. Returns the locks."""
        locks = dict(self.views().locks)
        for key, value in (("pan", pan), ("crosshair", crosshair), ("levels", levels), ("colors", colors),
                           ("plane", plane), ("same_target", same_target)):
            if value is not None:
                locks[key] = value
        return self._views(pb.ViewsRequest.LOCK, locks=locks).locks

    def blink(self, on: bool = True, interval: Optional[float] = None) -> WindowViews:
        """Starts (or stops) stepping through the views of the main window
        every `interval` seconds (None: as set)."""
        return self._views(pb.ViewsRequest.BLINK, on=on, interval=float(interval or 0.0))

    def list_hdus(self, path: Union[str, Path]) -> HduList:
        """A file's entries (FITS HDUs, HDF5 datasets, MAT variables), as the
        viewer's HDU list shows them."""
        request = pb.Request()
        request.list_hdus.path = str(path)
        reply, _ = self._call(request)
        h = reply.hdus
        return HduList(h.path, [HduInfo._from_pb(x) for x in h.hdus], [int(i) for i in h.mosaic])

    def _math_request(self, expression: str, name: str, float64: bool, bindings: Optional[Mapping[str, str]],
                      labels: Mapping[str, str], check_only: bool, recompute: bool = False) -> Any:
        request = pb.Request()
        m = request.math
        m.expression = expression
        m.target = name
        for label, target in {**(bindings or {}), **labels}.items():
            m.bindings[str(label)] = str(target.name if isinstance(target, Target) else target)
        m.float64 = bool(float64)
        m.check_only = check_only
        m.recompute = bool(recompute)
        reply, _ = self._call(request)
        return reply.math

    def math(self, expression: str, name: str = "", *, float64: bool = False, recompute: bool = False,
             bindings: Optional[Mapping[str, str]] = None, **labels: Union[str, "Target"]) -> "Target":
        """Computes a numpy-like expression over targets into a new target,
        and shows it (Image Math). Inputs are target names, `backquoted
        names` for any others, or labels bound by keyword:

            v.math("flat1 - flat2")
            v.math("(A - B) / 2", "half", A="flat1", B="flat2")
            v.math("raw - mean(raw, axis=1)")      # each row's mean removed
            v.math("flat1 / flat1.EXPTIME")         # a header value

        Mosaics are computed per layer (matched by name, then label, then
        position); the result has the first multi-layer input's placement,
        trims, turns, world coordinates and ROIs. `name`: default
        "math (<first input>)"; an existing target of that name is replaced,
        but never one of the inputs. float32 unless `float64`. With
        `recompute`, the result follows its inputs: it is computed again
        whenever one is shown or updated (a stream, say: `raw - dark`), and
        stops following when one is closed. `bindings`
        takes labels that clash with this method's own parameters. Notes,
        such as layers left out, come as MathWarning; errors raise
        FVoyagerError with the place marked."""
        m = self._math_request(expression, name, float64, bindings, labels, check_only=False, recompute=recompute)
        if m.notes:
            warnings.warn("; ".join(m.notes), MathWarning, stacklevel=2)
        return Target(self, m.target.name)

    def check_math(self, expression: str, *, float64: bool = False,
                   bindings: Optional[Mapping[str, str]] = None, **labels: Union[str, "Target"]) -> MathCheck:
        """Checks an expression as math() would, without computing or storing
        anything: raises FVoyagerError if it does not parse or resolve."""
        m = self._math_request(expression, "", float64, bindings, labels, check_only=True)
        return MathCheck._from_pb(m)

    def read_header(self, path: Union[str, Path], hdu: Optional[Union[int, str]] = None) -> List[Tuple[str, str, str]]:
        """An entry's header as (key, value, comment) records, as the
        viewer's Header panel shows it: FITS cards, an HDF5 dataset's or
        group's attributes. `hdu`: an index or a name (EXTNAME, an HDF5 path
        such as "/exposure"); None: entry 0 (the primary HDU, an HDF5 file's
        root "/"). Paths are on the viewer or server, as for open_file()."""
        request = pb.Request()
        h = request.read_header
        h.path = str(path)
        if isinstance(hdu, str):
            h.hdu_name = hdu
        elif hdu is not None:
            h.hdu = int(hdu)
        reply, _ = self._call(request)
        return [(r.key, r.value, r.comment) for r in reply.header.records]

    def open_file(self, path: Union[str, Path], name: str = "", hdu: Optional[Union[int, str]] = None) -> "Target":
        """Opens a file (FITS, HDF5, MAT, .npy, Archon .raw) as a target, named
        `name`; opening it again reloads it. On fvoyager-server: a file under
        its --root folders, named by default after the file. On a viewer:
        any file it can read (pass an absolute path; relative ones are from
        the viewer's working folder), loaded as File > Open as Targets does
        (profile included), named by default after the file without its
        extensions. `hdu`: that entry (see list_hdus()), by index or by name
        (an EXTNAME such as "AMPE", an HDF5 path such as "/exposure/ccd5"); None: all image HDUs as one
        frame if there are several (by DETSEC, else a grid), else the
        default image. Pixels stay on the server: use the target's tiles(),
        histogram(), raster() etc., or data() to fetch them all."""
        request = pb.Request()
        o = request.open_file
        o.path = str(path)
        o.target = name
        if isinstance(hdu, str):
            o.hdu_name = hdu
        elif hdu is not None:
            o.hdu = int(hdu)
        reply, _ = self._call(request)
        return Target(self, reply.targets.targets[0].name)

    # --- plugins ------------------------------------------------------------------

    def call_plugin(self, plugin: str, method: str, /, **params: Any) -> Tuple[Dict[str, Any], Dict[str, np.ndarray]]:
        """Calls a method a viewer plugin offers (see plugins()). Parameters
        go as JSON; returns the reply's JSON object and its named arrays
        (empty arrays may be left out)."""
        return self._call_plugin(plugin, method, params)

    def _call_plugin(
        self, plugin: str, method: str, params: Mapping[str, Any], timeout: Optional[float] = None
    ) -> Tuple[Dict[str, Any], Dict[str, np.ndarray]]:
        request = pb.Request()
        request.call_plugin.plugin = plugin
        request.call_plugin.method = method
        request.call_plugin.params_json = json.dumps(dict(params))
        reply, frames = self._call(request, timeout=timeout)
        headers = reply.plugin.arrays
        if len(frames) != len(headers):
            raise FVoyagerError("internal", "reply has a different number of headers and buffers")
        result = json.loads(reply.plugin.result_json or "{}")
        return result, {h.name: arrays.decode(h, f.buffer).data for h, f in zip(headers, frames)}

    def plugins(self) -> List[PluginInfo]:
        """Plugins loaded in the viewer and the methods call_plugin() reaches."""
        result, _ = self.call_plugin("", "list")
        return [PluginInfo(p["id"], p.get("name", p["id"]), list(p.get("methods", []))) for p in result["plugins"]]

    def histogram(self, **settings: Any) -> Histogram:
        """The histogram selected in the viewer's Histogram panel. Settings,
        if given, change the panel first:

        source      "image" (all pixels shown), "view" (the visible area) or
                    an ROI name; selects it in the panel and plots it, beside
                    those already plotted
        bins        a count, or a rule: "auto" / "fd" (Freedman-Diaconis),
                    "scott", "doane", "entropy" (width e^h/n^(1/M) from
                    the differential entropy h), "sturges", "rice",
                    "sqrt", or "integer" (one bin per integer, centred
                    on it)
        bin_width   fixed-width bins starting at the low end
        entropy_m   M of the "entropy" rule, 1..10 (default 2; 2-3 is
                    well binned, below 2 noisy, above 3 too coarse);
                    alone it also selects that rule
        range       "data", "levels" (the display levels) or "manual"
        low, high   the range binned (implies range="manual")
        log         logarithmic count axis in the plot
        cumulative  running totals
        density     plot densities: each histogram divided by its number of
                    pixels and bin width. `counts` in the reply stay counts;
                    its `densities` are these

        Fitting (as the panel's Fit dialog; the fit is then shown there):

        fit         a model id (see fit_models(), e.g. "gauss",
                    "poisson_gauss") to fit; True fits again with the
                    panel's settings; False or None removes the fit
        fit_range   (low, high): the bins whose centres lie in it;
                    "levels" the display levels; None every bin
        params      {name: settings} for the model's parameters, replacing
                    what was set for it: a number is the start value, or
                    a dict of "value", "fixed" (True holds it at the
                    value, or at the guess if none), "min"/"lower" and
                    "max"/"upper"; unset start values are guessed
        statistic   "poisson" (likelihood, the default) or "least_squares"
        integrate   integrate the model over each bin
        auto_refit  refit in the viewer whenever the histogram changes

        The reply's `fit` is the fit shown (or `fit_error` why it failed).
        Values are those of the plane on screen; NaN and blank pixels are
        left out."""
        result, data = self.call_plugin("histogram", "get", **settings)
        return Histogram(
            edges=data.get("edges", np.empty(0)),
            counts=data.get("counts", np.empty(0)),
            source=result["source"],
            target=result["target"],
            plane=int(result["plane"]),
            low=float(result["low"]),
            high=float(result["high"]),
            range=result.get("range", ""),
            log=bool(result.get("log", False)),
            cumulative=bool(result["cumulative"]),
            below=int(result["below"]),
            above=int(result["above"]),
            total=int(result["total"]),
            error=result.get("error", ""),
            bin_rule=result.get("bin_rule", ""),
            bin_width=float(result.get("bin_width", float("nan"))),
            widened=bool(result.get("widened", False)),
            entropy_m=float(result.get("entropy_m", float("nan"))),
            fit=HistogramFit._from_reply(result["fit"], data) if "fit" in result else None,
            fit_error=result.get("fit_error", ""),
            density=bool(result.get("density", False)),
        )

    _EXPORT_SUFFIXES = {".png": "png", ".jpg": "jpg", ".jpeg": "jpg", ".tif": "tiff", ".tiff": "tiff",
                        ".webp": "webp", ".pdf": "pdf"}

    def export_image(
        self,
        path: Union[str, Path, None] = None,
        *,
        area: str = "view",
        zoom: Optional[float] = None,
        width: Optional[int] = None,
        height: Optional[int] = None,
        overlays: bool = True,
        scale_overlays: bool = True,
        colorbar: bool = False,
        axes: bool = False,
        scale_bar: bool = False,
        format: Optional[str] = None,
        timeout: float = 60.0,
    ) -> Union[np.ndarray, bytes, None]:
        """The image as the viewer shows it, drawn again at any size (as
        File ▸ Export ▸ Image… does).

        area            "view" (what is on screen) or "image" (every
                        visible layer)
        zoom            output pixels per image pixel; or give width or
                        height (of the image, without the colour bar).
                        By default the view at screen size, or the whole
                        image at 1:1
        overlays        regions, ROIs, cut lines and other drawings
        scale_overlays  overlays grow with the export, as on a magnified
                        screen; False keeps their screen sizes
        colorbar        add a colour bar on the right
        axes            add axes below and left, as the canvas's: in
                        world units where it shows them, else pixels
        scale_bar       add a scale bar in the lower left corner (″, ′ or °
                        with a celestial WCS, a world map's unit, else px)
        format          "png", "jpg", "tiff", "webp" or "pdf"; by default
                        from the path's suffix
        timeout         seconds to wait for tiles (a server's take longer)

        With a path the file is written there (on this machine, also over
        SSH) and None is returned. Without one: the encoded file's bytes if
        a format is given, else the pixels as a (height, width, 4) uint8
        RGBA array.
        """
        if path is not None:
            suffix = Path(path).suffix.lower()
            if format is None:
                if suffix not in self._EXPORT_SUFFIXES:
                    raise ValueError(f"cannot tell the format from {str(path)!r}: pass format=")
                format = self._EXPORT_SUFFIXES[suffix]
            if format == "rgba":
                raise ValueError("format='rgba' gives an array: leave out the path")
        params: Dict[str, Any] = {
            "area": area,
            "overlays": overlays,
            "scale_overlays": scale_overlays,
            "colorbar": colorbar,
            "axes": axes,
            "scale_bar": scale_bar,
            "format": format or "rgba",
            "timeout": timeout,
        }
        for key, value in (("zoom", zoom), ("width", width), ("height", height)):
            if value is not None:
                params[key] = value
        result, data = self._call_plugin("canvas", "export", params, timeout=timeout + max(self.timeout, 10.0))
        raw = np.ascontiguousarray(data["data"], dtype=np.uint8).reshape(-1)
        if result["format"] == "rgba":
            return raw.reshape(int(result["height"]), int(result["width"]), 4)
        if path is None:
            return raw.tobytes()
        Path(path).write_bytes(raw.tobytes())
        return None

    def load_regions(self, path: Union[str, Path], *, replace: bool = False) -> int:
        """Adds the regions of a ds9 region file (.reg) to what the window
        shows, as add_regions() does, and returns how many were added. The
        file is read here, on the client.

        Positions in image, physical or sky coordinates are placed as ds9
        places them; sky coordinates need a celestial WCS in the image
        header in the same system (fk5 and icrs count as one). Lines the
        viewer cannot read (annuli, pandas, other sky systems, ...) are
        skipped, with a RegionFileWarning listing them. replace=True first
        removes the regions added earlier (from files or add_regions())."""
        text = Path(path).read_text(encoding="utf-8", errors="replace")
        result, _ = self._call_plugin("regions", "import_ds9", {"text": text, "replace": bool(replace)})
        skipped = [str(w) for w in result.get("warnings", [])]
        if skipped:
            warnings.warn(f"{Path(path).name}: " + "; ".join(skipped), RegionFileWarning, stacklevel=2)
        return int(result.get("count", 0))

    def save_regions(self, path: Union[str, Path, None] = None, *, system: str = "image") -> Optional[str]:
        """Writes the regions the viewer lists and shows (header sections,
        ROIs, added and plugin regions) as a ds9 region file, written here,
        on the client. Without a path, returns the file's text.

        system="image" writes ds9 image coordinates (pixels counted from
        1); system="sky" writes the header WCS's own celestial system, in
        degrees with sizes in arcseconds. Regions that cannot be written
        (outside the sky projection) are left out with a RegionFileWarning."""
        if system not in ("image", "sky"):
            raise ValueError(f"system must be 'image' or 'sky', not {system!r}")
        result, _ = self._call_plugin("regions", "export_ds9", {"system": system})
        left_out = [str(w) for w in result.get("warnings", [])]
        if left_out:
            warnings.warn("; ".join(left_out), RegionFileWarning, stacklevel=2)
        text = str(result["text"])
        if path is None:
            return text
        Path(path).write_text(text, encoding="utf-8")
        return None

    def fit_models(self) -> List[FitModel]:
        """The models histogram(fit=...) can fit, with their parameters."""
        result, _ = self.call_plugin("histogram", "models")
        return [
            FitModel(
                id=m["id"],
                name=m.get("name", m["id"]),
                description=m.get("description", ""),
                parameters=[
                    FitParameter(
                        name=p["name"],
                        label=p.get("label", p["name"]),
                        unit=p.get("unit", "none"),
                        description=p.get("description", ""),
                        lower=None if p.get("lower") is None else float(p["lower"]),
                        upper=None if p.get("upper") is None else float(p["upper"]),
                    )
                    for p in m.get("parameters", [])
                ],
            )
            for m in result.get("models", [])
        ]

    def fft(self, **settings: Any) -> Spectrum:
        """The Fourier transform the viewer's FFT panel shows. Settings, if
        given, change the panel first:

        source         "image" (the image shown), "view" (the visible
                       area), an ROI name (or "roi:<name>"), a cut line's
                       profile "cutline:<name>", or "histogram"
        form           "polar" (magnitude and phase, the default) or
                       "cartesian" (real and imaginary) - only the panel's
                       display and target names; `values` is complex either way
        window         "none", "hann" or "hamming"
        subtract_mean  remove the mean before transforming (default True)

        Images are transformed on the frame's pixel grid; pixels without
        data (gaps, NaN) are filled with the mean."""
        result, data = self.call_plugin("fft", "get", **settings)
        empty = np.empty(0)
        values = np.asarray(data.get("real", empty)) + 1j * np.asarray(data.get("imag", empty))
        return Spectrum(
            values=values,
            source=result.get("source", ""),
            title=result.get("title", ""),
            kind=result.get("kind", ""),
            form=result.get("form", ""),
            window=result.get("window", ""),
            subtract_mean=bool(result.get("subtract_mean", True)),
            error=result.get("error", ""),
            fx=data.get("fx", empty),
            fy=data.get("fy", empty),
            x0=int(result.get("x0", 0)),
            y0=int(result.get("y0", 0)),
            valid=int(result.get("valid", 0)),
            targets=list(result.get("targets", [])),
            frequency=data.get("frequency", empty),
            spacing=float(result.get("spacing", float("nan"))),
            x_label=result.get("x_label", ""),
        )

    def _spectral(self, method: str, settings: Dict[str, Any]) -> Tuple[Dict[str, Any], Dict[str, np.ndarray]]:
        """The fields PowerSpectrum and Autocorrelation share, and the arrays."""
        result, data = self._call_plugin("fft", method, settings, timeout=_SPECTRAL_TIMEOUT)
        fields = {
            "kind": result.get("kind", ""),
            "method": result.get("method", ""),
            "average": result.get("average", ""),
            "segments": int(result.get("segments", 0)),
            "overlap": float(result.get("overlap", 0.0)),
            "window": result.get("window", ""),
            "subtract_mean": bool(result.get("subtract_mean", True)),
            "source": result.get("source", ""),
            "title": result.get("title", ""),
            "error": result.get("error", ""),
            "x0": int(result.get("x0", 0)),
            "y0": int(result.get("y0", 0)),
            "valid": int(result.get("valid", 0)),
            "area": tuple(int(n) for n in result.get("area", [])),
            "targets": list(result.get("targets", [])),
            "spacing": float(result.get("spacing", 1.0)),
            "x_label": result.get("x_label", ""),
        }
        return fields, data

    def psd(self, **settings: Any) -> PowerSpectrum:
        """The power spectral density, in the viewer's FFT panel, which
        changes to show it. `source`, `window` and `subtract_mean` as for
        fft(), and:

        method    "periodogram" (one, of everything) or "welch" (the average
                  over overlapping segments; turns on a Hann window if there
                  was none). With window="none" and overlap=0 it is
                  Bartlett's method
        average   of the segments: "mean" or "median", which a few segments
                  with something bright in them hardly move. The median is
                  scaled to the mean's level for noise, as
                  scipy.signal.welch does
        segment   samples along each axis of a segment (256)
        overlap   of neighbouring segments for "welch", 0 to 0.95 (0.5)

        Settings not given stay as the panel has them. Pixels without data
        count for nothing. On a target, Target.psd() works without a window."""
        fields, data = self._spectral("psd", settings)
        empty = np.empty(0)
        return PowerSpectrum(density=data.get("values", empty), fx=data.get("fx", empty), fy=data.get("fy", empty),
                             frequency=data.get("frequency", empty), **fields)

    def autocorrelation(self, **settings: Any) -> Autocorrelation:
        """The autocorrelation, in the viewer's FFT panel, which changes to
        show it: the Fourier transform of the PSD, computed so that opposite
        edges do not meet. Settings as for psd()."""
        fields, data = self._spectral("autocorrelation", settings)
        empty = np.empty(0)
        return Autocorrelation(covariance=data.get("values", empty), lag_x=data.get("lag_x", empty),
                               lag_y=data.get("lag_y", empty), lag=data.get("lag", empty), **fields)

    def overscan(self, **settings: Any) -> Overscan:
        """The overscan (bias) correction the viewer's Overscan panel makes
        of the image shown, layer by layer. Settings, if given, change the
        panel first:

        region      "auto" (the header's BIASSEC, else the CCD Regions
                    panel's "serial overscan", else another overscan
                    section, without those the file's instrument
                    profile ignores), a header keyword ("BIASSEC" or
                    "header:BIASSEC"), a plugin region ("serial overscan"
                    or "region:serial overscan"), or an ROI ("roi1" or
                    "roi:roi1")
        method      "constant" (one value), "line" (one per row or
                    column; "row" / "column" also set the axis) or
                    "polynomial" (a Chebyshev fit to the per-line values)
        statistic   "median" or "mean"
        axis        "auto" (per row if the overscan is taller than wide),
                    "rows" or "columns"
        skip        overscan pixels to ignore next to the data (CTI trails)
        order       polynomial degree
        clip_sigma  reject lines this many robust sigmas off the fit
                    (0: no clipping)

        The corrected image is also the viewer target `target`
        ("overscan.corrected"); see show_overscan()."""
        result, data = self.call_plugin("overscan", "get", **settings)
        return Overscan._from_reply(result, data)

    def show_overscan(self, **settings: Any) -> Overscan:
        """As overscan(), and shows the corrected image in the viewer and
        the Overscan panel with the profile and model."""
        result, data = self.call_plugin("overscan", "show", **settings)
        return Overscan._from_reply(result, data)

    def ccd_regions(self, **settings: Any) -> Dict[str, Any]:
        """The CCD Regions panel's readout layout of each layer shown, as
        regions in the viewer's region list. Settings, if given, change the
        panel first and turn the regions on (unless enabled=False):

        serial_prescan    columns read out before the image columns
        parallel_prescan  rows read out before the image rows
        columns, rows     the light-sensitive image size (columns run
                          along the serial register)
        binning           an integer, or [x, y] along the image's axes
                          (as CCDSUM); the counts above are physical
                          pixels, divided by it (rounded down)
        serial_axis       "x" (default) or "y": the image axis the serial
                          register runs along; "y" for files that store
                          the detector transposed
        corner            the readout corner of every layer, as shown:
                          "bottom-left", "bottom-right", "top-left" or
                          "top-right"
        corners           {layer name: corner} for some layers of a mosaic
        use_profile       layers placed by an instrument profile take their
                          readout corner and sizes from it (default True);
                          False uses the settings above for them too
        enabled           show the regions (default True when setting);
                          those from an instrument profile are shown
                          anyway, unless use_profile is False

        The overscans are whatever is left of each layer. Returns the
        settings and, per layer, its size, corner, error (if the sizes do
        not fit), serial_overscan, parallel_overscan, sections ({name:
        {x0, x1, y0, y1, section}}, 0-based inclusive pixels and the FITS
        section). The Overscan panel uses "serial overscan" when the header
        has no BIASSEC."""
        result, _ = self.call_plugin("ccdregions", "set" if settings else "get", **settings)
        return result

    def archon(self, **settings: Any) -> Dict[str, Any]:
        """The Archon panel: the controller configuration used to split
        frames saved by the Archon GUI into one layer per tap. Settings, if
        given, change the panel first:

        acf            path of an .acf file (on the viewer's computer)
        config         configuration text instead: an .acf, or its
                       [CONFIG] lines
        readout_order  True: flip every tap so its first pixel read is at
                       the lower left of its block; False (default): show
                       the taps where they are in the frame
        archon_orientation
                       True: turn the split result upside down to look as
                       the Archon GUI shows frames (its buffer's first line,
                       FITS row 1, at the top); False (default): as ds9 and
                       ginga show them, FITS row 1 at the bottom
        hdr            rescale HDR frames (SAMPLEMODE = 1) to 16-bit units
                       as float32 (default True)
        regions        outline every tap as a region (source "archon"): the
                       layers of the split result, or the tap blocks of an
                       unsplit frame the configuration fits (default False)

        Changing readout_order, archon_orientation or hdr redoes a split still shown. Returns
        the options, the configuration (pixel_count, line_count,
        frame_mode, sample_mode, frame_width, frame_height), the taps
        (name, channel, right_to_left, gain, offset and the tap's block in
        the frame: x0, y0, width, height, flip_x, flip_y, section) and the
        status of the last split."""
        result, _ = self.call_plugin("archon", "set" if settings else "get", **settings)
        return result

    def archon_split(self) -> Dict[str, Any]:
        """Splits the image shown into the target "archon", one layer per
        tap named after it (e.g. "AM37L"), each tap's pixels in readout
        order. Raises if no configuration is set or the image does not
        have the size it gives. Returns the same as archon()."""
        result, _ = self.call_plugin("archon", "split")
        return result

    def table(
        self,
        columns: Union[None, str, Sequence[Union[str, int]]] = None,
        start: Optional[int] = None,
        stop: Optional[int] = None,
        entry: Union[None, int, str] = None,
    ) -> Table:
        """Reads a table of the file the viewer shows: by default the one the
        Table panel shows, else `entry` (an HDU index, an EXTNAME or an HDF5
        dataset path such as "/catalog"). `columns` picks columns by name
        (case-insensitive if not exact) or index, default all; `start` and
        `stop` pick rows like a slice (0-based, negative from the end).

            t = v.table(["RA", "DEC"], stop=1000)
            ra, dec = t["RA"], t["DEC"]"""
        params: Dict[str, Any] = {}
        if columns is not None:
            params["columns"] = [columns] if isinstance(columns, (str, int)) else list(columns)
        if start is not None:
            params["start"] = int(start)
        if stop is not None:
            params["stop"] = int(stop)
        if entry is not None:
            params["entry"] = entry
        result, data = self.call_plugin("table", "get", **params)
        return Table._from_reply(result, data)

    def table_info(self, entry: Union[None, int, str] = None) -> Table:
        """The columns and size of a table (see table()), without data."""
        result, _ = self.call_plugin("table", "info", **({} if entry is None else {"entry": entry}))
        return Table._from_reply(result, {})

    def show_table(self, entry: Union[int, str]) -> Table:
        """Shows a table of the file shown in the viewer's Table panel
        (entry: an HDU index, EXTNAME or HDF5 dataset path); returns its
        columns, without data."""
        result, _ = self.call_plugin("table", "show", entry=entry)
        return Table._from_reply(result, {})

    # --- events -------------------------------------------------------------------

    def on(self, kind: str, callback: EventCallback) -> None:
        """Calls `callback(event)` on a background thread for events of `kind`:
        "target_changed" (any target event), "added", "updated", "removed",
        "displayed", "regions_changed", or "*" for all."""
        valid = {"*", "target_changed", "regions_changed", *(_EVENT_KINDS.values())}
        if kind not in valid:
            raise ValueError(f"unknown event kind {kind!r}; one of {sorted(valid)}")
        self._listeners.setdefault(kind, []).append(callback)
        if self._event_thread is None:
            ready = threading.Event()
            self._event_thread = threading.Thread(
                target=self._event_loop, args=(ready,), name="fvoyager-events", daemon=True
            )
            self._event_thread.start()
            ready.wait(2.0)

    def _event_loop(self, ready: threading.Event) -> None:
        sub = self._context.socket(zmq.SUB)
        sub.setsockopt(zmq.LINGER, 0)
        sub.setsockopt(zmq.SUBSCRIBE, b"")
        sub.connect(self.info.endpoint(self.info.event_port))
        ready.set()
        try:
            while not self._stop_events.is_set():
                if not sub.poll(100):
                    continue
                message = pb.Event()
                message.ParseFromString(sub.recv())
                if message.HasField("target_changed"):
                    event = Event(_EVENT_KINDS.get(message.target_changed.kind, "updated"),
                                  message.target_changed.target, message.target_changed.view)
                    keys = ("*", "target_changed", event.kind)
                elif message.HasField("regions_changed"):
                    event = Event("regions", message.regions_changed.target)
                    keys = ("*", "regions_changed")
                else:
                    continue
                for key in keys:
                    for callback in list(self._listeners.get(key, ())):
                        try:
                            callback(event)
                        except Exception:
                            traceback.print_exc()
        finally:
            sub.close(0)


class Target:
    """A named target (frame) in a viewer."""

    def __init__(self, viewer: Viewer, name: str):
        self.viewer = viewer
        self.name = name

    def __repr__(self) -> str:
        return f"<fvoyager.Target {self.name!r} in {self.viewer.info.name!r}>"

    def show(self, data: ShowData, **kwargs: Any) -> "Target":
        if not self.name:
            raise ValueError("this handle has no target name")
        return self.viewer.show(data, self.name, **kwargs)

    def info(self) -> TargetInfo:
        for t in self.viewer.targets():
            if t.name == self.name or (not self.name and t.displayed):
                return t
        raise FVoyagerError("not_found", f"no target named {self.name!r}")

    def regions(self) -> List[Region]:
        request = pb.Request()
        request.get_regions.target = self.name
        reply, _ = self.viewer._call(request)
        return [Region._from_pb(r) for r in reply.regions.regions]

    def layers(self, layer: str = "", origin: str = "lower", plane: Optional[int] = None) -> List[Layer]:
        """Pixel data with metadata and placement, one Layer per layer: all
        planes of a cube, or only `plane` (a 2-D array)."""
        request = pb.Request()
        request.get_data.target = self.name
        request.get_data.layer = layer
        if plane is not None:
            request.get_data.plane = _plane(plane)
        reply, frames = self.viewer._call(request)
        if len(frames) != len(reply.data.arrays):
            raise FVoyagerError("internal", "reply has a different number of headers and buffers")
        out = [arrays.decode(h, f.buffer) for h, f in zip(reply.data.arrays, frames)]
        if origin == "upper":
            for l in out:
                if l.data.ndim >= 2:
                    l.data = l.data[..., ::-1, :]
                l.origin = "upper"
        elif origin != "lower":
            raise ValueError("origin must be 'lower' or 'upper'")
        return out

    def header(self, layer: str = "") -> Union[List[Tuple[str, str, str]], Dict[str, List[Tuple[str, str, str]]]]:
        """The header records (key, value, comment) of a one-layer target
        (or of `layer`), without fetching its pixels; for several layers a
        {layer name: records} dict."""
        request = pb.Request()
        request.get_data.target = self.name
        request.get_data.layer = layer
        request.get_data.header_only = True
        reply, _ = self.viewer._call(request)
        records = {h.name: [(m.key, m.value, m.comment) for m in h.metadata] for h in reply.data.arrays}
        if len(reply.data.arrays) == 1:
            return next(iter(records.values()))
        return records

    def data(
        self, layer: str = "", origin: str = "lower", plane: Optional[int] = None
    ) -> Union[np.ndarray, Dict[str, np.ndarray]]:
        """The array of a one-layer target (or of `layer`); otherwise a
        {layer name: array} dict. plane=n returns only that plane of a cube
        (e.g. plane=t.view().plane for the one on screen)."""
        ls = self.layers(layer, origin, plane)
        if len(ls) == 1:
            return ls[0].data
        return {l.name: l.data for l in ls}

    def set_display(
        self,
        *,
        levels: Optional[Tuple[float, float]] = None,
        auto_levels: Optional[str] = None,
        stretch: Optional[str] = None,
        colormap: Optional[str] = None,
        percent: Optional[Tuple[float, float]] = None,
        contrast: Optional[float] = None,
        sigma: Optional[float] = None,
        levels_roi: Optional[str] = None,
        color_contrast: Optional[float] = None,
        color_bias: Optional[float] = None,
    ) -> None:
        """levels=(low, high), or auto_levels: "percentile" (percent=(low,
        high), default (0.5, 99.5)), "minmax", "zscale" (as ds9; contrast,
        default 0.25, larger narrows the levels) or "sigma" (median ± sigma·σ
        after clipping outliers; sigma default 3). Unset parameters take
        these defaults, not the viewer's own choice. levels_roi="roi1" takes
        the auto levels from only that ROI's pixels.
        stretch: linear, sqrt, log, asinh; colormap: a preset name (grey,
        viridis, inferno, magma, plasma, thermal, flame, bipolar) or one of
        your own (Viewer.colormaps() lists them), with "_r" to reverse it
        ("grey_r": brighter values darker).
        color_contrast and color_bias: the colour map's contrast and bias,
        applied after the stretch as in ds9 (a stretched value s in [0, 1]
        gets the colour at (s - bias) * contrast + 0.5); contrast must be
        above 0, and contrast 1 with bias 0.5 changes nothing. Unlike
        `contrast` (ZScale's), they leave the levels alone. Unset: kept."""
        request = pb.Request()
        s = request.set_display
        s.target = self.name
        if levels is not None:
            s.level_low, s.level_high = (float(v) for v in levels)
        s.auto_levels = auto_levels or ""
        s.stretch = stretch or ""
        s.colormap = colormap or ""
        if percent is not None:
            s.percent_low, s.percent_high = (float(v) for v in percent)
        if contrast is not None:
            s.contrast = float(contrast)
        if sigma is not None:
            s.sigma = float(sigma)
        s.levels_roi = levels_roi or ""
        if color_contrast is not None:
            s.color_contrast = float(color_contrast)
        if color_bias is not None:
            s.color_bias = float(color_bias)
        self.viewer._call(request)

    def view(self) -> View:
        """Centre, zoom, visible area and plane in the viewer."""
        request = pb.Request()
        request.get_view.target = self.name
        reply, _ = self.viewer._call(request)
        return View._from_pb(reply.view)

    def set_view(
        self,
        center: Optional[Tuple[float, float]] = None,
        zoom: Optional[float] = None,
        *,
        fit: bool = False,
        plane: Optional[int] = None,
    ) -> View:
        """Pans to `center` (x, y pixel indices, y = 0 at the bottom), sets
        `zoom` (screen pixels per image pixel; 1 = one to one), zooms to fit
        (`fit=True`; a centre may be given too) and/or shows cube `plane`.
        Unset values are kept. Applies at once if the target is on screen,
        otherwise when it is next shown. Returns the new view."""
        request = pb.Request()
        s = request.set_view
        s.target = self.name
        if center is not None:
            s.center_x, s.center_y = (float(c) for c in center)
        if zoom is not None:
            s.zoom = float(zoom)
        s.fit = bool(fit)
        if plane is not None:
            s.plane = _plane(plane)
        reply, _ = self.viewer._call(request)
        return View._from_pb(reply.view)

    def set_levels(self, low: float, high: float) -> None:
        self.set_display(levels=(low, high))

    def set_stretch(self, stretch: str) -> None:
        self.set_display(stretch=stretch)

    def set_colormap(self, colormap: str) -> None:
        self.set_display(colormap=colormap)

    def set_contrast_bias(self, contrast: float = 1.0, bias: float = 0.5) -> None:
        """The colour map's contrast and bias, as ds9's (see set_display);
        no arguments resets them."""
        self.set_display(color_contrast=contrast, color_bias=bias)

    # --- trims, turns and world settings ------------------------------------------

    def frame_settings(self) -> FrameSettings:
        """Trims, layer turns and world settings, and the world coordinates
        they give. On screen, they are what the window shows."""
        request = pb.Request()
        request.get_frame_settings.target = self.name
        reply, _ = self.viewer._call(request)
        return FrameSettings._from_pb(reply.frame_settings)

    def _set_frame_settings(
        self,
        *,
        world: Union[None, LinearWorld, WorldSettings] = None,
        trims: Optional[Sequence[Tuple[str, str]]] = None,
        turns: Optional[Mapping[str, Union[str, Sequence[Sequence[int]]]]] = None,
    ) -> FrameSettings:
        request = pb.Request()
        s = request.set_frame_settings
        s.target = self.name
        if world is not None:
            if isinstance(world, LinearWorld):
                world = WorldSettings(manual=world)
            if not isinstance(world, WorldSettings):
                raise TypeError("world must be a LinearWorld or a WorldSettings")
            world._to_pb(s.settings.world)
        if trims is not None:
            s.settings.trims.SetInParent()
            for mode, region in trims:
                if mode not in _TRIM_MODES:
                    raise ValueError(f"trim mode {mode!r} is not 'only' or 'without'")
                t = s.settings.trims.trims.add()
                t.mode = _TRIM_MODES[mode]
                t.region = str(region)
        if turns is not None:
            s.settings.turns.SetInParent()
            for layer, value in turns.items():
                (a, b), (c, d) = _turn(value)
                t = s.settings.turns.turns.add()
                t.layer = str(layer)
                t.a, t.b, t.c, t.d = a, b, c, d
        reply, _ = self.viewer._call(request)
        return FrameSettings._from_pb(reply.frame_settings)

    def world(self) -> World:
        """The world coordinates and the settings they come from."""
        return self.frame_settings().world

    def set_world(
        self, manual: Optional[LinearWorld] = None, *, use_header: bool = True, alt: str = ""
    ) -> World:
        """Sets where world coordinates come from: a map set by hand
        (`manual`, e.g. LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm")),
        else the header's WCS (unless use_header=False), description `alt`.
        Applies at once if the target is on screen, otherwise when it is
        shown. Returns the world coordinates that gives."""
        return self._set_frame_settings(world=WorldSettings(manual, use_header, alt)).world

    def trims(self) -> Optional[List[Tuple[str, str]]]:
        """The trim steps, e.g. [("only", "DATASEC")]; None if never set."""
        return self.frame_settings().trims

    def set_trims(self, steps: Sequence[Tuple[str, str]]) -> FrameSettings:
        """Trims what each layer shows, step by step: ("only", region) shows
        only the region (e.g. "DATASEC"), ("without", region) cuts it off
        the edge (e.g. "BIASSEC"). [] shows everything again."""
        return self._set_frame_settings(trims=list(steps))

    def orientation(self) -> Dict[str, Turn]:
        """The turned layers' turns by layer name; {} if none."""
        return self.frame_settings().turns or {}

    def set_turns(self, turns: Mapping[str, Union[str, Sequence[Sequence[int]]]]) -> FrameSettings:
        """Replaces every layer's turn: {layer name: turn}, a turn being
        "flip_h", "flip_v", "left", "right" or a matrix ((a, b), (c, d)).
        Layers left out are not turned."""
        return self._set_frame_settings(turns=turns)

    def orient(self, step: Union[str, Sequence[Sequence[int]]],
               layers: Optional[Sequence[str]] = None) -> FrameSettings:
        """Flips or turns layers (all if `layers` is None) one more `step`:
        "flip_h", "flip_v", "left" or "right"."""
        m = _turn(step)
        turns = dict(self.orientation())
        for layer in self._layer_keys() if layers is None else layers:
            total = _compose(m, turns.get(layer, _IDENTITY))
            if total == _IDENTITY:
                turns.pop(layer, None)
            else:
                turns[layer] = total
        return self.set_turns(turns)

    def reset_orientation(self, layers: Optional[Sequence[str]] = None) -> FrameSettings:
        """Undoes the turns of these layers (all if None)."""
        if layers is None:
            return self.set_turns({})
        turns = {k: v for k, v in self.orientation().items() if k not in set(layers)}
        return self.set_turns(turns)

    def _layer_keys(self) -> List[str]:
        """Layer names as turns are kept: "#<index>" for an unnamed layer."""
        return [name or f"#{i}" for i, name in enumerate(self.info().layers)]

    def add_regions(self, regions: Union[Region, Sequence[Region]], replace: bool = False) -> None:
        """Draws regions over the target; replace=True removes earlier ones
        added through the API."""
        if isinstance(regions, Region):
            regions = [regions]
        request = pb.Request()
        request.add_regions.target = self.name
        request.add_regions.replace = replace
        for r in regions:
            r._to_pb(request.add_regions.regions.add())
        self.viewer._call(request)

    def close(self) -> None:
        request = pb.Request()
        request.close_target.target = self.name
        self.viewer._call(request)

    # --- tiles (pulling from a server) ----------------------------------------------

    _MAX_TILES = 64   # per get_tiles request

    def geometry(self) -> Geometry:
        """The layers' shapes, dtypes, metadata and placement, and the
        pyramid's tile size, without pixels."""
        request = pb.Request()
        request.get_geometry.target = self.name
        reply, _ = self.viewer._call(request)
        g = reply.geometry
        return Geometry(int(g.tile_size), [LayerGeometry._from_pb(l, g.tile_size) for l in g.layers])

    def tiles(
        self,
        level: int,
        tiles: Sequence[Tuple[int, int]],
        *,
        layer: str = "",
        plane: int = 0,
        downsample: str = "mean",
    ) -> Dict[Tuple[int, int], np.ndarray]:
        """Tiles of a layer's resolution pyramid, {(tx, ty): array}. Level 0
        is full resolution, in the layer's dtype; each higher level halves
        the one below (float32, NaN for no data). Tile (tx, ty) starts at
        (tx, ty) * tile_size of its level, row 0 at the bottom; edge tiles
        are smaller. Pixels are those of geometry().layer(...).shown."""
        out: Dict[Tuple[int, int], np.ndarray] = {}
        wanted = [(int(tx), int(ty)) for tx, ty in tiles]
        for start in range(0, len(wanted), self._MAX_TILES):
            request = pb.Request()
            t = request.get_tiles
            t.target = self.name
            t.layer = layer
            t.plane = _plane(plane)
            t.level = int(level)
            t.downsample = "" if downsample == "mean" else downsample
            for tx, ty in wanted[start:start + self._MAX_TILES]:
                t.tiles.add(tx=tx, ty=ty)
            reply, frames = self.viewer._call(request)
            headers = reply.tiles.arrays
            if len(frames) != len(headers) or len(headers) != len(reply.tiles.tiles):
                raise FVoyagerError("internal", "reply has a different number of tiles and buffers")
            for address, h, f in zip(reply.tiles.tiles, headers, frames):
                out[(int(address.tx), int(address.ty))] = arrays.decode(h, f.buffer).data
        return out

    def pyramid_level(self, level: int, *, layer: str = "", plane: int = 0, downsample: str = "mean") -> np.ndarray:
        """A whole pyramid level of a layer as one array (row 0 at the
        bottom): e.g. a coarse overview of an image too large to fetch,
        level=len(geometry().layer().levels) - 1 being the smallest."""
        g = self.geometry().layer(layer)
        levels = g.levels
        if not 0 <= level < len(levels):
            raise ValueError(f"level must be in 0..{len(levels) - 1}")
        w, h = levels[level]
        nx, ny = g.tile_grid(level)
        dtype = g.dtype.newbyteorder("=") if level == 0 else np.dtype(np.float32)
        out = np.empty((h, w), dtype=dtype)
        got = self.tiles(level, [(tx, ty) for ty in range(ny) for tx in range(nx)],
                         layer=g.name, plane=plane, downsample=downsample)
        ts = g.tile_size
        for (tx, ty), tile in got.items():
            out[ty * ts:ty * ts + tile.shape[0], tx * ts:tx * ts + tile.shape[1]] = tile
        return out

    # --- analyses computed by the server ----------------------------------------
    #
    # These run where the pixels are, so they suit targets opened on a
    # fvoyager-server (open_file()). `visible` names the layers counted
    # (default: all); `plane` is the cube plane.

    def _query(self, q: "pb.FrameQuery", plane: int, visible: Optional[Sequence[str]],
               area: Optional[AreaLike] = None) -> None:
        q.target = self.name
        q.plane = _plane(plane)
        if area is not None:
            _area_region(area)._to_pb(q.area)
        if visible is not None:
            names = self.info().layers
            wanted = set(visible)
            unknown = wanted - set(names)
            if unknown:
                raise ValueError(f"no layers named {sorted(unknown)}; the target has {names}")
            for name in names:
                q.layers.add(name=name, visible=name in wanted)

    def histogram(
        self,
        bins: Union[int, str] = "fd",
        *,
        bin_width: Optional[float] = None,
        entropy_m: Optional[float] = None,
        low: Optional[float] = None,
        high: Optional[float] = None,
        cumulative: bool = False,
        area: Optional[AreaLike] = None,
        plane: int = 0,
        visible: Optional[Sequence[str]] = None,
    ) -> Histogram:
        """Histogram of the valid pixels (NaN and blank left out), computed
        by the server. `bins`: a count or a rule ("fd"/"auto", "scott",
        "doane", "entropy", "sturges", "rice", "sqrt", "integer");
        `bin_width` fixed-width bins instead. The range is the data's
        min/max unless `low`/`high` are given. `area`: a Region, an Roi or
        pixels (x0, x1, y0, y1); default the whole frame."""
        request = pb.Request()
        r = request.get_histogram
        self._query(r.query, plane, visible, area)
        if bin_width is not None:
            r.rule, r.width = "width", float(bin_width)
        elif isinstance(bins, (int, np.integer)):
            r.rule, r.count = "count", int(bins)
        else:
            r.rule = "" if bins in ("fd", "auto") else str(bins)
        if entropy_m is not None:
            r.entropy_m = float(entropy_m)
        if low is not None:
            r.low = float(low)
        if high is not None:
            r.high = float(high)
        r.cumulative = cumulative
        reply, _ = self.viewer._call(request)
        h = reply.histogram
        return Histogram(
            edges=np.asarray(h.edges, dtype=np.float64),
            counts=np.asarray(h.counts, dtype=np.float64),
            source="image" if area is None else "area",
            target=self.name,
            plane=int(plane),
            low=h.low,
            high=h.high,
            range="data" if low is None and high is None else "manual",
            log=False,
            cumulative=h.cumulative,
            below=int(h.below),
            above=int(h.above),
            total=int(h.total),
            bin_rule=r.rule or "fd",
            bin_width=float(bin_width) if bin_width is not None else float("nan"),
            widened=h.widened,
            entropy_m=float(entropy_m) if entropy_m is not None else float("nan"),
        )

    def profile(
        self,
        start: Tuple[float, float],
        end: Tuple[float, float],
        *,
        width: float = 1.0,
        reduce: str = "mean",
        plane: int = 0,
        visible: Optional[Sequence[str]] = None,
    ) -> Profile:
        """Values along the line from `start` to `end` (frame coordinates,
        pixel centres at integers), one sample per unit step, each reducing
        `width` points across the line ("mean" or "median")."""
        if reduce not in ("mean", "median"):
            raise ValueError("reduce must be 'mean' or 'median'")
        request = pb.Request()
        r = request.get_profile
        self._query(r.query, plane, visible)
        (r.x0, r.y0), (r.x1, r.y1) = (tuple(float(v) for v in start), tuple(float(v) for v in end))
        r.width = float(width)
        r.reduce = reduce
        reply, _ = self.viewer._call(request)
        p = reply.profile
        return Profile(
            distance=np.asarray(p.distance, dtype=np.float64),
            x=np.asarray(p.x, dtype=np.float64),
            y=np.asarray(p.y, dtype=np.float64),
            value=np.asarray(p.value, dtype=np.float64),
            count=np.asarray(p.count, dtype=np.int64),
        )

    def raster(
        self,
        area: Optional[AreaLike] = None,
        *,
        plane: int = 0,
        visible: Optional[Sequence[str]] = None,
        max_pixels: int = 0,
    ) -> Raster:
        """The visible layers' pixels on the frame grid within `area`
        (default: everything), as float64 with NaN where no layer has data.
        The server refuses large rasters ("bad_request"; 8 M pixels by
        default, or `max_pixels`): use pyramid_level() for an overview."""
        request = pb.Request()
        r = request.get_raster
        self._query(r.query, plane, visible, area)
        r.max_pixels = int(max_pixels)
        reply, frames = self.viewer._call(request)
        x = reply.raster
        if x.HasField("array"):
            if len(frames) != 1:
                raise FVoyagerError("internal", "raster reply without its buffer")
            data = arrays.decode(x.array, frames[0].buffer).data
        else:
            data = np.empty((0, 0), dtype=np.float64)
        return Raster(data, int(x.x0), int(x.y0), int(x.valid))

    def _spectral(self, quantity: str, area: Optional[AreaLike], plane: int, visible: Optional[Sequence[str]],
                  method: str, average: str, segment: int, overlap: float, window: str,
                  subtract_mean: bool) -> Tuple[np.ndarray, Dict[str, Any]]:
        if segment < 2:
            raise ValueError("segment must be at least 2")
        request = pb.Request()
        r = request.get_spectral
        self._query(r.query, plane, visible, area)
        r.quantity, r.method, r.average, r.window = quantity, method, average, window
        r.keep_mean = not subtract_mean
        r.segment = int(segment)
        r.overlap = float(overlap)
        reply, frames = self.viewer._call(request, timeout=_SPECTRAL_TIMEOUT)
        x = reply.spectral
        if not x.HasField("array") or len(frames) != 1:
            raise FVoyagerError("internal", "spectral reply without its buffer")
        return arrays.decode(x.array, frames[0].buffer).data, {
            "kind": "2d",
            "method": method,
            "average": average,
            "segments": int(x.segments),
            "overlap": float(overlap) if method == "welch" else 0.0,
            "window": window,
            "subtract_mean": subtract_mean,
            "source": "image" if area is None else "area",
            "title": self.name,
            "x0": int(x.x0),
            "y0": int(x.y0),
            "valid": int(x.valid),
            "area": (int(x.height), int(x.width)),
        }

    def psd(
        self,
        area: Optional[AreaLike] = None,
        *,
        method: str = "periodogram",
        average: str = "mean",
        segment: int = 256,
        overlap: float = 0.5,
        window: str = "none",
        subtract_mean: bool = True,
        plane: int = 0,
        visible: Optional[Sequence[str]] = None,
    ) -> PowerSpectrum:
        """The 2-D power spectral density of the visible layers within `area`
        (default: everything), computed by the server; the settings are those
        of Viewer.psd(), but nothing is chosen for you: give Welch's method its
        window (window="hann"). The server refuses results over 8 M pixels:
        average over segments."""
        density, fields = self._spectral("psd", area, plane, visible, method, average, segment, overlap, window,
                                         subtract_mean)
        return PowerSpectrum(density=density, fx=_centred(density.shape[1]) / density.shape[1],
                             fy=_centred(density.shape[0]) / density.shape[0], **fields)

    def autocorrelation(
        self,
        area: Optional[AreaLike] = None,
        *,
        method: str = "periodogram",
        average: str = "mean",
        segment: int = 256,
        overlap: float = 0.5,
        window: str = "none",
        subtract_mean: bool = True,
        plane: int = 0,
        visible: Optional[Sequence[str]] = None,
    ) -> Autocorrelation:
        """The 2-D autocorrelation, with the arguments of psd()."""
        covariance, fields = self._spectral("autocovariance", area, plane, visible, method, average, segment, overlap,
                                            window, subtract_mean)
        return Autocorrelation(covariance=covariance, lag_x=_centred(covariance.shape[1]),
                               lag_y=_centred(covariance.shape[0]), **fields)

    def area_stats(
        self, area: AreaLike, *, plane: int = 0, visible: Optional[Sequence[str]] = None
    ) -> RoiStats:
        """Statistics of the valid pixels inside `area` (a Region, an Roi or
        pixels (x0, x1, y0, y1)), as the ROI panel computes them, without
        storing an ROI."""
        request = pb.Request()
        r = request.get_area_stats
        self._query(r.query, plane, visible)
        _area_region(area)._to_pb(r.roi)
        reply, _ = self.viewer._call(request)
        return RoiStats._from_pb(reply.roi_stats)

    # --- ROIs -------------------------------------------------------------------

    def rois(self) -> List[Region]:
        """The ROIs: rectangles, circles and ellipses drawn in the viewer or
        set from Python."""
        return [r for r in self.regions() if r.source == "roi"]

    def roi(self, name: str) -> "Roi":
        """A handle on the ROI `name` (it is looked up on each call)."""
        return Roi(self, name)

    def set_roi(self, region: Region) -> "Roi":
        """Creates an ROI, or moves/resizes the one with `region.name`; an
        empty name gets the next free "roiN". The region must be an
        unrotated rectangle (edges are snapped to whole pixels), a circle or
        an ellipse (centre and radii snapped to half pixels). A region's
        default (green) colour means the ROI colour."""
        request = pb.Request()
        request.set_roi.target = self.name
        region._to_pb(request.set_roi.roi)
        request.set_roi.roi.source = "roi"
        reply, _ = self.viewer._call(request)
        return Roi(self, reply.regions.regions[0].name)

    def add_roi(
        self,
        x0: int,
        x1: int,
        y0: int,
        y1: int,
        name: str = "",
        color: Optional[Tuple[int, ...]] = None,
        *,
        line_style: Optional[str] = None,
        line_width: Optional[float] = None,
        fill: Union[None, bool, Tuple[int, ...]] = None,
        opacity: Optional[float] = None,
    ) -> "Roi":
        """ROI over pixels [x0, x1] x [y0, y1] (0-based, inclusive; y = 0 is the
        bottom row as shown). Same name as an existing ROI: moves it, keeping
        its colour and style unless given. A new one without a `color` gets
        one the others do not have. Style as in Roi.set_style()."""
        region = Region.from_pixels(name, x0, x1, y0, y1, source="roi")
        if color is not None:
            region.color = _rgba(color)
        if line_style is not None:
            region.line_style = _line_style(line_style) or "solid"
        if line_width is not None:
            if not line_width > 0:
                raise ValueError("line_width must be > 0")
            region.line_width = float(line_width)
        roi = self.set_roi(region)
        if fill is not None or opacity is not None:
            # After storing, so "the outline's colour" is the ROI's actual one.
            roi.set_style(fill=True if fill is None else fill, opacity=opacity)
        return roi

    def remove_roi(self, name: str) -> None:
        if not name:
            raise ValueError("an ROI name is required (clear_rois() removes all)")
        self._remove_rois(name)

    def clear_rois(self) -> None:
        self._remove_rois("")

    def _remove_rois(self, name: str) -> None:
        request = pb.Request()
        request.remove_roi.target = self.name
        request.remove_roi.name = name
        self.viewer._call(request)


class Roi:
    """An ROI of a target, by name. Geometry and data are fetched from the
    viewer on each call, so they follow edits made there.

        r = v.frame().roi("roi1")
        r.region().pixels          # (x0, x1, y0, y1), inclusive
        r.region().size            # (width, height) in pixels
        r.data()                   # numpy cut-out (dict for several layers)
        r.mask()                   # True where a pixel is inside
        r.stats()                  # RoiStats on plane 0

    A circle's or ellipse's cut-out is its bounding box; `mask()` says
    which of its pixels are inside, which are those `stats()` counts.
    """

    def __init__(self, target: Target, name: str):
        self.target = target
        self.name = name

    def __repr__(self) -> str:
        return f"<fvoyager.Roi {self.name!r} of {self.target!r}>"

    def region(self) -> Region:
        for r in self.target.rois():
            if r.name == self.name:
                return r
        raise FVoyagerError("not_found", f"no ROI named {self.name!r}")

    @property
    def bounds(self) -> Tuple[float, float, float, float]:
        """Pixel edges in frame coordinates: (x_min, x_max, y_min, y_max)."""
        return self.region().bounds

    @property
    def pixels(self) -> Tuple[int, int, int, int]:
        """The pixels covered, inclusive: (x0, x1, y0, y1)."""
        return self.region().pixels

    @property
    def size(self) -> Tuple[int, int]:
        """(width, height) in pixels."""
        w, h = self.region().size
        return (int(round(w)), int(round(h)))

    def layers(self, origin: str = "lower", plane: Optional[int] = None) -> List[Layer]:
        """Cut-outs with metadata, one per layer the ROI covers (all planes,
        or only `plane`); each Layer's transform places it in frame
        coordinates."""
        request = pb.Request()
        request.get_roi_data.target = self.target.name
        request.get_roi_data.roi = self.name
        if plane is not None:
            request.get_roi_data.plane = _plane(plane)
        reply, frames = self.target.viewer._call(request)
        out = [arrays.decode(h, f.buffer) for h, f in zip(reply.data.arrays, frames)]
        if origin == "upper":
            for l in out:
                if l.data.ndim >= 2:
                    l.data = l.data[..., ::-1, :]
                l.origin = "upper"
        elif origin != "lower":
            raise ValueError("origin must be 'lower' or 'upper'")
        return out

    def data(self, origin: str = "lower", plane: Optional[int] = None) -> Union[np.ndarray, Dict[str, np.ndarray]]:
        """The ROI's pixels: an array, or {layer name: array} if it spans
        layers; all planes, or only `plane`. For a circle or ellipse, the
        bounding box: see `mask()`."""
        ls = self.layers(origin, plane)
        if len(ls) == 1:
            return ls[0].data
        return {l.name: l.data for l in ls}

    def mask(self, origin: str = "lower") -> Union[np.ndarray, Dict[str, np.ndarray]]:
        """Which pixels of `data()` are inside the ROI (their centres are):
        a 2-D bool array the shape of a plane of the cut-out, or {layer name:
        array}, like `data()`. All True for a rectangle. Use it as
        `data()[..., mask]`, or `np.where(mask, data(), np.nan)`."""
        region = self.region()
        masks = {}
        for l in self.layers(origin, plane=0):
            h, w = l.data.shape[-2:]
            row, col = np.mgrid[0:h, 0:w].astype(float)
            if origin == "upper":
                row = (h - 1) - row
            a, b, c, d, tx, ty = l.transform if l.transform is not None else (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            masks[l.name] = region.contains(a * col + b * row + tx, c * col + d * row + ty)
        if len(masks) == 1:
            return next(iter(masks.values()))
        return masks

    def stats(self, plane: int = 0) -> RoiStats:
        request = pb.Request()
        request.get_roi_stats.target = self.target.name
        request.get_roi_stats.roi = self.name
        request.get_roi_stats.plane = plane
        reply, _ = self.target.viewer._call(request)
        return RoiStats._from_pb(reply.roi_stats)

    def move_to(self, x0: int, x1: int, y0: int, y1: int) -> "Roi":
        """New pixel range [x0, x1] x [y0, y1], keeping name, colour and
        style. A rectangle only: move a circle or ellipse with `set_roi`."""
        if self.region().shape != "rectangle":
            raise ValueError(f"ROI {self.name!r} is not a rectangle: move it with set_roi()")
        return self.target.add_roi(x0, x1, y0, y1, name=self.name)

    def set_style(
        self,
        color: Optional[Tuple[int, ...]] = None,
        line_style: Optional[str] = None,
        line_width: Optional[float] = None,
        fill: Union[None, bool, Tuple[int, ...]] = None,
        opacity: Optional[float] = None,
    ) -> "Roi":
        """Changes how the ROI is drawn; arguments left as None stay as
        they are. `line_style` "solid", "dashed", "dotted" or "dash-dot";
        `line_width` in screen pixels; `fill` an (r, g, b) or (r, g, b, a)
        colour, True for the outline's colour, or False for none; `opacity`
        (0 to 1) of the fill (default 0.25 when a fill is first set)."""
        region = self.region()
        if color is not None:
            region.color = _rgba(color)
        if line_style is not None:
            region.line_style = _line_style(line_style) or "solid"
        if line_width is not None:
            if not line_width > 0:
                raise ValueError("line_width must be > 0")
            region.line_width = float(line_width)
        region.fill = _fill(region, fill, opacity)
        return self.target.set_roi(region)

    def remove(self) -> None:
        self.target.remove_roi(self.name)


def _rgba(color: Sequence[int], alpha: int = 255) -> Tuple[int, int, int, int]:
    c = [int(v) for v in color]
    if len(c) == 3:
        c.append(alpha)
    if len(c) != 4 or not all(0 <= v <= 255 for v in c):
        raise ValueError("a colour is (r, g, b) or (r, g, b, a) with values 0-255")
    return (c[0], c[1], c[2], c[3])


def _fill(
    region: Region, fill: Union[None, bool, Sequence[int]], opacity: Optional[float]
) -> Optional[Tuple[int, int, int, int]]:
    """The fill for set_style/add_roi: None keeps `region.fill`; False
    removes it (alpha 0); True is the outline colour."""
    if opacity is not None and not 0 <= opacity <= 1:
        raise ValueError("opacity must be between 0 and 1")
    alpha = None if opacity is None else int(round(opacity * 255))
    if fill is False:
        return (0, 0, 0, 0)
    if fill is None:
        if region.fill is None or alpha is None:
            return region.fill if alpha is None else (*region.color[:3], alpha)
        return (*region.fill[:3], alpha)
    base = region.color[:3] if fill is True else _rgba(fill)[:3]
    if alpha is None:
        given = _rgba(fill)[3] if fill is not True and len(fill) == 4 else None
        alpha = given if given is not None else (region.fill[3] if region.fill else 64)
    return (base[0], base[1], base[2], alpha)


def _plane(plane: int) -> int:
    p = int(plane)
    if p < 0:
        raise ValueError("plane must be >= 0")
    return p


def _area_region(area: AreaLike) -> Region:
    if isinstance(area, Region):
        return area
    if isinstance(area, Roi):
        return area.region()
    if isinstance(area, (tuple, list)) and len(area) == 4:
        x0, x1, y0, y1 = (int(v) for v in area)
        return Region.from_pixels("", x0, x1, y0, y1)
    raise TypeError("area must be a Region, an Roi or pixels (x0, x1, y0, y1)")


def connect(
    name: Optional[str] = None,
    *,
    ssh: Optional[str] = None,
    runtime_dir: Optional[Union[str, Path]] = None,
    timeout: float = 10.0,
) -> Viewer:
    """Connects to a running viewer.

    name: a viewer name ("fvoyager", "fvoyager-2", ...); default: the most
        recently started viewer (a headless fvoyager-server only if no
        viewer is running).
    ssh: "user@host" to reach a viewer on another machine through an SSH
        tunnel (needs the `ssh` command and key-based login).
    runtime_dir: where to look for connection files (default: this machine's
        runtime directory, or the remote one with ssh).
    """
    if ssh:
        from .ssh import SshTunnel, remote_viewers

        info = choose_viewer(remote_viewers(ssh, runtime_dir), name)
        tunnel = SshTunnel(ssh, info)
        try:
            viewer = Viewer(tunnel.local_info, timeout=timeout, _tunnel=tunnel)
            viewer.hello()
        except BaseException:
            tunnel.close()
            raise
        return viewer
    info = choose_viewer(list_viewers(Path(runtime_dir) if runtime_dir else None), name)
    viewer = Viewer(info, timeout=timeout)
    try:
        hello = viewer.hello()
    except BaseException:
        viewer.close()
        raise
    if hello["protocol_version"] != PROTOCOL_VERSION:
        viewer.close()
        raise ConnectionError(
            f"viewer speaks protocol {hello['protocol_version']}, this client {PROTOCOL_VERSION}"
        )
    return viewer
