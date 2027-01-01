"""检查首页频谱条是否随音频真实变化：连续抓 /api/frame，比较频谱区域列高。"""
import sys
import time
import urllib.request

import numpy as np
from PIL import Image

URL = "http://192.168.50.109/api/frame"


def grab():
    with urllib.request.urlopen(URL, timeout=10) as r:
        data = r.read()
    if len(data) != 120 * 120 * 2:
        raise RuntimeError(f"unexpected frame size {len(data)}")
    arr = np.frombuffer(data, dtype="<u2").reshape(120, 120)
    r5 = ((arr >> 11) & 0x1F).astype(np.float32) * 255 / 31
    g6 = ((arr >> 5) & 0x3F).astype(np.float32) * 255 / 63
    b5 = (arr & 0x1F).astype(np.float32) * 255 / 31
    return np.stack([r5, g6, b5], axis=-1).astype(np.uint8)


def bar_profile(img):
    # 首页频谱条区域（240x240 上 y≈196..206、x≈16..224 → 下采样后 /2）
    region = img[96:104, 8:112]
    lum = region.max(axis=2)
    cols = (lum > 90).sum(axis=0)
    return cols


frames = []
for i in range(4):
    frames.append(grab())
    if i < 3:
        time.sleep(1.2)

print("frame  occupied-cols  sum  profile")
for i, f in enumerate(frames):
    cols = bar_profile(f)
    print(f"#{i}    {(cols > 0).sum():>3}         {cols.sum():>4}  {''.join(str(min(int(c), 9)) for c in cols)}")

diff01 = np.abs(frames[0].astype(int) - frames[1].astype(int)).mean()
diff12 = np.abs(frames[1].astype(int) - frames[2].astype(int)).mean()
print(f"mean abs diff frame0-1={diff01:.2f}  frame1-2={diff12:.2f}")

montage = Image.new("RGB", (120 * 4 + 30, 120), (0, 0, 0))
for i, f in enumerate(frames):
    montage.paste(Image.fromarray(f), (i * (120 + 10), 0))
out = sys.argv[1] if len(sys.argv) > 1 else r"G:\KwDownload\22\tools\vis_frames.png"
montage.resize((montage.width * 4, montage.height * 4), Image.NEAREST).save(out)
print("saved", out)
