"""The pictures of the self test DIFFPIC: make_pictures.py <folder> before|after. PNGs written by hand (zlib only)."""
import os, struct, sys, zlib


def png(path, w, h, at):
    rows = b"".join(b"\0" + b"".join(bytes(at(x, y)) for x in range(w)) for y in range(h))
    part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b""))


def disc(cx, cy, r, color):
    def at(x, y):
        if (x - cx) ** 2 + (y - cy) ** 2 < r * r:
            return color
        return (40 + x // 2, 60 + y // 2, 120, 255) if x > 40 or y > 40 else (0, 0, 0, 0)   # (a corner to see through)
    return at


folder, when = sys.argv[1:3]
os.makedirs(folder, exist_ok=True)
p = lambda name: os.path.join(folder, name)
if when == "before":
    png(p("same.png"), 320, 200, disc(160, 100, 60, (240, 160, 60, 255)))
    png(p("size.png"), 320, 200, disc(160, 100, 60, (240, 160, 60, 255)))
    png(p("gone.png"), 64, 64, disc(32, 32, 20, (90, 200, 120, 255)))
    png(p("broken.png"), 64, 64, disc(32, 32, 20, (90, 200, 120, 255)))
    open(p("data.bin"), "wb").write(b"\0\1\2\3before")
else:
    png(p("same.png"), 320, 200, disc(190, 110, 70, (90, 170, 250, 255)))
    png(p("size.png"), 200, 300, disc(100, 150, 60, (90, 170, 250, 255)))
    os.remove(p("gone.png"))
    open(p("broken.png"), "wb").write(b"\x89PNG\r\n\x1a\nnot whole\0")
    open(p("data.bin"), "wb").write(b"\0\1\2\3after")
