#!/usr/bin/env python3
"""按设备端真实点阵字库（font5x7.h / font_cn12.h）与 clock_screen.cc::DrawHome
的新坐标离线渲染首页，用来目视检查有没有字体重叠。坐标改动后同步本脚本。"""
import re
import sys

from PIL import Image

ROOT = r"G:\KwDownload\22\main\cyber"
S = 3
W = H = 240


def load_5x7():
    txt = open(ROOT + r"\font5x7.h", encoding="utf-8").read()
    first = int(re.search(r"kFirstChar\s*=\s*(0x[0-9A-Fa-f]+|\d+)", txt).group(1), 0)
    last = int(re.search(r"kLastChar\s*=\s*(0x[0-9A-Fa-f]+|\d+)", txt).group(1), 0)
    gw = int(re.search(r"kGlyphWidth\s*=\s*(\d+)", txt).group(1))
    gh = int(re.search(r"kGlyphHeight\s*=\s*(\d+)", txt).group(1))
    adv = int(re.search(r"kAdvance\s*=\s*(\d+)", txt).group(1))
    body = txt[txt.index("kGlyphs"):]
    rows = re.findall(r"\{([^{}]*)\}", body)
    glyphs = []
    for r in rows:
        vals = [int(v, 0) for v in re.findall(r"0x[0-9A-Fa-f]+|\d+", r)]
        if len(vals) == gw:
            glyphs.append(vals)
    return first, last, gw, gh, adv, glyphs


def load_cn():
    txt = open(ROOT + r"\font_cn12.h", encoding="utf-8").read()
    cw = int(re.search(r"kWidth\s*=\s*(\d+)", txt).group(1))
    ch = int(re.search(r"kHeight\s*=\s*(\d+)", txt).group(1))
    table = {}
    for cp, body in re.findall(r"\{0x([0-9A-Fa-f]{4}),\s*\{([^{}]*)\}\}", txt):
        vals = [int(v, 0) for v in re.findall(r"0x[0-9A-Fa-f]+", body)]
        table[int(cp, 16)] = vals
    return cw, ch, table


FIRST, LAST, GW, GH, ADV, G5 = load_5x7()
CW, CH, GCN = load_cn()

img = Image.new("RGB", (W * S, H * S), "black")
px = img.load()


def fill(x, y, w, h, c):
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            if 0 <= xx < W and 0 <= yy < H:
                for dy in range(S):
                    for dx in range(S):
                        px[xx * S + dx, yy * S + dy] = c


def c565(v):
    r = ((v >> 11) & 0x1F) * 255 // 31
    g = ((v >> 5) & 0x3F) * 255 // 63
    b = (v & 0x1F) * 255 // 31
    return (r, g, b)


WHITE = c565(0xFFFF)
GREY = c565(0x7BEF)
CYAN = c565(0x07FF)
PINK = c565(0xF81F)


def draw_text(x, y, s, scale, color):
    pen = x
    for ch in s:
        c = ch.upper() if "a" <= ch <= "z" else ch
        idx = ord(c) - FIRST
        if 0 <= idx <= LAST - FIRST:
            glyph = G5[idx]
            for col in range(GW):
                bits = glyph[col]
                for row in range(GH):
                    if bits & (1 << row):
                        fill(pen + col * scale, y + row * scale, scale, scale, color)
        pen += ADV * scale
    return pen


def text_width(s, scale):
    return (len(s) * ADV - 1) * scale


def draw_center(cx, y, s, scale, color):
    return draw_text(cx - text_width(s, scale) // 2, y, s, scale, color)


def cn_width(s, scale):
    w = 0
    for ch in s:
        if ord(ch) < 0x80:
            w += ADV * scale
        else:
            w += (CW + 1) * scale if ord(ch) in GCN else 6 * scale + scale
    return max(w - scale, 0)


def draw_cn(x, y, s, scale, color):
    pen = x
    for ch in s:
        if ord(ch) < 0x80:
            draw_text(pen, y + (CH - GH) * scale // 2, ch, scale, color)
            pen += ADV * scale
            continue
        g = GCN.get(ord(ch))
        if g:
            for row in range(CH):
                bits = g[row]
                for col in range(CW):
                    if bits & (1 << col):
                        fill(pen + col * scale, y + row * scale, scale, scale, color)
            pen += (CW + 1) * scale
        else:
            pen += 6 * scale
    return pen


def draw_cn_center(cx, y, s, scale, color):
    return draw_cn(cx - cn_width(s, scale) // 2, y, s, scale, color)


# ---- 与 DrawHome 对齐的版面 ----
fill(0, 0, 240, 2, CYAN)
fill(0, 2, 240, 1, PINK)
draw_center(120, 9, "2027-01-01 FRI", 2, GREY)
draw_center(120, 27, "11:40", 5, CYAN)

# 天气图标占位（真实是 DrawWeatherIcon(fb,34,90,code)）
fill(10, 60, 44, 60, c565(0x4A69))

city = "丹阳"
temp = "-1"
cond = "多云"
draw_cn(68, 64, city, 1, GREY)
tw = text_width(temp, 4)
draw_text(68, 78, temp, 4, WHITE)
draw_cn(68 + tw + 2, 82, "℃", 2, WHITE)
unit_w = cn_width("℃", 2) + 2
cond_w = cn_width(cond, 1)
cond_x = 234 - cond_w
city_w = cn_width(city, 1)
if cond_x > 68 + city_w + 6:
    draw_cn(cond_x, 66, cond, 1, CYAN)
elif 68 + tw + unit_w + 6 + cond_w <= 234:
    draw_cn(68 + tw + unit_w + 6, 86, cond, 1, CYAN)
hilo = "最高1℃ 最低-4℃ 湿度29%"
if cn_width(hilo, 1) > 166:
    hilo = "高1℃ 低-4℃ 湿29%"
draw_cn(68, 108, hilo, 1, GREY)

fill(8, 126, 224, 1, GREY)
draw_text(10, 131, "NET RADIO", 1, CYAN)
draw_text(184, 131, "01/08", 1, GREY)
draw_cn_center(120, 145, "中国之声", 2, WHITE)
draw_text(120 - text_width("CHINA VOICE", 1) // 2, 172, "CHINA VOICE", 1, GREY)
fill(0, 204, 240, 1, c565(0x2104))
for i in range(11):
    h = 5 + (i % 5) * 4
    fill(20 + i * 18, 204 - h, 6, h, PINK)

out = sys.argv[1] if len(sys.argv) > 1 else r"G:\KwDownload\22\tools\home_layout.png"
img.save(out)
print("saved", out)
