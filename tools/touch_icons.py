#!/usr/bin/env python3
"""Generates the on-screen control icons as polylines on a 24x24 grid.

The touch controls draw an icon for what each button does in the game
(punch, shoot, crouch, dive...), in one stroke style on every target: the
ImGui overlay of PortableKit (C++) and the Wear OS / Android overlay of the
MGS1 port (Java). Both draw the same polylines, so the icons match.

Most icons are Lucide (https://lucide.dev, ISC licence, copyright Lucide
Contributors). Lucide draws no weapons or poses, so the pistol, the crouching
figure and the diving figure are drawn here on the same 24 px grid with the
same 2 px round stroke.

    python3 tools/touch_icons.py --cpp host/ui/touch_icons.inc \
        --java <mgsone>/android/wear/src/main/java/com/mgsnative/wear/TouchIcons.java
"""

import argparse
import math
import re

LUCIDE = {
    "hand-fist": [
        ("path", "M12.035 17.012a3 3 0 0 0-3-3l-.311-.002a.72.72 0 0 1-.505-1.229l1.195-1.195A2 2 0 0 1 10.828 11H12a2 2 0 0 0 0-4H9.243a3 3 0 0 0-2.122.879l-2.707 2.707A4.83 4.83 0 0 0 3 14a8 8 0 0 0 8 8h2a8 8 0 0 0 8-8V7a2 2 0 1 0-4 0v2a2 2 0 1 0 4 0"),
        ("path", "M13.888 9.662A2 2 0 0 0 17 8V5A2 2 0 1 0 13 5"),
        ("path", "M9 5A2 2 0 1 0 5 5V10"),
        ("path", "M9 7V4A2 2 0 1 1 13 4V7.268"),
    ],
    "hand-grab": [
        ("path", "M18 11.5V9a2 2 0 0 0-2-2a2 2 0 0 0-2 2v1.4"),
        ("path", "M14 10V8a2 2 0 0 0-2-2a2 2 0 0 0-2 2v2"),
        ("path", "M10 9.9V9a2 2 0 0 0-2-2a2 2 0 0 0-2 2v5"),
        ("path", "M6 14a2 2 0 0 0-2-2a2 2 0 0 0-2 2"),
        ("path", "M18 11a2 2 0 1 1 4 0v3a8 8 0 0 1-8 8h-4a8 8 0 0 1-8-8 2 2 0 1 1 4 0"),
    ],
    "hand": [
        ("path", "M18 11V6a2 2 0 0 0-2-2a2 2 0 0 0-2 2"),
        ("path", "M14 10V4a2 2 0 0 0-2-2a2 2 0 0 0-2 2v2"),
        ("path", "M10 10.5V6a2 2 0 0 0-2-2a2 2 0 0 0-2 2v8"),
        ("path", "M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.86-5.99-2.34l-3.6-3.6a2 2 0 0 1 2.83-2.82L7 15"),
    ],
    "eye": [
        ("path", "M2.062 12.348a1 1 0 0 1 0-.696 10.75 10.75 0 0 1 19.876 0 1 1 0 0 1 0 .696 10.75 10.75 0 0 1-19.876 0"),
        ("circle", (12, 12, 3)),
    ],
    "radio": [
        ("path", "M16.247 7.761a6 6 0 0 1 0 8.478"),
        ("path", "M19.075 4.933a10 10 0 0 1 0 14.134"),
        ("path", "M4.925 19.067a10 10 0 0 1 0-14.134"),
        ("path", "M7.753 16.239a6 6 0 0 1 0-8.478"),
        ("circle", (12, 12, 2)),
    ],
    "backpack": [
        ("path", "M4 10a4 4 0 0 1 4-4h8a4 4 0 0 1 4 4v10a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2z"),
        ("path", "M8 10h8"),
        ("path", "M8 18h8"),
        ("path", "M8 22v-6a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v6"),
        ("path", "M9 6V4a2 2 0 0 1 2-2h2a2 2 0 0 1 2 2v2"),
    ],
    "pause": [
        ("path", "M15 3h3a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1h-3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z"),
        ("path", "M6 3h3a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z"),
    ],
    "menu": [("path", "M4 5h16"), ("path", "M4 12h16"), ("path", "M4 19h16")],
    "crosshair": [
        ("circle", (12, 12, 10)),
        ("path", "M22 12h-4"), ("path", "M6 12H2"), ("path", "M12 6V2"), ("path", "M12 22v-4"),
    ],
    "map": [
        ("path", "M14.106 5.553a2 2 0 0 0 1.788 0l3.659-1.83A1 1 0 0 1 21 4.619v12.764a1 1 0 0 1-.553.894l-4.553 2.277a2 2 0 0 1-1.788 0l-4.212-2.106a2 2 0 0 0-1.788 0l-3.659 1.83A1 1 0 0 1 3 19.381V6.618a1 1 0 0 1 .553-.894l4.553-2.277a2 2 0 0 1 1.788 0z"),
        ("path", "M15 5.764v15"),
        ("path", "M9 3.236v15"),
    ],
}

# Drawn here, Lucide's grid and stroke. Facing right, as the player reads a
# move forward.
PISTOL = [
    ("path", "M3 6h18a1 1 0 0 1 1 1v3a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1z"),
    ("path", "M4 11 2.6 18.8a1 1 0 0 0 1 1.2H7a1 1 0 0 0 1-.8L9 14h3a2 2 0 0 0 2-2v-1"),
    ("path", "M11 11v1.5"),
    ("path", "M19 6V4.5"),
]

CUSTOM = {
    # A pistol: slide, grip and trigger guard (the weapon menu).
    "pistol": PISTOL,
    # The pistol firing: smaller, with a muzzle flash ahead of it.
    "shoot": [
        ("group", (0.72, 0.5, 4.0, PISTOL)),
        ("path", "M19.5 9h3"),
        ("path", "M19 6 21 4"),
        ("path", "M19 12l2 2"),
    ],
    # A figure down on one knee.
    "crouch": [
        ("circle", (13, 4.5, 2)),
        ("path", "M12 8 9 13l6 1v6"),
        ("path", "M9 13l1 7H5"),
        ("path", "M11.5 9.5 16 12"),
    ],
    # A figure diving forward, arms first, over speed lines.
    "dive": [
        ("circle", (18, 7, 2)),
        ("path", "M15 10 8 13 3 11"),
        ("path", "M8 13l-3 2-3 1"),
        ("path", "M15 10l7 2"),
        ("path", "M5 20h6"),
        ("path", "M14 19h4"),
    ],
}

ICONS = {
    "punch": LUCIDE["hand-fist"],
    "grab": LUCIDE["hand-grab"],
    "action": LUCIDE["hand"],
    "look": LUCIDE["eye"],
    "codec": LUCIDE["radio"],
    "items": LUCIDE["backpack"],
    "pause": LUCIDE["pause"],
    "menu": LUCIDE["menu"],
    "aim": LUCIDE["crosshair"],
    "map": LUCIDE["map"],
    "weapons": CUSTOM["pistol"],
    "shoot": CUSTOM["shoot"],
    "crouch": CUSTOM["crouch"],
    "dive": CUSTOM["dive"],
}

TOKEN = re.compile(r"[MmLlHhVvCcSsAaZz]|-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?")


def arc_points(x0, y0, rx, ry, phi, large, sweep, x1, y1):
    """SVG elliptical arc to points (endpoint parametrisation, SVG 1.1 F.6.5)."""
    if rx == 0 or ry == 0:
        return [(x1, y1)]
    phi = math.radians(phi)
    cos_p, sin_p = math.cos(phi), math.sin(phi)
    dx, dy = (x0 - x1) / 2, (y0 - y1) / 2
    xp, yp = cos_p * dx + sin_p * dy, -sin_p * dx + cos_p * dy
    rx, ry = abs(rx), abs(ry)
    lam = xp * xp / (rx * rx) + yp * yp / (ry * ry)
    if lam > 1:
        rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp
    den = rx * rx * yp * yp + ry * ry * xp * xp
    co = math.sqrt(max(0.0, num / den)) if den else 0.0
    if large == sweep:
        co = -co
    cxp, cyp = co * rx * yp / ry, -co * ry * xp / rx
    cx = cos_p * cxp - sin_p * cyp + (x0 + x1) / 2
    cy = sin_p * cxp + cos_p * cyp + (y0 + y1) / 2

    def angle(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a

    t1 = angle(1, 0, (xp - cxp) / rx, (yp - cyp) / ry)
    dt = angle((xp - cxp) / rx, (yp - cyp) / ry, (-xp - cxp) / rx, (-yp - cyp) / ry)
    if not sweep and dt > 0:
        dt -= 2 * math.pi
    elif sweep and dt < 0:
        dt += 2 * math.pi
    steps = max(2, int(math.ceil(abs(dt) / math.radians(15)) * max(1.0, max(rx, ry) / 4)))
    steps = min(steps, 32)
    pts = []
    for i in range(1, steps + 1):
        t = t1 + dt * i / steps
        x = cx + rx * math.cos(t) * cos_p - ry * math.sin(t) * sin_p
        y = cy + rx * math.cos(t) * sin_p + ry * math.sin(t) * cos_p
        pts.append((x, y))
    return pts


def cubic_points(p0, p1, p2, p3, steps=8):
    pts = []
    for i in range(1, steps + 1):
        t = i / steps
        u = 1 - t
        pts.append((u ** 3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t ** 3 * p3[0],
                    u ** 3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t ** 3 * p3[1]))
    return pts


def parse_path(d):
    tokens = TOKEN.findall(d)
    i = 0
    polylines = []  # (points, closed)
    cur = None
    x = y = 0.0
    start = (0.0, 0.0)
    cmd = None
    last_ctrl = None

    def num():
        nonlocal i
        v = float(tokens[i])
        i += 1
        return v

    def flag():
        # Arc flags may be packed ("0 0 1" or "001").
        nonlocal i
        t = tokens[i]
        if t in ("0", "1"):
            i += 1
            return int(t)
        # A token such as "01.5": the flag is its first character.
        tokens[i] = t[1:]
        return int(t[0])

    while i < len(tokens):
        t = tokens[i]
        if re.fullmatch(r"[A-Za-z]", t):
            cmd = t
            i += 1
            if cmd in "Zz":
                if cur:
                    polylines.append((cur, True))
                    cur = None
                x, y = start
                continue
        rel = cmd.islower()
        c = cmd.upper()
        if c == "M":
            nx, ny = num(), num()
            if rel:
                nx, ny = x + nx, y + ny
            if cur and len(cur) > 1:
                polylines.append((cur, False))
            x, y = nx, ny
            start = (x, y)
            cur = [(x, y)]
            cmd = "l" if rel else "L"
            last_ctrl = None
            continue
        if cur is None:
            cur = [(x, y)]
        if c == "L":
            nx, ny = num(), num()
            if rel:
                nx, ny = x + nx, y + ny
            x, y = nx, ny
            cur.append((x, y))
            last_ctrl = None
        elif c == "H":
            nx = num()
            x = x + nx if rel else nx
            cur.append((x, y))
            last_ctrl = None
        elif c == "V":
            ny = num()
            y = y + ny if rel else ny
            cur.append((x, y))
            last_ctrl = None
        elif c in "CS":
            if c == "C":
                x1, y1 = num(), num()
                if rel:
                    x1, y1 = x + x1, y + y1
            else:
                x1, y1 = (2 * x - last_ctrl[0], 2 * y - last_ctrl[1]) if last_ctrl else (x, y)
            x2, y2, nx, ny = num(), num(), num(), num()
            if rel:
                x2, y2, nx, ny = x + x2, y + y2, x + nx, y + ny
            cur.extend(cubic_points((x, y), (x1, y1), (x2, y2), (nx, ny)))
            last_ctrl = (x2, y2)
            x, y = nx, ny
        elif c == "A":
            rx, ry, phi = num(), num(), num()
            large, sweep = flag(), flag()
            nx, ny = num(), num()
            if rel:
                nx, ny = x + nx, y + ny
            cur.extend(arc_points(x, y, rx, ry, phi, large, sweep, nx, ny))
            x, y = nx, ny
            last_ctrl = None
        else:
            raise ValueError(f"unsupported command {cmd} in {d}")
    if cur and len(cur) > 1:
        polylines.append((cur, False))
    return polylines


def circle(cx, cy, r):
    steps = max(12, int(r * 6))
    return [([(cx + r * math.cos(2 * math.pi * k / steps), cy + r * math.sin(2 * math.pi * k / steps))
              for k in range(steps)], True)]


def icon_polylines(shapes):
    out = []
    for kind, data in shapes:
        if kind == "group":
            scale, dx, dy, inner = data
            for pts, closed in icon_polylines(inner):
                out.append(([(x * scale + dx, y * scale + dy) for x, y in pts], closed))
        else:
            out.extend(parse_path(data) if kind == "path" else circle(*data))
    # Drop repeated points.
    clean = []
    for pts, closed in out:
        kept = [pts[0]]
        for p in pts[1:]:
            if abs(p[0] - kept[-1][0]) > 1e-3 or abs(p[1] - kept[-1][1]) > 1e-3:
                kept.append(p)
        if len(kept) > 1:
            clean.append((kept, closed))
    return clean


def fmt(v):
    """A float literal body: always with a point, so C++ reads "12.f" as a float."""
    s = f"{v:.2f}".rstrip("0")
    return "0." if s in ("-0.", "0.") else s


HEADER = "Generated by portablekit/tools/touch_icons.py; do not edit. Lucide icons: ISC licence, (c) Lucide Contributors."


def write_cpp(path):
    names = list(ICONS)
    lines = [f"// {HEADER}", "// Included by ui/touch_overlay.cpp.", ""]
    for name in names:
        polys = icon_polylines(ICONS[name])
        for k, (pts, closed) in enumerate(polys):
            coords = ", ".join(f"{fmt(x)}f, {fmt(y)}f" for x, y in pts)
            lines.append(f"constexpr float k_{name.replace('-', '_')}_{k}[] = {{{coords}}};")
        entries = ", ".join(
            f"{{k_{name.replace('-', '_')}_{k}, {len(pts)}, {'true' if closed else 'false'}}}"
            for k, (pts, closed) in enumerate(polys))
        lines.append(f"constexpr IconLine k_{name.replace('-', '_')}[] = {{{entries}}};")
        lines.append("")
    lines.append("constexpr IconShape kIconShapes[] = {")
    for name in names:
        lines.append(f"    {{k_{name.replace('-', '_')}, {len(icon_polylines(ICONS[name]))}}},  // {name}")
    lines.append("};")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")
    return names


def write_java(path, package):
    names = list(ICONS)
    lines = [f"// {HEADER}", f"package {package};", "",
             "/** On-screen control icons as polylines on a 24x24 grid (x, y pairs). */",
             "final class TouchIcons {", "    private TouchIcons() {}", ""]
    for idx, name in enumerate(names):
        lines.append(f"    static final int {name.upper().replace('-', '_')} = {idx};")
    lines.append("")
    lines.append("    /** [icon][polyline] = x0, y0, x1, y1, ...; a polyline ending where it began is closed. */")
    lines.append("    static final float[][][] LINES = {")
    for name in names:
        lines.append(f"        {{ // {name}")
        for pts, closed in icon_polylines(ICONS[name]):
            if closed:
                pts = pts + [pts[0]]
            coords = ", ".join(f"{fmt(x)}f, {fmt(y)}f" for x, y in pts)
            lines.append(f"            {{{coords}}},")
        lines.append("        },")
    lines.append("    };")
    lines.append("}")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cpp")
    ap.add_argument("--java")
    ap.add_argument("--java-package", default="com.mgsnative.wear")
    ap.add_argument("--preview", help="write an SVG sheet of every icon")
    a = ap.parse_args()
    if a.cpp:
        print("order:", ", ".join(write_cpp(a.cpp)))
    if a.java:
        write_java(a.java, a.java_package)
    if a.preview:
        names = list(ICONS)
        cell = 64
        parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{cell * len(names)}" height="{cell + 16}" '
                 'style="background:#222"><rect width="100%" height="100%" fill="#222"/>']
        for n, name in enumerate(names):
            parts.append(f'<g transform="translate({n * cell + 8},8) scale(2)" fill="none" stroke="#fff" '
                         'stroke-width="2" stroke-linecap="round" stroke-linejoin="round">')
            for pts, closed in icon_polylines(ICONS[name]):
                d = "M" + " L".join(f"{x:.2f} {y:.2f}" for x, y in pts) + (" Z" if closed else "")
                parts.append(f'<path d="{d}"/>')
            parts.append("</g>")
            parts.append(f'<text x="{n * cell + 4}" y="{cell + 12}" fill="#aaa" font-size="9">{name}</text>')
        parts.append("</svg>")
        with open(a.preview, "w") as f:
            f.write("\n".join(parts))


if __name__ == "__main__":
    main()
