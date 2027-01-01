#!/usr/bin/env python3
# Generate a compact 12x12 CJK bitmap font header for ST7789 240x240 home screen.
# Only characters actually used in station names and UI labels are embedded.
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CATALOG = os.path.join(ROOT, "main", "cyber", "media_catalog.cc")
WEATHER = os.path.join(ROOT, "main", "cyber", "weather_service.cc")
OUT = os.path.join(ROOT, "main", "cyber", "font_cn12.h")
FONT = r"C:\Windows\Fonts\msyh.ttc"

text = open(CATALOG, encoding="utf-8").read() + open(WEATHER, encoding="utf-8").read()
chars = set(ch for ch in text if "一" <= ch <= "鿿")
chars.update("电台音乐播放暂停首页收音机网络无信号连接中未就绪城市天气噪声台")
chars.update("小智唤醒对话对时等待请配网已完成开始停止上一台下一台音量")
# 首页天气区：温度单位与中文天气/高低温/湿度字样（℃ 不在 CJK 区，需单独加入）
chars.update("℃")
chars.update("晴多云阴雾小雨雪雷阵未知最高最低湿度")
chars.discard("·")

# 12x12 pixel glyphs, 12 bits per row (bit 0 = leftmost pixel)
SIZE = 12
font = ImageFont.truetype(FONT, 11, index=0)
entries = []
for ch in sorted(chars):
    img = Image.new("L", (SIZE, SIZE), 0)
    draw = ImageDraw.Draw(img)
    draw.text((0, -1), ch, font=font, fill=255)
    rows = []
    for y in range(SIZE):
        bits = 0
        for x in range(SIZE):
            if img.getpixel((x, y)) >= 110:
                bits |= 1 << x
        rows.append(bits)
    entries.append((ord(ch), ch, rows))

with open(OUT, "w", encoding="utf-8") as f:
    f.write("#pragma once\n\n#include <cstdint>\n\n")
    f.write("// 12x12 点阵中文字库（仅嵌入电台名与界面所需字符），由 tools/gen_cn_font.py 生成\n")
    f.write("namespace gfx {\nnamespace font_cn12 {\n\n")
    f.write(f"constexpr int kWidth = {SIZE};\nconstexpr int kHeight = {SIZE};\nconstexpr int kCount = {len(entries)};\n\n")
    f.write("struct Glyph {\n    uint32_t codepoint;\n    uint16_t rows[kHeight];\n};\n\n")
    f.write("constexpr Glyph kGlyphs[kCount] = {\n")
    for cp, ch, rows in entries:
        vals = ", ".join(f"0x{r:03X}" for r in rows)
        f.write(f"    {{0x{cp:04X}, {{{vals}}}}},  // {ch}\n")
    f.write("};\n\n")
    f.write("inline const Glyph* Find(uint32_t codepoint) {\n")
    f.write("    int lo = 0, hi = kCount - 1;\n")
    f.write("    while (lo <= hi) {\n")
    f.write("        const int mid = (lo + hi) / 2;\n")
    f.write("        if (kGlyphs[mid].codepoint == codepoint) return &kGlyphs[mid];\n")
    f.write("        if (kGlyphs[mid].codepoint < codepoint) lo = mid + 1;\n")
    f.write("        else hi = mid - 1;\n")
    f.write("    }\n")
    f.write("    return nullptr;\n")
    f.write("}\n\n}  // namespace font_cn12\n}  // namespace gfx\n")

print("generated", OUT, "chars:", len(entries))
