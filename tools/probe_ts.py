import sys, urllib.request, re

UA = {"User-Agent": "Mozilla/5.0"}

def get(url, timeout=10):
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()

def text(url):
    return get(url).decode("utf-8", "replace")

pl = text("https://ngcdn001.cnr.cn/live/zgzs/index.m3u8")
print("== playlist ==")
print(pl.strip()[:400])
lines = [l.strip() for l in pl.splitlines() if l.strip() and not l.startswith("#")]
base = "https://ngcdn001.cnr.cn/live/zgzs/"
seg = lines[0] if lines[0].startswith("http") else base + lines[0]
print("segment:", seg)

data = get(seg, 15)
print("segment bytes:", len(data))

# TS 解析：188 字节包
sync = 0
for i in range(0, min(len(data), 188 * 5)):
    if data[i] == 0x47:
        sync = i
        break
print("first sync offset:", sync)
pkts = 0
pids = {}
pid257 = bytearray()
i = sync
while i + 188 <= len(data):
    if data[i] != 0x47:
        i += 1
        continue
    pkt = data[i:i + 188]
    pids_raw = ((pkt[1] & 0x1F) << 8) | pkt[2]
    pids[pids_raw] = pids.get(pids_raw, 0) + 1
    afc = (pkt[3] >> 4) & 0x3
    off = 4
    if afc in (2, 3):
        off += 1 + pkt[4]
    if afc in (1, 3) and pids_raw == 257:
        pid257.extend(pkt[off:])
    pkts += 1
    i += 188

print("packets:", pkts, "pids:", sorted(pids.items(), key=lambda x: -x[1])[:6])
print("pid257 payload bytes:", len(pid257))
# 找 ADTS 同步字
idx = pid257.find(b"\xff\xf1")
if idx < 0:
    idx = pid257.find(b"\xff\xf9")
print("adts sync at:", idx, "head:", pid257[:16].hex())
if idx >= 0:
    h = pid257[idx:idx + 7]
    profile = (h[2] >> 6) & 0x3
    sf_index = (h[2] >> 2) & 0xF
    chan = ((h[2] & 0x1) << 2) | ((h[3] >> 6) & 0x3)
    flen = ((h[3] & 0x3) << 11) | (h[4] << 3) | ((h[5] >> 5) & 0x7)
    print("ADTS: profile=%d sf_index=%d channels=%d frame_len=%d" % (profile, sf_index, chan, flen))
