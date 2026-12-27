"""Generates the small PNG icons the dark Qt theme references from its stylesheets.

PNG rather than SVG on purpose: Qt's SVG image/icon plugins are not part of
the deployed app, so `image: url(foo.svg)` in a stylesheet would silently draw
nothing. Each icon is written at 1x (16px) and 2x (32px, `@2x`) — Qt picks the
@2x file automatically on high-DPI displays.

Standard library only. Run from the repo root:
    python tools/gen_theme_icons.py
"""

import math
import struct
import zlib
from pathlib import Path

OUT_DIR = Path(__file__).resolve().parent.parent / "src/cpp/ui/resources/theme"

LIGHT = (160, 160, 164)
DIM = (74, 74, 78)
WHITE = (255, 255, 255)

# name -> (stroke width in 16px space, rgb, list of polylines in 16px space)
ICONS = {
    "chevron-down": (1.4, LIGHT, [[(4.5, 6.5), (8, 10), (11.5, 6.5)]]),
    "chevron-up": (1.4, LIGHT, [[(4.5, 9.5), (8, 6), (11.5, 9.5)]]),
    # The title bar's workspace button, on the accent fill.
    "chevron-down-white": (1.6, WHITE, [[(4.5, 6.5), (8, 10), (11.5, 6.5)]]),
    "check": (1.8, WHITE, [[(3.5, 8.5), (6.5, 11.5), (12.5, 4.5)]]),
    # A partly checked box (e.g. a category tree node with some children hidden).
    "check-partial": (1.8, WHITE, [[(4.5, 8), (11.5, 8)]]),
    "close": (1.4, LIGHT, [[(5, 5), (11, 11)], [(11, 5), (5, 11)]]),
    "close-disabled": (1.4, DIM, [[(5, 5), (11, 11)], [(11, 5), (5, 11)]]),
    # On the focused dock tab's accent-blue fill, where LIGHT washes out.
    "close-white": (1.4, WHITE, [[(5, 5), (11, 11)], [(11, 5), (5, 11)]]),
    # ViewPanel's options menu button, left of the stage dropdown.
    "menu": (1.4, LIGHT, [[(3.5, 4.5), (12.5, 4.5)], [(3.5, 8), (12.5, 8)], [(3.5, 11.5), (12.5, 11.5)]]),
    # Log panel toolbar: Clear (a bin) and Log Folder (a folder).
    "trash": (
        1.3,
        LIGHT,
        [
            [(2.5, 4.5), (13.5, 4.5)],
            [(6, 4.5), (6, 2.5), (10, 2.5), (10, 4.5)],
            [(4, 4.5), (4.8, 13.5), (11.2, 13.5), (12, 4.5)],
            [(6.8, 7), (6.8, 11)],
            [(9.2, 7), (9.2, 11)],
        ],
    ),
    "folder": (
        1.3,
        LIGHT,
        [[(2.5, 3.5), (6.5, 3.5), (8, 5.5), (13.5, 5.5), (13.5, 12.5), (2.5, 12.5), (2.5, 3.5)], [(2.5, 7.5), (13.5, 7.5)]],
    ),
    # Script Editor panel toolbar: Run, Run Selection (a play triangle against a
    # bar), Save (a floppy disk).
    "play": (1.3, LIGHT, [[(4.5, 3), (12.5, 8), (4.5, 13), (4.5, 3)]]),
    "play-selection": (1.3, LIGHT, [[(3, 3.5), (10, 8), (3, 12.5), (3, 3.5)], [(13, 3.5), (13, 12.5)]]),
    "save": (
        1.3,
        LIGHT,
        [
            [(2.5, 2.5), (11, 2.5), (13.5, 5), (13.5, 13.5), (2.5, 13.5), (2.5, 2.5)],
            [(5, 2.5), (5, 6), (10.5, 6), (10.5, 2.5)],
            [(5, 13.5), (5, 9.5), (11, 9.5), (11, 13.5)],
        ],
    ),
    # Attribute editor icon buttons: an array's Edit (a pencil) and View (an
    # eye, when it's read-only), and the transform stack's Add (a plus).
    "pencil": (
        1.3,
        LIGHT,
        [[(3, 13), (3.6, 10.4), (10.6, 3.4), (12.6, 5.4), (5.6, 12.4), (3, 13)], [(9.1, 4.9), (11.1, 6.9)]],
    ),
    "eye": (
        1.3,
        LIGHT,
        [
            [(1.5, 8), (4, 5.2), (8, 4), (12, 5.2), (14.5, 8), (12, 10.8), (8, 12), (4, 10.8), (1.5, 8)],
            [(8, 6.3), (9.7, 8), (8, 9.7), (6.3, 8), (8, 6.3)],
        ],
    ),
    "plus": (1.4, LIGHT, [[(8, 3.5), (8, 12.5)], [(3.5, 8), (12.5, 8)]]),
    # The Peers panel's Send, beside its message: a paper plane.
    "send": (
        1.3,
        LIGHT,
        [[(2.5, 7.5), (13.5, 2.5), (9, 13.5), (7.3, 8.7), (2.5, 7.5)], [(7.3, 8.7), (13.5, 2.5)]],
    ),
    # Plugins panel: Install Packages (an arrow down into a tray).
    "download": (
        1.3,
        LIGHT,
        [[(8, 2.5), (8, 10)], [(4.8, 6.8), (8, 10), (11.2, 6.8)], [(2.5, 10), (2.5, 13.5), (13.5, 13.5), (13.5, 10)]],
    ),
    # Custom title-bar caption buttons (MainWindow's QWindowKit title bar).
    "win-minimize": (1.0, LIGHT, [[(3.5, 8), (12.5, 8)]]),
    "win-maximize": (1.0, LIGHT, [[(3.5, 3.5), (12.5, 3.5), (12.5, 12.5), (3.5, 12.5), (3.5, 3.5)]]),
    "win-restore": (
        1.0,
        LIGHT,
        [
            [(3.5, 5.5), (10.5, 5.5), (10.5, 12.5), (3.5, 12.5), (3.5, 5.5)],
            [(5.5, 5.5), (5.5, 3.5), (12.5, 3.5), (12.5, 10.5), (10.5, 10.5)],
        ],
    ),
    "win-close": (1.1, LIGHT, [[(4, 4), (12, 12)], [(12, 4), (4, 12)]]),
    "win-close-hover": (1.1, WHITE, [[(4, 4), (12, 12)], [(12, 4), (4, 12)]]),
    "pin": (1.3, LIGHT, [[(5.5, 3), (10.5, 3)], [(6.2, 3), (6.2, 8), (4.5, 9.8), (11.5, 9.8), (9.8, 8), (9.8, 3)], [(8, 9.8), (8, 13.5)]]),
    "pin-disabled": (1.3, DIM, [[(5.5, 3), (10.5, 3)], [(6.2, 3), (6.2, 8), (4.5, 9.8), (11.5, 9.8), (9.8, 8), (9.8, 3)], [(8, 9.8), (8, 13.5)]]),
    "minimize": (1.4, LIGHT, [[(4, 11.5), (12, 11.5)]]),
    "detach": (
        1.3,
        LIGHT,
        [
            [(3.5, 6.5), (9.5, 6.5), (9.5, 12.5), (3.5, 12.5), (3.5, 6.5)],
            [(8, 8), (12.5, 3.5)],
            [(9.5, 3.5), (12.5, 3.5), (12.5, 6.5)],
        ],
    ),
    "detach-disabled": (
        1.3,
        DIM,
        [
            [(3.5, 6.5), (9.5, 6.5), (9.5, 12.5), (3.5, 12.5), (3.5, 6.5)],
            [(8, 8), (12.5, 3.5)],
            [(9.5, 3.5), (12.5, 3.5), (12.5, 6.5)],
        ],
    ),
}

def _arc(cx, cy, r, start_deg, end_deg, steps=24):
    return [
        (cx + r * math.cos(math.radians(a)), cy + r * math.sin(math.radians(a)))
        for a in (start_deg + (end_deg - start_deg) * i / steps for i in range(steps + 1))
    ]


def _arrowhead(tip, direction_deg, length=2.6, spread=2.2):
    """Two wing strokes of an arrowhead whose tip is at `tip`, pointing along
    `direction_deg` (screen coordinates: +x right, +y down)."""
    d = math.radians(direction_deg)
    back = (-math.cos(d), -math.sin(d))
    side = (-math.sin(d), math.cos(d))
    base = (tip[0] + back[0] * length, tip[1] + back[1] * length)
    return [
        [(base[0] + side[0] * spread, base[1] + side[1] * spread), tip, (base[0] - side[0] * spread, base[1] - side[1] * spread)]
    ]


# Viewport tool glyphs (the tool rail). Each is drawn twice: light for the
# idle state, white for the checked state on the accent background.
_ROTATE_ARC = _arc(8, 8, 5.0, -40, 220)
_ROTATE_TIP = _ROTATE_ARC[-1]
_ROTATE_DIR = 220 + 90  # tangent of a clockwise-on-screen sweep at its end
TOOL_GLYPHS = {
    "tool-select": (
        1.2,
        [[(4.5, 3.0), (4.5, 12.5), (7.0, 10.2), (8.8, 13.6), (10.4, 12.8), (8.6, 9.5), (12.0, 9.3), (4.5, 3.0)]],
    ),
    "tool-move": (
        1.2,
        [
            [(2.5, 8), (13.5, 8)],
            [(8, 2.5), (8, 13.5)],
            [(6, 4.5), (8, 2.5), (10, 4.5)],
            [(6, 11.5), (8, 13.5), (10, 11.5)],
            [(4.5, 6), (2.5, 8), (4.5, 10)],
            [(11.5, 6), (13.5, 8), (11.5, 10)],
        ],
    ),
    "tool-rotate": (1.2, [_ROTATE_ARC] + _arrowhead(_ROTATE_TIP, _ROTATE_DIR)),
    "tool-scale": (
        1.2,
        [
            [(3.5, 8.5), (7.5, 8.5), (7.5, 12.5), (3.5, 12.5), (3.5, 8.5)],
            [(8.5, 7.5), (12.5, 3.5)],
            [(8.5, 3.5), (12.5, 3.5), (12.5, 7.5)],
        ],
    ),
    # Select Elements: four faces of a grid, one of them picked (filled by rings).
    "tool-elements": (
        1.2,
        [
            [(2.5, 2.5), (13.5, 2.5), (13.5, 13.5), (2.5, 13.5), (2.5, 2.5)],
            [(8, 2.5), (8, 13.5)],
            [(2.5, 8), (13.5, 8)],
        ]
        + [[(8 + i, 8 + i), (13.5 - i, 8 + i), (13.5 - i, 13.5 - i), (8 + i, 13.5 - i), (8 + i, 8 + i)] for i in (1.0, 2.0)],
    ),
    # Paint: a brush, its handle up to the right and its tip down to the left.
    "tool-paint": (
        1.2,
        [
            [(13.5, 2.5), (9.0, 7.0)],
            [(10.2, 8.2), (7.8, 5.8)],
            [(8.4, 6.4), (5.5, 7.5), (3.5, 10.5), (2.5, 13.5), (5.5, 12.5), (8.5, 10.5), (9.6, 7.6)],
        ],
    ),
}
# Drag-handle grips for movable toolbars: two columns of dots (for the handle
# on a horizontal toolbar) and two rows (for a vertical one). A zero-length
# stroke with round caps is a dot.
GRIP = (104, 104, 110)
ICONS["grip-horizontal"] = (2.0, GRIP, [[(x, y), (x, y)] for x in (6.5, 9.5) for y in (4.5, 8, 11.5)])
ICONS["grip-vertical"] = (2.0, GRIP, [[(x, y), (x, y)] for y in (6.5, 9.5) for x in (4.5, 8, 11.5)])
# "More": a column of three dots, for a button whose menu holds a row's
# actions (the Attribute Editor's composition arcs).
ICONS["more"] = (2.2, LIGHT, [[(8, y), (8, y)] for y in (3.5, 8, 12.5)])

def _capsule(cx, cy, angle_deg, half_length, radius):
    """A chain link: a stadium centred on (cx, cy), its long axis along `angle_deg`."""
    d = math.radians(angle_deg)
    ax, ay = cx - math.cos(d) * half_length, cy - math.sin(d) * half_length
    bx, by = cx + math.cos(d) * half_length, cy + math.sin(d) * half_length
    return _arc(bx, by, radius, angle_deg - 90, angle_deg + 90, 12) + _arc(ax, ay, radius, angle_deg + 90, angle_deg + 270, 12) + [
        (bx + math.cos(d - math.pi / 2) * radius, by + math.sin(d - math.pi / 2) * radius)
    ]


# The Attribute Editor's connect / disconnect buttons (shader inputs and outputs):
# two chain links joined, and pulled apart with the break marked.
ICONS["link"] = (1.3, LIGHT, [_capsule(5.9, 10.1, -45, 1.9, 2.3), _capsule(10.1, 5.9, -45, 1.9, 2.3)])
ICONS["unlink"] = (
    1.3,
    LIGHT,
    [
        # Short links far apart, so the gap still shows at 12px.
        _capsule(4.1, 11.9, -45, 0.8, 2.0),
        _capsule(11.9, 4.1, -45, 0.8, 2.0),
        [(6.4, 6.4), (5.2, 5.2)],
        [(9.6, 9.6), (10.8, 10.8)],
    ],
)

def _cog(cx, cy, teeth=8, outer=6.6, inner=4.9, half_top=7.0, half_root=15.0):
    """A gear's outline: `teeth` flat-topped teeth around (cx, cy)."""
    points = []
    step = 360.0 / teeth
    for i in range(teeth):
        a = i * step
        for angle, r in ((a - half_root, inner), (a - half_top, outer), (a + half_top, outer), (a + half_root, inner)):
            points.append((cx + r * math.cos(math.radians(angle)), cy + r * math.sin(math.radians(angle))))
    return points + [points[0]]


# Render view panels' toolbar (docs/done/RENDER_VIEW_PANEL.md): Stop beside Render's play
# triangle, and Settings as a cog.
ICONS["stop"] = (1.3, LIGHT, [[(4, 4), (12, 4), (12, 12), (4, 12), (4, 4)]])
ICONS["cog"] = (1.2, LIGHT, [_cog(8, 8), _arc(8, 8, 2.1, 0, 360)])
# The Material Editor preview's Pause, which turns into play while paused: two bars,
# drawn as outlines like play and stop.
ICONS["pause"] = (1.3, LIGHT, [[(4, 3), (6.5, 3), (6.5, 13), (4, 13), (4, 3)], [(9.5, 3), (12, 3), (12, 13), (9.5, 13), (9.5, 3)]])

# The timeline's transport (docs/done/ANIMATION.md §4.3), outlines like play and stop: to the
# first and last frame (a triangle against a bar), a frame back and on (a bar behind a
# triangle), and Loop (two arrows going round).
ICONS["skip-start"] = (1.3, LIGHT, [[(4, 3.5), (4, 12.5)], [(12.5, 3.5), (6.5, 8), (12.5, 12.5), (12.5, 3.5)]])
ICONS["skip-end"] = (1.3, LIGHT, [[(12, 3.5), (12, 12.5)], [(3.5, 3.5), (9.5, 8), (3.5, 12.5), (3.5, 3.5)]])
ICONS["step-back"] = (1.3, LIGHT, [[(12.5, 4.5), (12.5, 11.5)], [(9.5, 3.5), (3.5, 8), (9.5, 12.5), (9.5, 3.5)]])
ICONS["step-forward"] = (1.3, LIGHT, [[(3.5, 4.5), (3.5, 11.5)], [(6.5, 3.5), (12.5, 8), (6.5, 12.5), (6.5, 3.5)]])
ICONS["loop"] = (
    1.3,
    LIGHT,
    [
        [(3, 8), (3, 5), (13, 5)],
        [(10.8, 2.8), (13, 5), (10.8, 7.2)],
        [(13, 8), (13, 11), (3, 11)],
        [(5.2, 8.8), (3, 11), (5.2, 13.2)],
    ],
)

# The timeline's speaker (docs/in-progress/AUDIO.md §3.1): with two waves, with a cross for muted,
# and struck through where sound can't play.
_SPEAKER = [(2, 6), (4.5, 6), (8, 3), (8, 13), (4.5, 10), (2, 10), (2, 6)]
ICONS["sound"] = (1.3, LIGHT, [_SPEAKER, _arc(8, 8, 2.8, -45, 45, 8), _arc(8, 8, 5.4, -45, 45, 12)])
ICONS["sound-muted"] = (1.3, LIGHT, [_SPEAKER, [(10.5, 6), (14.5, 10)], [(14.5, 6), (10.5, 10)]])
ICONS["sound-off"] = (1.3, LIGHT, [_SPEAKER, _arc(8, 8, 2.8, -45, 45, 8), _arc(8, 8, 5.4, -45, 45, 12), [(2.5, 14), (13.5, 2)]])

# The timeline's Simulate toggle (docs/done/PHYSICS.md §5.4): a ball dropping onto the ground.
ICONS["simulate"] = (
    1.3,
    LIGHT,
    [
        _arc(8, 8, 3.2, 0, 360, 28),
        [(2.5, 13.5), (13.5, 13.5)],
        [(6.2, 1.5), (6.2, 3.2)],
        [(9.8, 1.5), (9.8, 3.2)],
    ],
)

def _key(cx, cy, half):
    """A key: a filled diamond, as the time ruler draws one. Outlines one inside the
    other, close enough for the stroke to fill it."""
    sizes = []
    while half > 0.4:
        sizes.append(half)
        half -= 0.9
    return [[(cx, cy - h), (cx + h, cy), (cx, cy + h), (cx - h, cy), (cx, cy - h)] for h in sizes] + [[(cx, cy), (cx, cy)]]


# The timeline's keys (docs/done/ANIMATION.md phase 2): to the selection's previous and next
# key (a key with a chevron pointing away from it), and Auto-key (a key in a record ring).
ICONS["key-previous"] = (1.3, LIGHT, [[(4.4, 5.2), (1.8, 8), (4.4, 10.8)]] + _key(10.3, 8, 3.4))
ICONS["key-next"] = (1.3, LIGHT, [[(11.6, 5.2), (14.2, 8), (11.6, 10.8)]] + _key(5.7, 8, 3.4))
ICONS["auto-key"] = (1.3, LIGHT, [_arc(8, 8, 6.0, 0, 360, 32)] + _key(8, 8, 2.5))

# The Layer Editor's toolbar: Save All, two floppy disks, one behind the other.
ICONS["save-all"] = (
    1.2,
    LIGHT,
    [
        [(4.5, 4.5), (4.5, 1.5), (12, 1.5), (14.5, 4), (14.5, 11.5), (11.5, 11.5)],
        [(1.5, 4.5), (9, 4.5), (11.5, 7), (11.5, 14.5), (1.5, 14.5), (1.5, 4.5)],
        [(3.8, 4.5), (3.8, 7.3), (8.6, 7.3), (8.6, 4.5)],
        [(3.8, 14.5), (3.8, 11.2), (9.2, 11.2), (9.2, 14.5)],
    ],
)

# Reset to the default (the viewport's Renderer Settings and Display rows): an arrow
# turning back, counter-clockwise, as undo draws it.
_RESET_ARC = _arc(8, 8.8, 4.8, 200, -88)
# A filled head at the arc's end, pointing left into the gap: outlines one inside the
# other, close enough for the stroke to fill it.
_RESET_HEAD = [[(9.4, 4.0 - h), (9.4 - 1.25 * h, 4.0), (9.4, 4.0 + h)] for h in (2.2, 1.5, 0.8)]
ICONS["reset"] = (1.3, LIGHT, [_RESET_ARC] + _RESET_HEAD)

for _name, (_width, _lines) in TOOL_GLYPHS.items():
    ICONS[_name] = (_width, LIGHT, _lines)
    ICONS[_name + "-active"] = (_width, WHITE, _lines)

SUPERSAMPLE = 4


def dist_to_segment(px, py, a, b):
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    length_sq = dx * dx + dy * dy
    t = 0.0 if length_sq == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / length_sq))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def render(size, width, rgb, polylines):
    scale = size / 16.0
    segments = []
    for line in polylines:
        for a, b in zip(line, line[1:]):
            segments.append(((a[0] * scale, a[1] * scale), (b[0] * scale, b[1] * scale)))
    radius = width * scale / 2.0

    rows = []
    for y in range(size):
        row = bytearray([0])  # PNG filter type 0 (None)
        for x in range(size):
            hits = 0
            for sy in range(SUPERSAMPLE):
                for sx in range(SUPERSAMPLE):
                    px = x + (sx + 0.5) / SUPERSAMPLE
                    py = y + (sy + 0.5) / SUPERSAMPLE
                    if any(dist_to_segment(px, py, a, b) <= radius for a, b in segments):
                        hits += 1
            alpha = round(255 * hits / (SUPERSAMPLE * SUPERSAMPLE))
            row += bytes((rgb[0], rgb[1], rgb[2], alpha))
        rows.append(bytes(row))
    return b"".join(rows)


def write_png(path, size, raw):
    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)  # 8-bit RGBA
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


# The asset server's page (docs/done/ASSET_SERVER_WEB.md §4) has some of them as SVG, in its own
# package. It colors them itself, so they're drawn in one color.
WEB_DIR = OUT_DIR.parents[3] / "usdcc_assetserver" / "usdcc_assetserver" / "web" / "icons"
WEB_ICONS = ("check", "chevron-down", "close", "download", "folder", "link", "more", "plus", "trash")
# What only the page has drawn here: an arrow round, one out of a tray, a file, a library.
WEB_ONLY = {
    "reload": (1.3, [_arc(8, 8, 5, 0, 300, 24), [(7.9, 4.1), (10.5, 3.67), (9.6, 1.2)]]),
    "upload": (1.3, [[(8, 10), (8, 2.5)], [(4.8, 5.7), (8, 2.5), (11.2, 5.7)], [(2.5, 10), (2.5, 13.5), (13.5, 13.5), (13.5, 10)]]),
    "file": (1.3, [[(4, 2.5), (9.5, 2.5), (12, 5), (12, 13.5), (4, 13.5), (4, 2.5)], [(9.5, 2.5), (9.5, 5), (12, 5)]]),
    "library": (1.3, [[(8, 2.5), (13.5, 5.5), (8, 8.5), (2.5, 5.5), (8, 2.5)], [(2.5, 8), (8, 11), (13.5, 8)], [(2.5, 10.5), (8, 13.5), (13.5, 10.5)]]),
}


def write_svg(path, width, polylines):
    lines = "".join(
        "M" + "L".join(f"{round(x, 2):g} {round(y, 2):g}" for x, y in line) for line in polylines
    )
    path.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" width="16" height="16">'
        f'<path d="{lines}" fill="none" stroke="#000" stroke-width="{width:g}" stroke-linecap="round" '
        'stroke-linejoin="round"/></svg>\n',
        encoding="utf-8",
        newline="\n",
    )


def write_web_icons():
    WEB_DIR.mkdir(parents=True, exist_ok=True)
    for name in WEB_ICONS:
        write_svg(WEB_DIR / f"{name}.svg", ICONS[name][0], ICONS[name][2])
    for name, (width, polylines) in WEB_ONLY.items():
        write_svg(WEB_DIR / f"{name}.svg", width, polylines)
    print("wrote", WEB_DIR)


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for name, (width, rgb, polylines) in ICONS.items():
        write_png(OUT_DIR / f"{name}.png", 16, render(16, width, rgb, polylines))
        write_png(OUT_DIR / f"{name}@2x.png", 32, render(32, width, rgb, polylines))
        print("wrote", name)
    write_web_icons()


if __name__ == "__main__":
    main()
