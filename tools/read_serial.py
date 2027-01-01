import sys, time
import serial

PORT = sys.argv[2] if len(sys.argv) > 2 else "COM7"
BAUD = 115200
SECONDS = int(sys.argv[1]) if len(sys.argv) > 1 else 45

ser = serial.Serial()
ser.port = PORT
ser.baudrate = BAUD
ser.dtr = False
ser.rts = False
ser.timeout = 0.2
ser.open()

buf = bytearray()
t0 = time.time()
line = bytearray()
out = open(r"G:\KwDownload\22\tools\boot_log_new.txt", "w", encoding="utf-8", errors="replace")
while time.time() - t0 < SECONDS:
    chunk = ser.read(4096)
    if not chunk:
        continue
    buf.extend(chunk)
    line.extend(chunk)
    while b"\n" in line:
        i = line.index(b"\n")
        raw = bytes(line[:i]).rstrip(b"\r")
        line = line[i + 1:]
        txt = raw.decode("utf-8", "replace")
        out.write(txt + "\n")
        try:
            print(txt)
        except Exception:
            pass
out.flush()
ser.close()
print("--- captured %d bytes in %.0fs ---" % (len(buf), time.time() - t0))
