import socket, ssl, urllib.parse, concurrent.futures

def probe(url, timeout=6, nbytes=4096):
    u = urllib.parse.urlparse(url)
    host, port = u.hostname, (u.port or (443 if u.scheme == "https" else 80))
    path = u.path + ("?" + u.query if u.query else "")
    try:
        s = socket.create_connection((host, port), timeout=timeout)
        if u.scheme == "https":
            s = ssl.create_default_context().wrap_socket(s, server_hostname=host)
        s.sendall(("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0\r\nConnection: close\r\n\r\n"
                   % (path, host)).encode())
        data = b""
        s.settimeout(timeout)
        while len(data) < nbytes:
            c = s.recv(2048)
            if not c:
                break
            data += c
        s.close()
    except Exception as e:
        return "ERR " + str(e)[:60]
    head, _, body = data.partition(b"\r\n\r\n")
    status = head.split(b"\r\n")[0].decode("latin1", "replace")
    kind = ""
    for tag, pat in (("ID3", b"ID3"), ("MP3", b"\xff\xfb"), ("MP3e", b"\xff\xf3"),
                     ("ADTS", b"\xff\xf1"), ("TS", b"\x47")):
        if body.find(pat) >= 0:
            kind += tag
    return "%s | %dB | %s" % (status, len(body), kind or "-")

urls = []
for base in ("http://ngcdn001.cnr.cn/live/zgzs/", "https://ngcdn001.cnr.cn/live/zgzs/"):
    for name in ("64k.mp3", "64k.aac", "64kb.m3u8", "48k.aac"):
        urls.append(base + name)
for i in (4980, 4981, 208, 207, 100, 101, 102, 341, 340):
    urls.append("http://lhttp.qingting.fm/live/%d/64k.mp3" % i)

with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
    for u, r in zip(urls, ex.map(probe, urls)):
        print("%-62s %s" % (u, r))
