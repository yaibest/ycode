# Writes a shell script that prints a 48x48 PNG with the Kitty graphics protocol
# (a=T: transmit and place, f=100: PNG). Usage: kitty_png.py <out.sh>
import base64, struct, sys, zlib

W = H = 48
raw = b"".join(b"\x00" + b"".join(bytes((x * 5, y * 5, 180, 255)) for x in range(W)) for y in range(H))

def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
with open(sys.argv[1], "w") as f:
    f.write("printf '\\033_Gf=100,a=T;%s\\033\\\\'; echo; echo image-above\n" % base64.b64encode(png).decode())
