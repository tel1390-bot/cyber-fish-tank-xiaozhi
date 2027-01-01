#!/usr/bin/env python3
# Layout preview of the 240x240 home screen (visual sanity check only).
# 与 clock_screen.cc::DrawHome 的坐标一一对应，改坐标时同步改这里。
import math

from PIL import Image, ImageDraw, ImageFont

S = 3
img = Image.new("RGB", (240 * S, 240 * S), "black")
d = ImageDraw.Draw(img)

CN_FONT = r"C:\Windows\Fonts\msyh.ttc"
EN_FONT = r"C:\Windows\Fonts\consola.ttf"


def rect(x, y, w, h, c):
    d.rectangle((x * S, y * S, (x + w) * S - 1, (y + h) * S - 1), fill=c)


def font(scale, cn=False):
    return ImageFont.truetype(CN_FONT if cn else EN_FONT, 12 * scale if cn else 8 * scale)


def txt(x, y, s, scale, c, cn=False):
    d.text((x * S, y * S - 2 * S), s, font=font(scale, cn), fill=c)


def width(s, scale, cn=False):
    return d.textlength(s, font=font(scale, cn)) / S


def center(y, s, scale, c, cn=False):
    txt(120 - width(s, scale, cn) / 2, y, s, scale, c, cn)


def text_width(s, scale):
    # 设备端字体是 5x7，字间距 1px：n 个字符宽 (n*6-1)*scale
    return (len(s) * 6 - 1) * scale


CYAN = "#07FF"
PINK = "#F81F"
GREEN = "#07E0"
WHITE = "#FFFFFF"
DIM = "#7BEF"
GREY = "#C618"

rect(0, 0, 240, 2, CYAN)
rect(0, 2, 240, 1, PINK)
center(9, "2027-01-01 FRI", 2, GREY)
center(27, "21:38", 5, CYAN)

# 天气区：图标左置 + 右侧四行文字
d.ellipse((12 * S, 68 * S, 56 * S, 112 * S), fill="#FFE0")
txt(68, 64, "镇江市丹阳市", 1, GREY, cn=True)
txt(68, 80, "3C", 4, WHITE)
# 状况行 x = 68 + 温度实际宽度 + 8
cond_x = 68 + text_width("3C", 4) + 8
txt(cond_x, 90, "CLEAR", 1, CYAN)
txt(68, 113, "H8 L-2  HUM45%", 1, GREY)

rect(8, 126, 224, 1, DIM)
txt(10, 131, "NET RADIO", 1, CYAN)
txt(184, 131, "01/12", 1, GREY)
center(145, "中国之声", 2, WHITE, cn=True)
center(172, "CHINA VOICE", 1, DIM)

rect(14, 187, 4, 16, GREEN)
rect(22, 187, 4, 16, GREEN)
txt(182, 188, "ON AIR", 1, GREEN)

for i in range(11):
    h = 5 + int((abs(math.sin(i * 0.9)) * 0.7 + abs(math.sin(i * 1.7)) * 0.3) * 17)
    rect(38 + i * 12, 204 - h, 8, h, [PINK, CYAN, GREEN][i % 3])

center(222, "1:PLAY 2:NEXT 3:PREV HOLD:BAND", 1, DIM)
img.save(r"G:\KwDownload\22\tools\home_preview.png")
print("saved")
