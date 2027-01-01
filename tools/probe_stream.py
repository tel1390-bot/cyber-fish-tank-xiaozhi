import socket, ssl, sys, urllib.parse

def probe(url, nbytes=16384, timeout=8):
    u = urllib.parse.urlparse(url)
    host = u.hostname
    port = u.port or (443 if u.scheme == "https" else 80)
    path = u.path + ("?" + u.query if u.query else "")
    try:
        s = socket.create_connection((host, port), timeout=timeout)
        if u.scheme == "https":
            s = ssl.create_default_context().wrap_socket(s, server_hostname=host)
        req = ("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0\r\n"
               "Accept: */*\r\nConnection: close\r\n\r\n" % (path, host))
        s.sendall(req.encode())
        data = b""
        s.settimeout(timeout)
        while len(data) < nbytes:
            chunk = s.recv(4096)
            if not chunk:
                break
            data += chunk
        s.close()
    except Exception as e:
        return "ERR %s" % e

    head, _, body = data.partition(b"\r\n\r\n")
    first = head.split(b"\r\n")[0].decode("latin1")
    ctype = ""
    for line in head.split(b"\r\n"):
        if line.lower().startswith(b"content-type"):
            ctype = line.decode("latin1")
    syncs = []
    for tag, pat in (("ID3", b"ID3"), ("MP3F", b"\xff\xfb"), ("MP3E", b"\xff\xf3"),
                     ("ADTS", b"\xff\xf1"), ("TS", b"\x47")):
        i = body.find(pat)
        if i >= 0:
            syncs.append("%s@%d" % (tag, i))
    return "%s | ctype=%s | body=%dB | %s" % (first, ctype, len(body), " ".join(syncs))

urls = sys.argv[1:]
for u in urls:
    print(u, "->", probe(u))
