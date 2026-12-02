"""lottie_arcade.doc — Lottie documents built from static shapes.

coffer parses the document and ThorVG rasterizes it; neither evaluates Lottie
expressions, so the arcade keeps every game rule in Python and redraws the
actor document each tick. Every value here is therefore static (``"a": 0``):
no keyframes, no markers, no assets.
"""

from __future__ import annotations

FRAME_END = 60
VERSION = "5.9.1"


def rgb(value: str) -> list[float]:
    """``"#rrggbb"`` → Lottie colour ``[r, g, b, 1.0]``."""
    value = value.lstrip("#")
    return [
        int(value[0:2], 16) / 255.0,
        int(value[2:4], 16) / 255.0,
        int(value[4:6], 16) / 255.0,
        1.0,
    ]


def _val(k):
    return {"a": 0, "k": k}


def _fill(color, opacity=100.0):
    return {"ty": "fl", "c": _val(color), "o": _val(opacity), "r": 1}


def _stroke(color, width, opacity=100.0):
    return {
        "ty": "st",
        "c": _val(color),
        "o": _val(opacity),
        "w": _val(width),
        "lc": 2,
        "lj": 2,
    }


def _transform(x, y, rotation=0.0, opacity=100.0):
    return {
        "ty": "tr",
        "p": _val([x, y]),
        "a": _val([0, 0]),
        "s": _val([100, 100]),
        "r": _val(rotation),
        "o": _val(opacity),
    }


def rect(x, y, w, h, color, radius=0.0, opacity=100.0, rotation=0.0):
    """A rounded rectangle centred on ``(x, y)``."""
    return {
        "ty": "gr",
        "it": [
            {
                "ty": "rc",
                "d": 1,
                "s": _val([w, h]),
                "p": _val([0, 0]),
                "r": _val(radius),
            },
            _fill(color, opacity),
            _transform(x, y, rotation),
        ],
    }


def ellipse(x, y, rx, ry, color, opacity=100.0, rotation=0.0):
    """A filled ellipse centred on ``(x, y)``."""
    return {
        "ty": "gr",
        "it": [
            {"ty": "el", "d": 1, "s": _val([rx * 2, ry * 2]), "p": _val([0, 0])},
            _fill(color, opacity),
            _transform(x, y, rotation),
        ],
    }


def ring(x, y, rx, ry, width, color, opacity=100.0, rotation=0.0):
    """An unfilled ellipse: a stroke of ``width`` on an ``rx``/``ry`` outline."""
    return {
        "ty": "gr",
        "it": [
            {"ty": "el", "d": 1, "s": _val([rx * 2, ry * 2]), "p": _val([0, 0])},
            _stroke(color, width, opacity),
            _transform(x, y, rotation),
        ],
    }


def gradient_rect(x, y, w, h, stops, opacity=100.0):
    """A vertical linear gradient over a rectangle, ``stops`` = [(pos, colour)]."""
    k: list[float] = []
    for pos, color in stops:
        k.extend([pos, color[0], color[1], color[2]])
    return {
        "ty": "gr",
        "it": [
            {
                "ty": "rc",
                "d": 1,
                "s": _val([w, h]),
                "p": _val([0, 0]),
                "r": _val(0),
            },
            {
                "ty": "gf",
                "o": _val(opacity),
                "r": 1,
                "bm": 0,
                "g": {"p": len(stops), "k": _val(k)},
                "s": _val([x, y - h / 2]),
                "e": _val([x, y + h / 2]),
                "t": 1,
            },
            _transform(x, y),
        ],
    }


def shape_layer(groups, name, ind=1):
    """One shape layer holding every group.

    Lottie lists shapes top-first, the opposite of painter order, so the
    caller passes groups back-to-front and they are reversed here.
    """
    return {
        "ddd": 0,
        "ind": ind,
        "ty": 4,
        "nm": name,
        "sr": 1,
        "ks": {
            "o": _val(100),
            "r": _val(0),
            "p": _val([0, 0, 0]),
            "a": _val([0, 0, 0]),
            "s": _val([100, 100, 100]),
        },
        "ao": 0,
        "shapes": list(reversed(groups)),
        "ip": 0,
        "op": FRAME_END,
        "st": 0,
        "bm": 0,
    }


def document(width, height, layers):
    """A complete Lottie document with no assets and no animation."""
    return {
        "v": VERSION,
        "fr": 60,
        "ip": 0,
        "op": FRAME_END,
        "w": width,
        "h": height,
        "ddd": 0,
        "assets": [],
        "layers": layers,
    }
