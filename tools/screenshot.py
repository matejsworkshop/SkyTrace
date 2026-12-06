"""Grab a screenshot from SkyTrace over the serial debug console.

usage: python tools/screenshot.py COM7 out.png [keys]
  keys: optional console keys sent first, e.g. "2" (weather tab) or "1N" (radar + select nearest)
Needs pyserial (bundled with ESP-IDF's Python environment).
"""
import base64, struct, sys, time, zlib
import os, serial
CMD = os.environ.get("SHOT_CMD", "S").encode()


def write_png(path, w, h, rgb):
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)


def main():
    for attempt in range(3):
        if grab():
            return
        print("retrying...")
    sys.exit("failed")


def grab():
    port, out = sys.argv[1], sys.argv[2]
    keys = sys.argv[3] if len(sys.argv) > 3 and not getattr(grab, "keys_sent", False) else ""
    grab.keys_sent = True
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = port, 115200, 1, 2
    s.dtr = s.rts = False          # don't reset the board when opening
    s.open()
    for k in keys:
        s.write(k.encode())
        time.sleep(1.5)
    s.reset_input_buffer()
    s.write(CMD)
    buf = b""
    deadline = time.time() + 60
    while time.time() < deadline and b"@SEND" not in buf:
        buf += s.read(65536)
    w = h = None
    data = []
    for raw in buf.split(b"\n"):
        line = raw.decode("ascii", "ignore").strip()
        if line.startswith("@SBEGIN"):
            _, w, h, _n = line.split()
            w, h = int(w), int(h)
            data = []
        elif line.startswith("@S:") and w:
            try:
                data.append(base64.b64decode(line[3:], validate=True))
            except ValueError:
                print("bad line", len(line))
    s.close()
    if not w:
        print("no screenshot received")
        return False
    rle = b"".join(data)
    rgb = bytearray()
    for i in range(0, len(rle) - 2, 3):
        run, v = rle[i], rle[i + 1] | rle[i + 2] << 8
        r, g, b = (v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3
        rgb += bytes((r | r >> 5, g | g >> 6, b | b >> 5)) * run
    if len(rgb) != w * h * 3:
        print(f"size mismatch: {len(rgb)} vs {w * h * 3}")
        return False
    write_png(out, w, h, bytes(rgb))
    print("saved", out)
    return True


if __name__ == "__main__":
    main()
