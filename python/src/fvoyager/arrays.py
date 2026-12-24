"""numpy arrays <-> ArrayHeader + raw buffer (docs/DESIGN.md §8).

Arrays are (rows, columns) or (planes, rows, columns) in numpy order. With
``origin="lower"`` (the default, as for FITS data and matplotlib's
``origin="lower"``) row 0 is the bottom of the image.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, List, Mapping, Optional, Sequence, Tuple, Union

import numpy as np

from ._proto import fvoyager_pb2 as pb

#: (a, b, c, d, tx, ty): x' = a x + b y + tx, y' = c x + d y + ty
Transform = Tuple[float, float, float, float, float, float]
#: Whole pixels (x0, x1, y0, y1), 0-based, inclusive.
PixelRect = Tuple[int, int, int, int]

MetadataLike = Union[None, Mapping[str, Any], Sequence[Tuple[str, Any]], Sequence[Tuple[str, Any, str]]]

_SUPPORTED_KINDS = "biufc"


@dataclass
class Layer:
    """One array of a target, with optional placement in the frame.
    `label` is drawn in the layer's outline (the viewer's Regions panel ▸
    Layers) instead of its name; "" = the name."""

    data: np.ndarray
    name: str = ""
    metadata: List[Tuple[str, str, str]] = field(default_factory=list)
    transform: Optional[Transform] = None
    crop: Optional[PixelRect] = None
    origin: str = "lower"
    label: str = ""


def translation(dx: float, dy: float) -> Transform:
    """Transform placing a layer's pixel (0, 0) at frame (dx, dy)."""
    return (1.0, 0.0, 0.0, 1.0, float(dx), float(dy))


def normalize_metadata(metadata: MetadataLike) -> List[Tuple[str, str, str]]:
    if metadata is None:
        return []
    items = metadata.items() if isinstance(metadata, Mapping) else metadata
    out = []
    for item in items:
        if len(item) == 2:
            key, value = item
            comment = ""
        else:
            key, value, comment = item
        if isinstance(value, bool):
            value = "T" if value else "F"
        out.append((str(key), str(value), str(comment)))
    return out


def prepare(array: Any) -> np.ndarray:
    """A C-contiguous array of a supported dtype (byte order may be either)."""
    a = np.asarray(array)
    if a.dtype.kind not in _SUPPORTED_KINDS:
        raise TypeError(f"unsupported dtype {a.dtype} (use bool, integer, float32/64 or complex64/128)")
    if a.dtype == np.float16:
        a = a.astype(np.float32)
    if a.dtype.kind == "f" and a.dtype.itemsize > 8:
        raise TypeError(f"unsupported dtype {a.dtype}")
    if a.ndim == 0:
        raise ValueError("cannot send a scalar")
    return np.ascontiguousarray(a)


def encode(layer: Layer, header: "pb.ArrayHeader") -> np.ndarray:
    """Fills `header`; returns the array whose buffer is to be sent."""
    a = prepare(layer.data)
    header.dtype = a.dtype.str
    header.shape.extend(int(n) for n in a.shape)
    header.name = layer.name
    header.label = layer.label
    for key, value, comment in normalize_metadata(layer.metadata):
        header.metadata.add(key=key, value=value, comment=comment)
    if layer.origin not in ("lower", "upper"):
        raise ValueError("origin must be 'lower' or 'upper'")
    header.origin = pb.ORIGIN_UPPER if layer.origin == "upper" else pb.ORIGIN_LOWER
    if layer.transform is not None:
        a_, b_, c_, d_, tx, ty = (float(v) for v in layer.transform)
        header.transform.CopyFrom(pb.Transform(a=a_, b=b_, c=c_, d=d_, tx=tx, ty=ty))
    if layer.crop is not None:
        x0, x1, y0, y1 = (int(v) for v in layer.crop)
        header.crop.CopyFrom(pb.PixelRect(x0=x0, x1=x1, y0=y0, y1=y1))
    return a


def decode(header: "pb.ArrayHeader", buffer: Any) -> Layer:
    """Layer from a header and a buffer (shared, not copied)."""
    dtype = np.dtype(header.dtype)
    shape = tuple(int(n) for n in header.shape)
    if header.strides:
        raise ValueError("strided arrays from the viewer are not supported")
    a = np.frombuffer(buffer, dtype=dtype, count=int(np.prod(shape))).reshape(shape)
    if header.origin == pb.ORIGIN_UPPER and a.ndim >= 2:
        a = a[..., ::-1, :]
    transform = None
    if header.HasField("transform"):
        t = header.transform
        transform = (t.a, t.b, t.c, t.d, t.tx, t.ty)
    crop = None
    if header.HasField("crop"):
        c = header.crop
        crop = (c.x0, c.x1, c.y0, c.y1)
    metadata = [(m.key, m.value, m.comment) for m in header.metadata]
    return Layer(data=a, name=header.name, metadata=metadata, transform=transform, crop=crop, label=header.label)
