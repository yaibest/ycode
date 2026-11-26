#!/usr/bin/env python3
"""Turns the vendored mono SVG marks (third_party/lobe-icons/icons/*.svg) into src/ui/look/brandicons_table.c:
each mark's path flattened into closed polygons, its points as 16-bit fixed point over the view box, and its
fill rule. ycode has no SVG parser at run time; src/ui/look/brandfill.c fills these polygons.

Usage: tools/gen-brand-icons.py [--check]   (--check: exit 1 when the table is not what the SVGs make)
Only <path d="..."> is read (what these marks use); M L H V C S Q T A Z, absolute and relative."""
import math, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "third_party", "lobe-icons", "icons")
OUT = os.path.join(ROOT, "src", "ui", "look", "brandicons_table.c")
FIX = 65535.0   # a point's coordinate: 0..FIX over the view box

NUM = re.compile(r"[\s,]*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)")
CMD = re.compile(r"[\s,]*([MmLlHhVvCcSsQqTtAaZz])")
FLAG = re.compile(r"[\s,]*([01])")   # an arc's flags: one digit each, often written together ("011")

def arc_points(x1, y1, rx, ry, phi, large, sweep, x2, y2):
    """the SVG endpoint arc as points after (x1, y1), ending at (x2, y2) (SVG 1.1 F.6.5)"""
    if rx == 0 or ry == 0: return [(x2, y2)]
    rx, ry = abs(rx), abs(ry)
    c, s = math.cos(math.radians(phi)), math.sin(math.radians(phi))
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    x1p, y1p = c * dx + s * dy, -s * dx + c * dy
    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if lam > 1: rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    k = math.sqrt(max(0.0, num / den)) if den else 0.0
    if large == sweep: k = -k
    cxp, cyp = k * rx * y1p / ry, -k * ry * x1p / rx
    cx, cy = c * cxp - s * cyp + (x1 + x2) / 2, s * cxp + c * cyp + (y1 + y2) / 2
    def ang(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a
    t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not sweep and dt > 0: dt -= 2 * math.pi
    if sweep and dt < 0: dt += 2 * math.pi
    n = max(2, int(abs(dt) / (math.pi / 16)) + 1)
    pts = []
    for i in range(1, n + 1):
        t = t1 + dt * i / n
        px, py = rx * math.cos(t), ry * math.sin(t)
        pts.append((c * px - s * py + cx, s * px + c * py + cy))
    return pts

def bezier(p0, p1, p2, p3, n):
    out = []
    for i in range(1, n + 1):
        t = i / n; u = 1 - t
        out.append((u*u*u*p0[0] + 3*u*u*t*p1[0] + 3*u*t*t*p2[0] + t*t*t*p3[0], u*u*u*p0[1] + 3*u*u*t*p1[1] + 3*u*t*t*p2[1] + t*t*t*p3[1]))
    return out

def segments(p0, p3, scale):   # by the chord: a curve 1 unit long (of 24) in 4 pieces, at least 3, at most 16
    return max(3, min(16, int(math.hypot(p3[0] - p0[0], p3[1] - p0[1]) * scale * 4) + 3))

def flatten(d, scale):
    contours, cur, start = [], [], (0.0, 0.0)
    x = y = 0.0
    last_c = last_q = None
    pos = 0; cmd = None
    def num():
        nonlocal pos
        m = NUM.match(d, pos)
        if not m: raise SystemExit("a number expected at %d of %r" % (pos, d[:60]))
        pos = m.end(); return float(m.group(1))
    def flag():
        nonlocal pos
        m = FLAG.match(d, pos)
        if not m: raise SystemExit("an arc flag expected at %d" % pos)
        pos = m.end(); return int(m.group(1))
    while d[pos:].strip(" ,\t\n"):
        m = CMD.match(d, pos)
        if m: cmd = m.group(1); pos = m.end()
        rel = cmd.islower(); C = cmd.upper()
        ox, oy = (x, y) if rel else (0.0, 0.0)
        if C == "Z":
            if cur: contours.append(cur)
            cur = []; x, y = start; last_c = last_q = None
            continue
        if C == "M":
            if cur: contours.append(cur)
            x, y = num() + ox, num() + oy; start = (x, y); cur = [(x, y)]
            cmd = "l" if rel else "L"; last_c = last_q = None; continue
        if C == "L": x, y = num() + ox, num() + oy; cur.append((x, y)); last_c = last_q = None
        elif C == "H": x = num() + ox; cur.append((x, y)); last_c = last_q = None
        elif C == "V": y = num() + oy; cur.append((x, y)); last_c = last_q = None
        elif C in "CS":
            if C == "C": p1 = (num() + ox, num() + oy)
            else: p1 = (2 * x - last_c[0], 2 * y - last_c[1]) if last_c else (x, y)
            p2 = (num() + ox, num() + oy); p3 = (num() + ox, num() + oy)
            cur += bezier((x, y), p1, p2, p3, segments((x, y), p3, scale)); last_c = p2; last_q = None; x, y = p3
        elif C in "QT":
            if C == "Q": q = (num() + ox, num() + oy)
            else: q = (2 * x - last_q[0], 2 * y - last_q[1]) if last_q else (x, y)
            p3 = (num() + ox, num() + oy)
            p1 = (x + 2 / 3 * (q[0] - x), y + 2 / 3 * (q[1] - y)); p2 = (p3[0] + 2 / 3 * (q[0] - p3[0]), p3[1] + 2 / 3 * (q[1] - p3[1]))
            cur += bezier((x, y), p1, p2, p3, segments((x, y), p3, scale)); last_q = q; last_c = None; x, y = p3
        elif C == "A":
            rx, ry, phi = num(), num(), num()
            large, sweep = flag(), flag()
            ex, ey = num() + ox, num() + oy
            cur += arc_points(x, y, rx, ry, phi, int(large), int(sweep), ex, ey); x, y = ex, ey; last_c = last_q = None
        else: raise SystemExit("unknown path command " + cmd)
    if cur: contours.append(cur)
    return [c for c in contours if len(c) >= 3]

def build():
    names = sorted(f[:-4] for f in os.listdir(SRC) if f.endswith(".svg"))
    out = ["/* Generated by tools/gen-brand-icons.py from third_party/lobe-icons/icons (MIT, LobeHub): do not edit. */",
           '#include "ui/look/brandicons.h"', ""]
    rows = []
    for n in names:
        svg = open(os.path.join(SRC, n + ".svg")).read()
        vb = [float(v) for v in re.search(r'viewBox="([^"]+)"', svg).group(1).split()]
        evenodd = 'fill-rule="evenodd"' in svg
        polys = []
        for d in re.findall(r'<path[^>]*\sd="([^"]+)"', svg): polys += flatten(d, 24.0 / vb[2])
        pts, lens = [], []
        for c in polys:
            lens.append(len(c))
            for (px, py) in c:
                pts.append(int(round(max(0, min(1, (px - vb[0]) / vb[2])) * FIX)))
                pts.append(int(round(max(0, min(1, (py - vb[1]) / vb[3])) * FIX)))
        ident = re.sub(r"\W", "_", n)
        out.append("static const uint16_t P_%s[] = {" % ident)
        for k in range(0, len(pts), 16): out.append("    " + ", ".join(str(v) for v in pts[k:k + 16]) + ",")
        out.append("};")
        out.append("static const uint16_t C_%s[] = { %s };" % (ident, ", ".join(str(v) for v in lens)))
        rows.append('    { "%s", P_%s, C_%s, %d, %s },' % (n, ident, ident, len(lens), "true" if evenodd else "false"))
    out.append("")
    out.append("const yc_brand_icon YC_BRAND_ICONS[] = {")
    out += rows
    out.append("};")
    out.append("const int YC_BRAND_ICON_COUNT = %d;" % len(rows))
    return "\n".join(out) + "\n"

if __name__ == "__main__":
    text = build()
    if "--check" in sys.argv[1:]:
        if not os.path.exists(OUT) or open(OUT).read() != text:
            print("gen-brand-icons: src/ui/look/brandicons_table.c is not what the SVGs make (run tools/gen-brand-icons.py)"); sys.exit(1)
        sys.exit(0)
    open(OUT, "w").write(text)
    print("gen-brand-icons: %d marks, %d bytes" % (text.count('    { "'), len(text)))
