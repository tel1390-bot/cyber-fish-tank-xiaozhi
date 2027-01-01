import urllib.request

UA = {"User-Agent": "Mozilla/5.0"}

def get(url, timeout=15):
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=timeout) as r:
        return r.read()

pl = get("https://ngcdn001.cnr.cn/live/zgzs/index.m3u8").decode()
seg = [l.strip() for l in pl.splitlines() if l.strip() and not l.startswith("#")][1]
url = "https://ngcdn001.cnr.cn/live/zgzs/" + seg
data = get(url)
print("segment", url, len(data))

PID = 257
es = bytearray()
i = 0
while i + 188 <= len(data):
    if data[i] != 0x47:
        i += 1
        continue
    pkt = data[i:i + 188]
    pid = ((pkt[1] & 0x1F) << 8) | pkt[2]
    pusi = (pkt[1] & 0x40) != 0
    afc = (pkt[3] >> 4) & 0x3
    off = 4
    if afc in (2, 3):
        off += 1 + pkt[4]
    if pid == PID and afc in (1, 3):
        payload = pkt[off:]
        if pusi:
            # PES: 00 00 01 sid, len, flags, hdr_len
            pes_hdr = 9 + payload[8]
            payload = payload[pes_hdr:]
        es.extend(payload)
    i += 188

# 从第一个 ADTS 同步字开始，按 ADTS 帧长切齐
start = es.find(b"\xff\xf1")
out = bytearray()
p = start
frames = 0
while p + 7 < len(es):
    if es[p] != 0xFF or (es[p + 1] & 0xF0) != 0xF0:
        p += 1
        continue
    flen = ((es[p + 3] & 0x3) << 11) | (es[p + 4] << 3) | ((es[p + 5] >> 5) & 0x7)
    if flen < 7 or p + flen > len(es):
        break
    out.extend(es[p:p + flen])
    p += flen
    frames += 1

open(r"G:\KwDownload\22\tools\test_cnr.aac", "wb").write(out)
print("es bytes", len(es), "adts start", start, "frames", frames, "out bytes", len(out))
