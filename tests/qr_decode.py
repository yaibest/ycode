#!/usr/bin/env python3
"""Prints what the QR code in a picture says ("" when it cannot be read, "-" without OpenCV): tests/run.sh, the settings
page's share code. OpenCV's decoder fails on one perfect code in ten (301 random share links, 2026-12-23), a different one
at each size, blur and turn, so the picture is tried at several."""
import sys

def decode(cv2, im):
    d = cv2.QRCodeDetector()
    turns = (None, cv2.ROTATE_90_CLOCKWISE, cv2.ROTATE_180, cv2.ROTATE_90_COUNTERCLOCKWISE)
    tries = [(f, blur, t) for t in turns for f in (1, 0.75, 1.5, 0.6, 1.25, 2, 0.5, 1.8) for blur in (0, 3)]
    for f, blur, t in tries:
        a = im if t is None else cv2.rotate(im, t)
        if f != 1: a = cv2.resize(a, None, fx=f, fy=f, interpolation=cv2.INTER_AREA if f < 1 else cv2.INTER_CUBIC)
        if blur: a = cv2.GaussianBlur(a, (blur, blur), 0)
        try: r = d.detectAndDecode(a)[0]
        except cv2.error: r = ""
        if r: return r
    return ""

if __name__ == "__main__":
    try: import cv2
    except ImportError: print("-"); sys.exit(0)
    im = cv2.imread(sys.argv[1])
    print(decode(cv2, im) if im is not None else "")
