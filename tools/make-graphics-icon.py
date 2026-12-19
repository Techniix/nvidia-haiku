#!/usr/bin/env python3
"""Writes the Graphics preferences' vector icon (HVIF) as an rdef resource.

The icon is described here as shapes on Haiku's 64 x 64 icon grid and
encoded as Haiku's flat icon format (src/libs/icon/flat_icon in Haiku:
FlatIconFormat.cpp and Icon-O-Matic's FlatIconExporter.cpp), so it can be
changed in this file instead of as bytes. A graphics card from the front:
mounting bracket, shroud with a fan, contacts. No vendor marks.

Quasar Setup's icon is the same card, smaller, with a round install badge
(a down arrow) in front.

Run it after changing the shapes; it rewrites the vector_icon resources in
GraphicsPrefs/GraphicsPrefs.rdef and QuasarSetup/QuasarSetup.rdef:

    python3 tools/make-graphics-icon.py

Copyright 2026, Quasar contributors. MIT licence.
"""

import math
import os
import re
import struct
import sys

# --- encoding (FlatIconFormat.cpp) -------------------------------------

STYLE_GRADIENT = 2
STYLE_COLOR_NO_ALPHA = 3
GRADIENT_LINEAR = 0
GRADIENT_RADIAL = 1
GRADIENT_FLAG_TRANSFORM = 1 << 1
GRADIENT_FLAG_NO_ALPHA = 1 << 2
PATH_CLOSED = 1 << 1
PATH_NO_CURVES = 1 << 3
SHAPE_PATH_SOURCE = 10


def coord(v):
    """write_coord(): one byte for whole numbers in [-32, 95], else two."""
    v = max(-128.0, min(192.0, v))
    if float(v).is_integer() and -32 <= v <= 95:
        return bytes([int(v) + 32])
    value = int((v + 128.0) * 102.0) | 0x8000
    return bytes([value >> 8, value & 0xFF])


def float24(v):
    """write_float_24(): 1 sign, 6 exponent, 17 mantissa bits."""
    bits = struct.unpack("<I", struct.pack("<f", v))[0]
    sign = bits >> 31
    exponent = ((bits >> 23) & 0xFF) - 127
    mantissa = bits & 0x7FFFFF
    if exponent >= 32 or exponent < -32:
        return b"\0\0\0"
    short = (sign << 23) | ((exponent + 32) << 17) | (mantissa >> 6)
    return bytes([short >> 16, (short >> 8) & 0xFF, short & 0xFF])


# Where the shapes go: every coordinate is scaled by XFORM[0] and moved by
# (XFORM[1], XFORM[2]), so the card can be drawn smaller in Setup's icon.
XFORM = [1.0, 0.0, 0.0]


def tx(x):
    return x * XFORM[0] + XFORM[1]


def ty(y):
    return y * XFORM[0] + XFORM[2]


def rgb(text):
    return tuple(int(text[i:i + 2], 16) for i in (1, 3, 5))


def solid(color):
    return bytes([STYLE_COLOR_NO_ALPHA]) + bytes(rgb(color))


def vertical_gradient(top, bottom, y0, y1, x=32.0):
    """A linear gradient from `top` at y0 to `bottom` at y1. Haiku's
    gradients run from -64 to 64 along x in their own space; the matrix
    (agg order sx, shy, shx, sy, tx, ty) turns that axis downwards."""
    x, y0, y1 = tx(x), ty(y0), ty(y1)
    k = (y1 - y0) / 128.0
    matrix = (0.0, k, -k, 0.0, x, (y0 + y1) / 2.0)
    data = bytes([STYLE_GRADIENT, GRADIENT_LINEAR,
                  GRADIENT_FLAG_TRANSFORM | GRADIENT_FLAG_NO_ALPHA, 2])
    data += b"".join(float24(m) for m in matrix)
    data += bytes([0]) + bytes(rgb(top)) + bytes([255]) + bytes(rgb(bottom))
    return data


def radial_gradient(inner, outer, cx, cy, r):
    """A radial gradient from `inner` at the centre to `outer` at r."""
    cx, cy, r = tx(cx), ty(cy), r * XFORM[0]
    k = r / 64.0
    matrix = (k, 0.0, 0.0, k, cx, cy)
    data = bytes([STYLE_GRADIENT, GRADIENT_RADIAL,
                  GRADIENT_FLAG_TRANSFORM | GRADIENT_FLAG_NO_ALPHA, 2])
    data += b"".join(float24(m) for m in matrix)
    data += bytes([0]) + bytes(rgb(inner)) + bytes([255]) + bytes(rgb(outer))
    return data


def polygon(points):
    data = bytes([PATH_CLOSED | PATH_NO_CURVES, len(points)])
    for x, y in points:
        data += coord(tx(x)) + coord(ty(y))
    return data


def circle(cx, cy, r):
    """Four Bezier points, clockwise from the top."""
    k = r * 4.0 * (math.sqrt(2.0) - 1.0) / 3.0
    points = [
        ((cx, cy - r), (cx - k, cy - r), (cx + k, cy - r)),
        ((cx + r, cy), (cx + r, cy - k), (cx + r, cy + k)),
        ((cx, cy + r), (cx + k, cy + r), (cx - k, cy + r)),
        ((cx - r, cy), (cx - r, cy + k), (cx - r, cy - k)),
    ]
    data = bytes([PATH_CLOSED, len(points)])
    for point in points:
        for x, y in point:
            data += coord(tx(x)) + coord(ty(y))
    return data


def rect(x0, y0, x1, y1, chamfer=0.0):
    if chamfer == 0:
        return polygon([(x0, y0), (x1, y0), (x1, y1), (x0, y1)])
    c = chamfer
    return polygon([(x0 + c, y0), (x1 - c, y0), (x1, y0 + c), (x1, y1 - c),
                    (x1 - c, y1), (x0 + c, y1), (x0, y1 - c), (x0, y0 + c)])


# --- the icon -----------------------------------------------------------

OUTLINE = "#1b1d22"


def card(add):
    outline = OUTLINE
    # Mounting bracket, behind the card: outline, then metal.
    add(solid(outline), polygon([(2, 9), (13, 9), (13, 13), (10, 13),
                                 (10, 55), (2, 55)]))
    add(vertical_gradient("#e4e7ec", "#8d939c", 10, 54),
        polygon([(3, 10), (12, 10), (12, 12), (9, 12), (9, 54), (3, 54)]))
    # Contacts under the card.
    add(solid(outline), rect(17, 43, 49, 52))
    add(vertical_gradient("#f6d36b", "#c48a1c", 44, 51), rect(18, 44, 48, 51))
    # Shroud: outline, body, top light edge.
    add(solid(outline), rect(8, 15, 62, 47, 4))
    add(vertical_gradient("#5b616d", "#2c3038", 16, 46), rect(9, 16, 61, 46, 3))
    add(vertical_gradient("#7a8190", "#5b616d", 16, 19),
        polygon([(12, 16), (58, 16), (60, 18), (60, 19), (10, 19), (10, 18)]))
    # Accent stripe (Haiku blue).
    add(vertical_gradient("#7fb7f0", "#2f74c0", 21, 26),
        polygon([(46, 21), (58, 21), (58, 26), (51, 26)]))
    # Fan: rim, blades area, hub.
    add(solid(outline), circle(31, 31, 13))
    add(vertical_gradient("#c3cad6", "#6d7482", 19, 43), circle(31, 31, 12))
    add(radial_gradient("#3a3f48", "#15171b", 31, 31, 10), circle(31, 31, 10))
    for angle in range(0, 360, 60):
        a = math.radians(angle)
        b = math.radians(angle + 38)
        add(solid("#4b515c"), polygon([
            (round(31 + 3.5 * math.cos(a), 2), round(31 + 3.5 * math.sin(a), 2)),
            (round(31 + 9.5 * math.cos(a + 0.25), 2),
             round(31 + 9.5 * math.sin(a + 0.25), 2)),
            (round(31 + 9.5 * math.cos(b), 2), round(31 + 9.5 * math.sin(b), 2)),
        ]))
    add(vertical_gradient("#dfe4ec", "#8d939c", 27, 35), circle(31, 31, 3.5))


def install_badge(add):
    """A round badge with a down arrow: "install", in Haiku's green."""
    add(solid(OUTLINE), circle(46, 46, 16))
    add(vertical_gradient("#8fe07a", "#2f9a3a", 31, 61), circle(46, 46, 15))
    add(vertical_gradient("#b8f0a8", "#8fe07a", 31, 40),
        polygon([(36, 37), (56, 37), (52, 33), (40, 33)]))
    add(solid(OUTLINE), polygon([(42, 35), (50, 35), (50, 45), (55, 45),
                                 (46, 56), (37, 45), (42, 45)]))
    add(solid("#ffffff"), polygon([(43, 36), (49, 36), (49, 46), (53, 46),
                                   (46, 54.5), (39, 46), (43, 46)]))


def icon(setup=False):
    styles = []
    paths = []
    shapes = []

    def add(style, path):
        styles.append(style)
        paths.append(path)
        shapes.append((len(styles) - 1, len(paths) - 1))

    if setup:
        XFORM[:] = [0.8, 0.0, 0.0]
    card(add)
    XFORM[:] = [1.0, 0.0, 0.0]
    if setup:
        install_badge(add)

    data = b"ncif"
    data += bytes([len(styles)]) + b"".join(styles)
    data += bytes([len(paths)]) + b"".join(paths)
    data += bytes([len(shapes)])
    for style, path in shapes:
        data += bytes([SHAPE_PATH_SOURCE, style, 1, path, 0])
    return data


def rdef_array(data):
    lines = []
    for i in range(0, len(data), 32):
        lines.append('\t$"' + data[i:i + 32].hex().upper() + '"')
    return "resource vector_icon array {\n" + "\n".join(lines) + "\n};\n"


def write(rdef, data):
    text = open(rdef).read()
    resource = rdef_array(data)
    pattern = re.compile(r"resource vector_icon array \{.*?\};\n", re.S)
    if pattern.search(text):
        text = pattern.sub(lambda m: resource, text)
    else:
        text = text.rstrip("\n") + "\n\n" + resource
    open(rdef, "w").write(text)
    print("make-graphics-icon: %d bytes written to %s" % (len(data), rdef))


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    write(os.path.join(root, "GraphicsPrefs", "GraphicsPrefs.rdef"), icon())
    write(os.path.join(root, "QuasarSetup", "QuasarSetup.rdef"),
          icon(setup=True))


if __name__ == "__main__":
    sys.exit(main())
