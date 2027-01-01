#!/usr/bin/env python3
"""从设备 /api/frame 抓一帧屏幕 RGB565 数据并存成放大 PNG，用于目视检查排版。"""
import sys
import urllib.request

from PIL import Image

HOST = "http://192.168.50.109"
W = 120
H = 120
SCALE = 6
OUT = r"G:\KwDownload\22\tools\screen_shot.png"


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else OUT
    raw = urllib.request.urlopen(HOST + "/api/frame", timeout=20).read()
    if len(raw) < W * H * 2:
        print("short frame:", len(raw))
        return 1
    img = Image.new("RGB", (W, H))
    px = img.load()
    for y in range(H):
        row = y * W * 2
        for x in range(W):
            v = raw[row + x * 2] | (raw[row + x * 2 + 1] << 8)
            r = ((v >> 11) & 0x1F) * 255 // 31
            g = ((v >> 5) & 0x3F) * 255 // 63
            b = (v & 0x1F) * 255 // 31
            px[x, y] = (r, g, b)
    img = img.resize((W * SCALE, H * SCALE), Image.NEAREST)
    img.save(out)
    print("saved", out, len(raw))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
